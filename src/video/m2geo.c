/* Model 2 geometrizer and 3D rasterizer front end, structured as MAME's model2_v.cpp:
 * geo_* commands push words into the raster state machine (model2_3d_push), which builds,
 * culls and clips polygons (model2_3d_process_polygon). Coordinates cross between the two
 * stages as (float bits >> 8), exactly as MAME passes them. Geometry/raster state persists
 * across frames; only the per-frame values are reset at the start of each parse. */
#include <math.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include "m2geo.h"

typedef struct { float x, y, z; } V3;
typedef struct { float x, y, z, u, v, l; } PV;   /* l: SMOOTH SHADING corner brightness (-1 = flat) */
typedef struct { V3 n; float d; } Plane;

static inline float u2f(uint32_t v) { float f; memcpy(&f, &v, 4); return f; }
static inline uint32_t f2u(float f) { uint32_t v; memcpy(&v, &f, 4); return v; }

/* ---------------- state ---------------- */
static struct {
    float matrix[12];
    V3 light, focus;
    float lod;
    uint32_t mode;
    struct { float diffuse, ambient, spec_scale; uint32_t spec_control; } tp[32];
    float coef[32];
    uint32_t pram0[0x8000], pram1[0x8000];   /* slow / fast polygon RAM */
} G = { .focus = { 1, 1, 1 } };

static struct {
    uint32_t cb[32];
    int idx, cmd, reverse, center_sel;
    int viewport[4], center[4][2];
    Plane clip[4][4];
    int32_t z_adjust;
    float polygon_z;
    int cur_window;
    uint16_t texture_ram[0x10000], log_ram[0x8000];
    uint32_t master_z_clip;
} R;

static const M2GeoSources *S;
static M2Frame *F;
int m2geo_wide_extra;   /* widescreen: pixels added each side of full-width viewports */
int m2geo_shallow_fill;
int m2geo_smooth_shading;
static float vlum[4] = { -1, -1, -1, -1 };   /* SMOOTH SHADING: the corners of the polygon being pushed (v0..v3) */   /* graphics option SHALLOW ROAD: drop a polygon as facing away only when its corners agree */

/* ---------------- helpers ---------------- */
static void xform_point(V3 *p, const float *m)
{
    V3 q = { p->x * m[0] + p->y * m[3] + p->z * m[6] + m[9],
             p->x * m[1] + p->y * m[4] + p->z * m[7] + m[10],
             p->x * m[2] + p->y * m[5] + p->z * m[8] + m[11] };
    *p = q;
}
static void xform_vec(V3 *p, const float *m)
{
    V3 q = { p->x * m[0] + p->y * m[3] + p->z * m[6], p->x * m[1] + p->y * m[4] + p->z * m[7], p->x * m[2] + p->y * m[5] + p->z * m[8] };
    *p = q;
}
static float dot3(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static V3 cross3(V3 v0, V3 v1, V3 v2)
{
    V3 p1 = { v1.x - v0.x, v1.y - v0.y, v1.z - v0.z }, p2 = { v2.x - v0.x, v2.y - v0.y, v2.z - v0.z };
    V3 r = { p1.y * p2.z - p1.z * p2.y, p1.z * p2.x - p1.x * p2.z, p1.x * p2.y - p1.y * p2.x };
    return r;
}
static void normalize3(V3 *v)
{
    float n = sqrtf(v->x * v->x + v->y * v->y + v->z * v->z);
    if (n != 0) { float o = 1.0f / n; v->x *= o; v->y *= o; v->z *= o; }
}
static int sext12(uint32_t v) { v &= 0xfff; return (v & 0x800) ? -(int)(0x800 - (v & 0x7ff)) : (int)v; }
static int sext5(uint32_t v) { v &= 0x1f; return (v & 0x10) ? (int)v - 0x20 : (int)v; }

/* 1.8.23 float to 4.12 float, as MAME float_to_zval */
static uint16_t float_to_zval(float f, int32_t z_adjust)
{
    int32_t fpint = (int32_t)f2u(f);
    int32_t exponent = ((fpint >> 23) & 0xff) - ((z_adjust >> 23) & 0xff);
    uint32_t mantissa = (uint32_t)fpint & 0x7fffff;
    mantissa += 0x400;
    if (mantissa > 0x7fffff) { exponent++; mantissa = (mantissa & 0x7fffff) >> 1; }
    mantissa >>= 11;
    if (fpint < 0) return 0;
    if (exponent < -12) return 0;
    if (exponent < 0) return (uint16_t)((mantissa | 0x1000) >> -exponent);
    if (exponent < 15) return (uint16_t)(((exponent + 1) << 12) | mantissa);
    return 0xffff;
}

static int clip_polygon(const PV *v, int n, PV *out, Plane pl)
{
    int count = 0;
    float curdot = v[0].x * pl.n.x + v[0].y * pl.n.y + v[0].z * pl.n.z;
    int curin = curdot >= pl.d;
    for (int i = 0; i < n; i++) {
        const PV *cur = &v[i], *nxt = &v[(i + 1) % n];
        if (curin) out[count++] = *cur;
        float nextdot = nxt->x * pl.n.x + nxt->y * pl.n.y + nxt->z * pl.n.z;
        int nextin = nextdot >= pl.d;
        if (curin != nextin && !isnan(curdot) && !isnan(nextdot)) {
            float s = (pl.d - curdot) / (nextdot - curdot);
            PV o = { cur->x + (nxt->x - cur->x) * s, cur->y + (nxt->y - cur->y) * s, cur->z + (nxt->z - cur->z) * s,
                     cur->u + (nxt->u - cur->u) * s, cur->v + (nxt->v - cur->v) * s, cur->l + (nxt->l - cur->l) * s };
            out[count++] = o;
        }
        curdot = nextdot;
        curin = nextin;
    }
    return count;
}

static uint8_t cur_bank;   /* bank of the object being parsed (M2GEO_BANK1_WORD) */

static uint16_t tex16(uint32_t addr)
{
    return (addr & 0x800000) ? R.texture_ram[addr & 0xffff] : S->texture_rom[addr & S->texture_rom_mask];
}

/* ---------------- raster: polygon processing ---------------- */
static void process_polygon(int nv, uint32_t attr)
{
    PV v[4];
    uint32_t *cb = R.cb;
    v[1].x = u2f(cb[2] << 8); v[1].y = u2f(cb[3] << 8); v[1].z = u2f(cb[4] << 8);
    v[0].x = u2f(cb[5] << 8); v[0].y = u2f(cb[6] << 8); v[0].z = u2f(cb[7] << 8);
    v[2].x = u2f(cb[11] << 8); v[2].y = u2f(cb[12] << 8); v[2].z = u2f(cb[13] << 8);
    if (nv == 4) { v[3].x = u2f(cb[14] << 8); v[3].y = u2f(cb[15] << 8); v[3].z = u2f(cb[16] << 8); }
    else { cb[14] = cb[11]; cb[15] = cb[12]; cb[16] = cb[13]; }
    for (int i = 0; i < 4; i++) v[i].l = vlum[i];

    float min_z = v[0].z, max_z = v[0].z;
    for (int i = 1; i < nv; i++) { if (v[i].z < min_z) min_z = v[i].z; if (v[i].z > max_z) max_z = v[i].z; }

    for (int i = 0; i < nv; i++) {
        v[i].v = tex16(cb[0] + 2u * (uint32_t)i);
        v[i].u = tex16(cb[0] + 2u * (uint32_t)i + 1);
    }
    cb[0] += (uint32_t)nv * 2;
    uint16_t th[4];
    for (int i = 0; i < 4; i++) th[i] = tex16(cb[1] + (uint32_t)i);
    cb[1] += (uint32_t)(sext5(attr >> 12) * 4);
    uint8_t luma = (cb[9] >> 15) & 0xff;
    int32_t texlod = (int32_t)((cb[10] >> 8) & 0x7f80) - 0x3f80;
    texlod += R.log_ram[cb[10] & 0x7fff];

    int cull = 0;
    if (((attr >> 17) & 1) == 0 && (cb[9] & 0x00800000)) cull = 1;
    if (((attr >> 8) & 3) == 0) cull = 1;
    if (R.master_z_clip != 0xff && (int32_t)(1.0 / min_z) > (int32_t)R.master_z_clip) cull = 1;
    if (max_z < 0) cull = 1;

    float zvalue;
    switch ((attr >> 10) & 3) {
    case 0: zvalue = R.polygon_z; break;
    case 1: zvalue = min_z; break;
    case 2: zvalue = max_z; break;
    default: zvalue = 1e10f; break;
    }
    R.polygon_z = zvalue;

    if (!cull) {
        PV a[8], b[8];
        int n = nv;
        memcpy(a, v, sizeof(PV) * (size_t)nv);
        for (int pl = 0; pl < 4; pl++) {
            n = clip_polygon(a, n, b, R.clip[R.center_sel][pl]);
            memcpy(a, b, sizeof(PV) * (size_t)n);
        }
        if (n > 2) {
            if (F->count == F->cap) {
                F->cap = F->cap ? F->cap * 2 : 4096;
                F->polys = realloc(F->polys, sizeof(M2Poly) * (size_t)F->cap);
            }
            M2Poly *p = &F->polys[F->count++];
            p->n = n;
            for (int i = 0; i < n; i++) { p->x[i] = a[i].x; p->y[i] = a[i].y; p->z[i] = a[i].z; p->u[i] = a[i].u; p->v[i] = a[i].v; p->lum[i] = a[i].l; }
            memcpy(p->th, th, sizeof th);
            p->luma = luma;
            p->texlod = texlod;
            p->bank = cur_bank;
            for (int i = 0; i < 4; i++) p->viewport[i] = (int16_t)R.viewport[i];
            p->center[0] = (int16_t)R.center[R.center_sel][0];
            p->center[1] = (int16_t)R.center[R.center_sel][1];
            p->zsort = float_to_zval(zvalue, R.z_adjust);
            p->window = (uint16_t)R.cur_window;
        }
    }
    switch ((attr >> 8) & 3) {
    case 0: case 2: for (int i = 0; i < 6; i++) cb[2 + i] = cb[11 + i]; break;
    case 1: for (int i = 0; i < 3; i++) cb[5 + i] = cb[11 + i]; break;
    case 3: for (int i = 0; i < 3; i++) cb[2 + i] = cb[14 + i]; break;
    }
}

/* ---------------- raster: input port (model2_3d_push) ---------------- */
static void push(uint32_t in)
{
    if (R.cmd == 0) {
        R.cmd = (int)(in & 0x0f);
        R.idx = 0;
        if (R.cmd == 1) { R.reverse = (in >> 4) & 1; R.center_sel = (in >> 6) & 3; }
        return;
    }
    R.cb[R.idx++] = in;
    switch (R.cmd) {
    case 0x00:
        break;
    case 0x01: {
        if (R.idx < 9) return;
        uint32_t attr = R.cb[8];
        if ((attr & 3) == 0) { R.cmd = 0; return; }
        if (attr & 1) { if (R.idx < 17) return; process_polygon(4, attr); }
        else { if (R.idx < 14) return; process_polygon(3, attr); }
        R.idx = 8;
        break;
    }
    case 0x03: {
        if (R.idx < 6) return;
        R.viewport[0] = sext12(R.cb[0] >> 12); R.viewport[1] = sext12(R.cb[0]);
        R.viewport[2] = sext12(R.cb[1] >> 12); R.viewport[3] = sext12(R.cb[1]);
        /* widescreen: open full-screen views out sideways (the clip planes follow) */
        if (R.viewport[2] - R.viewport[0] >= 480) { R.viewport[0] -= m2geo_wide_extra; R.viewport[2] += m2geo_wide_extra; }
        for (int i = 0; i < 4; i++) {
            R.center[i][0] = sext12(R.cb[2 + i] >> 12);
            R.center[i][1] = sext12(R.cb[2 + i]);
            float l = (float)(R.center[i][0] - R.viewport[0]), r = (float)(R.viewport[2] - R.center[i][0]);
            float t = (float)(R.viewport[3] - R.center[i][1]), b = (float)(R.center[i][1] - R.viewport[1]);
            R.clip[i][0].n = (V3){ 1.0f / hypotf(1.0f, l), 0.0f, l / hypotf(1.0f, l) };
            R.clip[i][1].n = (V3){ -1.0f / hypotf(-1.0f, r), 0.0f, r / hypotf(-1.0f, r) };
            R.clip[i][2].n = (V3){ 0.0f, -1.0f / hypotf(-1.0f, t), t / hypotf(-1.0f, t) };
            R.clip[i][3].n = (V3){ 0.0f, 1.0f / hypotf(1.0f, b), b / hypotf(1.0f, b) };
        }
        R.cmd = 0;
        break;
    }
    case 0x04:
        if (R.idx < 2) return;
        if (R.cb[1] > 0 && R.idx >= 3) {
            uint32_t address = R.cb[0];
            if (address & 0x800000) R.texture_ram[address & 0xffff] = (uint16_t)R.cb[2];
            else R.log_ram[address & 0x7fff] = (uint16_t)R.cb[2];
            R.cb[0]++;
            R.cb[1]--;
            R.idx--;
        }
        if (R.cb[1] == 0) R.cmd = 0;
        break;
    case 0x08:
        R.z_adjust = (int32_t)(R.cb[0] << 8);
        R.cmd = 0;
        break;
    default:
        /* MAME stops with a fatal error here; we drop the command and count it */
        F->unknown_ops++;
        R.cmd = 0;
        break;
    }
}

/* ---------------- geometry: object parsers (geo_parse_np/nn _ns/_s) ---------------- */
static void push_point(V3 p) { push(f2u(p.x) >> 8); push(f2u(p.y) >> 8); push(f2u(p.z) >> 8); }

static V3 read_point(const uint32_t **in)
{
    V3 p = { u2f((*in)[0]), u2f((*in)[1]), u2f((*in)[2]) };
    *in += 3;
    return p;
}

static void focus(V3 *p) { p->x *= G.focus.x; p->y *= G.focus.y; }

static float luminance(uint32_t attr, V3 normal, float dotl, float dotp, int specular)
{
    float lum = (dotl * dotp) < 0 ? 0.0f : fabsf(dotl);
    if (specular) {
        float spec = ((2 * dotl) * normal.z) - G.light.z;
        uint32_t sc = G.tp[(attr >> 18) & 0x1f].spec_control;
        if (spec < 0) spec = 0;
        if (sc == 0) spec = 0;
        if ((sc >> 1) != 0) spec *= spec;
        if ((sc >> 2) != 0) spec *= spec;
        if (((sc + 1) >> 3) != 0) spec *= spec;
        spec *= G.tp[(attr >> 18) & 0x1f].spec_scale;
        lum = (lum * G.tp[(attr >> 18) & 0x1f].diffuse) + G.tp[(attr >> 18) & 0x1f].ambient + spec;
    } else {
        lum = (lum * G.tp[(attr >> 18) & 0x1f].diffuse) + G.tp[(attr >> 18) & 0x1f].ambient;
    }
    if (lum < 0) lum = 0;
    if (lum > 255) lum = 255;
    return lum;
}

/* SMOOTH SHADING (graphics option, not the hardware: the polygon ROM holds one normal per face, and the
 * hardware lights each polygon with it, one brightness per polygon). Per object, a first pass collects at
 * every corner position (model space, exact) the face normals meeting there; a corner's normal is the sum
 * of those less than 90 degrees from the polygon's own (faces turned away keep a hard edge), lit by the
 * same formula. Measured on Segal's large models: hundreds of neighbouring faces are 50-90 degrees apart. */
#define SM_SLOTS 8192
static struct { uint32_t key[3]; int used; int n; float nrm[12][3]; } sm[SM_SLOTS];
static int sm_used[SM_SLOTS], sm_nused;

static int sm_find(const V3 *p, int add)
{
    uint32_t k[3] = { f2u(p->x), f2u(p->y), f2u(p->z) };
    uint32_t h = (k[0] * 73856093u ^ k[1] * 19349663u ^ k[2] * 83492791u) & (SM_SLOTS - 1);
    for (int t = 0; t < SM_SLOTS; t++, h = (h + 1) & (SM_SLOTS - 1)) {
        if (sm[h].used) { if (!memcmp(sm[h].key, k, sizeof k)) return (int)h; continue; }
        if (!add || sm_nused >= SM_SLOTS / 2) return -1;
        memcpy(sm[h].key, k, sizeof k); sm[h].used = 1; sm[h].n = 0; sm_used[sm_nused++] = (int)h;
        return (int)h;
    }
    return -1;
}

static void sm_add(const V3 *p, V3 n)
{
    int h = sm_find(p, 1);
    if (h >= 0 && sm[h].n < 12) { sm[h].nrm[sm[h].n][0] = n.x; sm[h].nrm[sm[h].n][1] = n.y; sm[h].nrm[sm[h].n][2] = n.z; sm[h].n++; }
}

/* model-space corner normal for a polygon with face normal f */
static V3 sm_normal(const V3 *p, V3 f)
{
    int h = sm_find(p, 0);
    V3 r = f;
    if (h < 0) return r;
    r.x = r.y = r.z = 0;
    for (int i = 0; i < sm[h].n; i++) {
        float d = sm[h].nrm[i][0] * f.x + sm[h].nrm[i][1] * f.y + sm[h].nrm[i][2] * f.z;
        if (d > 0.0f) { r.x += sm[h].nrm[i][0]; r.y += sm[h].nrm[i][1]; r.z += sm[h].nrm[i][2]; }   /* under 90 degrees */
    }
    float l = sqrtf(r.x * r.x + r.y * r.y + r.z * r.z);
    if (l < 1e-6f) return f;
    r.x /= l; r.y /= l; r.z /= l;
    return r;
}

static void smooth_prepass(const uint32_t *in, uint32_t count, int normals, const uint32_t *end)
{
    for (int i = 0; i < sm_nused; i++) sm[sm_used[i]].used = 0;
    sm_nused = 0;
    V3 p0 = read_point(&in), p1 = read_point(&in), r0 = p0, r1 = p1, r3 = p1, n = { 0, 0, 1 };
    for (uint32_t i = 0; i < count && in + 16 <= end; i++) {
        uint32_t attr = *in++;
        if (normals) n = read_point(&in);
        if ((attr & 3) == 0) break;
        if (!normals) in += 3;
        V3 p2 = read_point(&in), p3 = p2;
        if (attr & 1) p3 = read_point(&in); else in += 3;
        if (!normals) n = cross3(p0, p1, p2);
        float l = sqrtf(n.x * n.x + n.y * n.y + n.z * n.z);
        if (l > 1e-9f && ((attr >> 8) & 3)) {
            V3 f = { n.x / l, n.y / l, n.z / l };
            sm_add(&r1, f); sm_add(&r0, f); sm_add(&p2, f);
            if (attr & 1) sm_add(&p3, f);
        }
        r3 = (attr & 1) ? p3 : p2;
        switch ((attr >> 8) & 3) {
        case 0: case 2: r0 = p2; r1 = r3; break;
        case 1: r1 = p2; break;
        case 3: r0 = r3; break;
        }
        if (!normals) {
            switch ((attr >> 8) & 3) {
            case 0: case 2: p0 = p2; p1 = p3; break;
            case 1: p1 = p2; break;
            case 3: p0 = p3; break;
            }
        }
    }
}

static void parse_object(const uint32_t *in, uint32_t count, int normals, int specular, const uint32_t *end)
{
    V3 p0, p1, p2, p3, point, normal;
    point = read_point(&in); xform_point(&point, G.matrix); p0 = point; focus(&point); push_point(point);
    point = read_point(&in); xform_point(&point, G.matrix); p1 = point; focus(&point); push_point(point);
    V3 r0 = p0, r1 = p1, r3 = p1;   /* the rasterizer's vertex slots (process_polygon): first, second, fourth */
    const uint32_t *obj = in - 6;   /* the object's first point, for SMOOTH SHADING's model-space corners */
    V3 m0 = { u2f(obj[0]), u2f(obj[1]), u2f(obj[2]) }, m1 = { u2f(obj[3]), u2f(obj[4]), u2f(obj[5]) }, mr0 = m0, mr1 = m1, mr3 = m1;
    if (m2geo_smooth_shading) smooth_prepass(obj, count, normals, end);
    for (uint32_t i = 0; i < count && in + 16 <= end; i++) {
        uint32_t attr = *in++;
        push(attr & 0x0003ffff);
        if (normals) { normal = read_point(&in); xform_vec(&normal, G.matrix); }
        if ((attr & 3) == 0) break;
        if (!normals) in += 3;   /* skip normal */
        point = read_point(&in);
        xform_point(&point, G.matrix);
        p2 = point;
        if (!normals) { normal = cross3(p0, p1, p2); normalize3(&normal); }
        V3 mn = { 0, 0, 1 };   /* model-space face normal (SMOOTH SHADING) */
        if (m2geo_smooth_shading) {
            if (normals) { const uint32_t *q = in - 6; mn = (V3){ u2f(q[0]), u2f(q[1]), u2f(q[2]) }; }
            else mn = (V3){ 0, 0, 0 };
        }
        const uint32_t *mp = in - 3;   /* p2 in model space */
        V3 mp2 = { u2f(mp[0]), u2f(mp[1]), u2f(mp[2]) }, mp3 = mp2;
        if (attr & 1) mp3 = (V3){ u2f(in[0]), u2f(in[1]), u2f(in[2]) };
        float dotl = dot3(normal, G.light), dotp = dot3(normal, point);
        int away = dotp < 0;
        /* SHALLOW ROAD: the hardware takes "facing away" from the stored normal alone; seen nearly edge-on, a
         * slightly tilted stored normal drops polygons that do face the camera (gaps where a road crests).
         * With the option, a polygon is dropped only when the plane through its first three corners (as the
         * rasterizer holds them), oriented by the stored normal, faces away too. */
        V3 c2 = point;
        if (away && m2geo_shallow_fill) {
            /* the rasterizer's corners v0..v3 = r1, r0, p2, p3, drawn as triangles (v0, v1, v2) and (v0, v2, v3);
             * a quad is kept if either half faces the camera (crests make road quads non-planar) */
            V3 g = cross3(r1, r0, c2);
            if (dot3(g, normal) < 0) { g.x = -g.x; g.y = -g.y; g.z = -g.z; }
            if (dot3(g, c2) >= 0) away = 0;
            if (away && (attr & 1)) {
                const uint32_t *ahead = in;
                V3 c3 = read_point(&ahead);
                xform_point(&c3, G.matrix);
                V3 h = cross3(r1, c2, c3);
                if (dot3(h, normal) < 0) { h.x = -h.x; h.y = -h.y; h.z = -h.z; }
                if (dot3(h, c3) >= 0) away = 0;
            }
        }
        focus(&point);
        /* the lighting also reads the side from the stored normal (light and camera on opposite sides =
         * ambient only): a polygon kept by SHALLOW ROAD is lit as the front face it is */
        float side = (dotp < 0 && !away) ? -dotp : dotp;
        int32_t luma = (int32_t)luminance(attr, normal, dotl, side, specular) + (away ? 0x100 : 0);
        vlum[0] = vlum[1] = vlum[2] = vlum[3] = -1;
        if (m2geo_smooth_shading) {
            if (!normals) { V3 c = cross3(mr0, mr1, mp2); float l = sqrtf(dot3(c, c)); if (l > 1e-9f) { mn.x = c.x / l; mn.y = c.y / l; mn.z = c.z / l; } }
            float ml = sqrtf(dot3(mn, mn));
            if (ml > 1e-9f) {
                V3 f = { mn.x / ml, mn.y / ml, mn.z / ml };
                const V3 *corner[4] = { &mr1, &mr0, &mp2, &mp3 };
                for (int k = 0; k < 4; k++) {
                    V3 cn = sm_normal(corner[k], f);
                    xform_vec(&cn, G.matrix);
                    normalize3(&cn);
                    vlum[k] = luminance(attr, cn, dot3(cn, G.light), side, specular);
                }
            }
        }
        float distance = G.coef[attr >> 27] * fabsf(dotp) * G.lod;
        push((uint32_t)luma << 15);
        push(f2u(distance) >> 8);
        push_point(point);
        if (attr & 1) {
            point = read_point(&in); xform_point(&point, G.matrix); p3 = point; focus(&point); push_point(point);
        } else {
            in += 3;
            p3 = p2;
        }
        /* the rasterizer's slots for the next polygon: a triangle copies its third corner into the fourth */
        r3 = (attr & 1) ? p3 : c2;
        mr3 = (attr & 1) ? mp3 : mp2;
        switch ((attr >> 8) & 3) {
        case 0: case 2: mr0 = mp2; mr1 = mr3; break;
        case 1: mr1 = mp2; break;
        case 3: mr0 = mr3; break;
        }
        switch ((attr >> 8) & 3) {
        case 0: case 2: r0 = c2; r1 = r3; break;
        case 1: r1 = c2; break;
        case 3: r0 = r3; break;
        }
        if (!normals) {
            switch ((attr >> 8) & 3) {
            case 0: case 2: p0 = p2; p1 = p3; break;
            case 1: p1 = p2; break;
            case 3: p0 = p3; break;
            }
        }
    }
    vlum[0] = vlum[1] = vlum[2] = vlum[3] = -1;   /* other polygon sources stay flat */
    push(0);
}

/* ---------------- geometry: commands ---------------- */
static const uint32_t *geo_command(uint32_t op, const uint32_t *in, const uint32_t *end, int *done)
{
    switch ((op >> 23) & 0x1f) {
    case 0x00: push(op >> 23); break;   /* nop */
    case 0x01: case 0x11: {             /* object data */
        uint32_t tpa = in[0], tha = in[1], oba = in[2], obc = in[3];
        in += 4;
        push(op >> 23); push(tpa); push(tha);
        const uint32_t *obp, *obend;
        if (oba & 0x01000000) { obp = &G.pram1[oba & 0x7fff]; obend = G.pram1 + 0x8000; }
        else if (oba & 0x00800000) { obp = &S->polygon_rom[oba & S->polygon_rom_mask]; obend = S->polygon_rom + S->polygon_rom_mask + 1; }
        else { obp = &G.pram0[oba & 0x7fff]; obend = G.pram0 + 0x8000; }
        if (obc == 0) obc = 0xfffff;
        cur_bank = (oba & 0x01800000) == 0x00800000 && (oba & 0x7fffff) >= M2GEO_BANK1_WORD;
        parse_object(obp, obc, (G.mode & 2) == 0, (G.mode & 1) != 0, obend);
        cur_bank = 0;
        break;
    }
    case 0x02: case 0x12: {             /* direct data */
        push((op >> 23) - 1);
        push(*in++); push(*in++);
        for (int i = 0; i < 6; i++) push((*in++) >> 8);
        uint32_t attr;
        while (in < end && ((attr = *in++) & 3) != 0) {
            push(attr & 0x00ffffff);
            push((*in++) >> 8);
            push((*in++) >> 8);
            for (int i = 0; i < 3; i++) push((*in++) >> 8);
            if (attr & 1) for (int i = 0; i < 3; i++) push((*in++) >> 8);
        }
        push(0);
        break;
    }
    case 0x03: case 0x13:               /* window data */
        push(op >> 23);
        R.cur_window++;
        for (int i = 0; i < 6; i++) { uint32_t y = *in++; push(((y & 0x0fff0000) >> 4) | (y & 0xfff)); }
        break;
    case 0x04: {                        /* texture data write */
        push(op >> 23);
        push(*in++);
        uint32_t count = *in++;
        push(count);
        for (uint32_t i = 0; i < count && in < end; i++) push(*in++);
        break;
    }
    case 0x05: case 0x15: {             /* polygon data (to polygon RAM) */
        uint32_t address = *in++, count = *in++;
        uint32_t *p = (address & 0x01000000) ? G.pram1 : G.pram0;
        for (uint32_t i = 0; i < count && in < end; i++) p[(address + i) & 0x7fff] = *in++;
        break;
    }
    case 0x06: {                        /* texture parameters */
        uint32_t index = (*in++) >> 2, count = *in++;
        for (uint32_t i = 0; i < count && in + 1 < end; i++) {
            uint32_t prm = *in++;
            index &= 0x1f;
            G.tp[index].diffuse = (float)(prm & 0xff);
            G.tp[index].ambient = (float)((prm >> 8) & 0xff);
            G.tp[index].spec_control = (prm >> 24) & 0xff;
            G.tp[index].spec_scale = (float)((prm >> 16) & 0xff);
            G.coef[index] = u2f(*in++);
            index = (index + 1) & 0x1f;
        }
        break;
    }
    case 0x07: case 0x17: G.mode = *in++; break;
    case 0x08: case 0x18: push(op >> 23); push((*in++) >> 8); break;
    case 0x09: case 0x19: G.focus.x = u2f(in[0]); G.focus.y = u2f(in[1]); in += 2; break;
    case 0x0a: case 0x1a: G.light = (V3){ u2f(in[0]), u2f(in[1]), u2f(in[2]) }; in += 3; break;
    case 0x0b: case 0x1b: for (int i = 0; i < 12; i++) G.matrix[i] = u2f(in[i]); in += 12; break;
    case 0x0c: case 0x1c: for (int i = 0; i < 3; i++) G.matrix[9 + i] = u2f(in[i]); in += 3; break;
    case 0x0d: in += 2; break;          /* data memory push: unsupported in MAME too */
    case 0x0e: {                        /* test: FIFO pattern, then ROM checksums (results only logged) */
        in += 32;
        uint32_t blocks = *in++;
        in += 3 * blocks;
        break;
    }
    case 0x0f: case 0x1f: push(0xff000000); *done = 1; return in;   /* end */
    case 0x10: in++; break;             /* dummy */
    case 0x14: {                        /* log data write */
        push(op >> 23);
        push(*in++);
        uint32_t count = *in++;
        push(count << 2);
        for (uint32_t i = 0; i < count && in < end; i++) {
            uint32_t d = *in++;
            push(d & 0xff); push((d >> 8) & 0xff); push((d >> 16) & 0xff); push((d >> 24) & 0xff);
        }
        break;
    }
    case 0x16: G.lod = u2f(*in++); break;
    case 0x1d: {                        /* code upload: skipped, as MAME */
        in++;
        uint32_t count = *in++;
        in += 3 * count;
        break;
    }
    case 0x1e: in++; break;             /* code jump */
    }
    return in;
}

int m2geo_dump_frame = -1;   /* set by the host: dump this frame's commands */
uint32_t m2geo_course_cam[12];   /* capture */
int m2geo_trace_frame = -1;      /* capture: M2_GEOTRACE */
const uint16_t *m2geo_texture_ram(void) { return R.texture_ram; }   /* capture: geometrizer texture RAM (0x10000 u16) */
static int dump_left;

void m2geo_parse(const M2GeoSources *src, M2Frame *out)
{
    static int parsed;
    if (parsed++ == m2geo_dump_frame) dump_left = 40;
    S = src;
    F = out;
    F->count = 0;
    F->ops = F->unknown_ops = 0;
    R.polygon_z = 1e10f;
    R.cur_window = 0;
    R.master_z_clip = src->master_z_clip;
    const uint32_t *base = src->bufferram, *end = base + 0x8000;
    const uint32_t *in = base + ((src->read_start & 0x1ffff) / 4);
    int done = 0;
    for (uint32_t n = 0; !done && in < end && n < 0x8000; n++) {
        uint32_t op = *in++;
        if (op & 0x80000000u) { in = base + ((op & 0x1ffff) / 4); continue; }
        F->ops++;
        if (dump_left > 0) {   /* M2GEO_DUMP=n: print the first n commands of the next parsed frame */
            dump_left--;
            fprintf(stderr, "geo %05x op %02x:", (unsigned)((in - 1 - base) * 4), (op >> 23) & 0x1f);
            for (int k = 0; k < 12 && in + k < end; k++) fprintf(stderr, " %08x", in[k]);
            fprintf(stderr, "\n");
        }
        {   /* capture: keep the course camera (view matrix written by the course routine) of the last list */
            extern uint32_t geo_chain[0x8000][4];
            uint32_t o = (uint32_t)(in - 1 - base);
            if (((op >> 23) & 0x1f) == 0x0b && geo_chain[o][0] == 0x9b68c) memcpy(m2geo_course_cam, in, 48);
        }
        if (parsed - 1 == m2geo_trace_frame) {   /* capture (M2_GEOTRACE=<list>): each command with its writers, for tools/m2chars.py */
            extern uint32_t geo_chain[0x8000][4];
            uint32_t o = (uint32_t)(in - 1 - base), k = (op >> 23) & 0x1f;
            int nw = (k == 0x01 || k == 0x11) ? 4 : (k == 0x0b || k == 0x1b) ? 12 : (k == 0x0c || k == 0x1c) ? 3 : (k == 0x03 || k == 0x13) ? 6 : (k == 0x09 || k == 0x19) ? 2 : k == 0x06 ? 2 + 2 * (int)in[1] : (k == 0x07 || k == 0x17) ? 1 : (k == 0x0a || k == 0x1a) ? 3 : (k == 0x16) ? 1 : (k == 0x02 || k == 0x12) ? 8 : (k == 0x04) ? 3 : (k == 0x05 || k == 0x15) ? 2 : (k == 0x08 || k == 0x18) ? 1 : -1;
            if (nw > 0) {
                fprintf(stderr, "T %05x op %02x mode %u by %08x %08x %08x %08x :", o * 4, k, (unsigned)G.mode, geo_chain[o][0], geo_chain[o][1], geo_chain[o][2], geo_chain[o][3]);
                for (int j = 0; j < nw; j++) fprintf(stderr, " %08x", in[j]);
                fprintf(stderr, "\n");
            }
        }
        in = geo_command(op, in, end, &done);
        if (in > end) break;
    }
    F->windows = R.cur_window;
}
