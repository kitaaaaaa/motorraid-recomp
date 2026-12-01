#include <stdlib.h>
#include <string.h>
#include "model2.h"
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
/* HEAD CAMERA (Manx TT, graphics menu ONBOARD RIDER): the player's head is drawn by the game but not by us; its
 * matrix (the model's place relative to the game's camera) moves the next frame's view into the head.
 * The player's rider routines write the list words with these return addresses (measured with M2_GEOTRACE:
 * 0x51330 called from 0x4B288 in a race, 0x58670 called from 0x4B664 in attract mode); the head models are
 * recognised by their model-table words (set by main_win.c from part table entry 2) */
int m2geo_head_cam;
uint32_t m2geo_head_tag[8][2];
int m2geo_head_tags;
float m2geo_head_mat[12];   /* the last frame's head matrix */
int m2geo_head_seen;
static float head_raw[12];   /* the matrix the game sent, before the head correction */
static float head_corr[12];
static int head_corr_on;

static void mat_mul(float *o, const float *a, const float *b)   /* o = a after b (both in the 0x0B layout) */
{
    float r[12];
    for (int j = 0; j < 3; j++)
        for (int i = 0; i < 3; i++)
            r[3 * j + i] = a[i] * b[3 * j] + a[3 + i] * b[3 * j + 1] + a[6 + i] * b[3 * j + 2];
    for (int i = 0; i < 3; i++) r[9 + i] = a[i] * b[9] + a[3 + i] * b[10] + a[6 + i] * b[11] + a[9 + i];
    memcpy(o, r, sizeof r);
}

/* the view correction from the head's matrix H (q = A p + t, model to camera): camera space to head space */
int m2geo_head_correction(float *c, const float *h)
{
#ifdef M2_HEADLOG
    static int n;
    if (n++ % 10 == 0) {
        fprintf(stderr, "HEAD");
        for (int i = 0; i < 12; i++) fprintf(stderr, " %.4f", h[i]);
        fprintf(stderr, "\n");
    }
#endif
    (void)c; (void)h;
    return 0;
}

static void head_matrix(void)   /* G.matrix from the game's matrix, through the head correction */
{
    if (head_corr_on) mat_mul(G.matrix, head_corr, head_raw);
    else memcpy(G.matrix, head_raw, sizeof head_raw);
}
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

float m2geo_viz_focal = 1.0f;   /* the visualizer's on-bike zoom: the focal lengths x this (field of view) */
static void focus(V3 *p) { p->x *= G.focus.x * m2geo_viz_focal; p->y *= G.focus.y * m2geo_viz_focal; }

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
        if (m2geo_head_cam) {   /* the player's head: keep its matrix, do not draw it */
            extern uint32_t geo_chain[0x8000][4];
            uint32_t w = geo_chain[(uint32_t)(in - 1 - S->bufferram) & 0x7fff][0];
            int head = 0;
            for (int i = 0; i < m2geo_head_tags && !head; i++) head = m2geo_head_tag[i][0] == tpa && m2geo_head_tag[i][1] == tha;
            if (head && (w == 0x4b28c || w == 0x4b668)) {
                memcpy(m2geo_head_mat, head_raw, sizeof head_raw);
                m2geo_head_seen = 1;
                in += 4;
                break;
            }
        }
        in += 4;
        push(op >> 23); push(tpa); push(tha);
        const uint32_t *obp, *obend;
        if (oba & 0x01000000) { obp = &G.pram1[oba & 0x7fff]; obend = G.pram1 + 0x8000; }
        else if (oba & 0x00800000) { obp = &S->polygon_rom[oba & S->polygon_rom_mask]; obend = S->polygon_rom + S->polygon_rom_mask + 1; }
        else { obp = &G.pram0[oba & 0x7fff]; obend = G.pram0 + 0x8000; }
        {   /* scratch (cabinet visualizer): interpolation between two recorded frames. Mode 1 (the other frame) records each
             * object's matrix by (object, occurrence); mode 2 (the frame drawn) moves each matrix that fraction of the way to
             * the other frame's, and the cabinet pose mesh (an anchor: Manx TT bakes one mesh per pose, all alike) is drawn
             * with its vertices blended the same fraction towards the other frame's pose mesh */
            extern int m2geo_viz_interp; extern float m2geo_viz_t; int m2geo_viz_is_anchor(uint32_t a);
            extern int m2geo_viz_iocc(uint32_t oba); extern void m2geo_viz_irec(uint32_t oba, int occ, int anc, const float *m);
            extern const float *m2geo_viz_ifind(uint32_t oba, int occ, int anc, uint32_t *anc_oba);
            if (m2geo_viz_interp) {
                int occ = m2geo_viz_iocc(oba), anc = m2geo_viz_is_anchor(oba);
                if (m2geo_viz_interp == 1) m2geo_viz_irec(oba, occ, anc, G.matrix);
                else {
                    uint32_t other = 0;
                    const float *mj = m2geo_viz_ifind(oba, occ, anc, &other);
                    if (mj) for (int i = 0; i < 12; i++) G.matrix[i] += (mj[i] - G.matrix[i]) * m2geo_viz_t;
                    if (anc && other && other != oba && (other & 0x01800000) == 0x00800000 && (oba & 0x01800000) == 0x00800000) {
                        static uint32_t blend[0x8000];
                        const uint32_t *a = obp, *b = &S->polygon_rom[other & S->polygon_rom_mask];
                        float fa, fb;
                        uint32_t n = 0;
                        #define BLEND_WORD() do { memcpy(&fa, &a[n], 4); memcpy(&fb, &b[n], 4); fa += (fb - fa) * m2geo_viz_t; memcpy(&blend[n], &fa, 4); n++; } while (0)
                        for (int i = 0; i < 6; i++) BLEND_WORD();   /* p0, p1 */
                        for (uint32_t pi = 0; pi < obc && n + 11 < 0x8000 && (a + n) < obend; pi++) {
                            uint32_t attr = a[n];
                            if ((attr & 3) == 0 || b[n] != attr) break;   /* the end, or the two meshes differ here */
                            blend[n++] = attr;
                            for (int i = 0; i < 9; i++) BLEND_WORD();   /* normal, p2, p3 */
                        }
                        #undef BLEND_WORD
                        blend[n] = 0;
                        obp = blend; obend = blend + n + 1;
                    }
                }
            }
        }
        if (obc == 0) obc = 0xfffff;
        cur_bank = (oba & 0x01800000) == 0x00800000 && (oba & 0x7fffff) >= M2GEO_BANK1_WORD;
        {   /* scratch (cabinet visualizer): objects carried by the cabinet bike get an extra camera-space transform */
            extern int m2geo_viz_n; extern uint32_t m2geo_viz_oba[512]; extern float m2geo_viz_x[12];
            extern uint32_t m2geo_viz_skip, m2geo_viz_skip2;   /* the visualizer's framing pass: leave this object out */
            int skip_from = (m2geo_viz_skip && (oba == m2geo_viz_skip || oba == m2geo_viz_skip2)) ? F->count : -1;
            int hit = 0; for (int k = 0; k < m2geo_viz_n; k++) if (m2geo_viz_oba[k] == oba) hit = 1;
            float keep[12]; memcpy(keep, G.matrix, sizeof keep);
            { extern float m2geo_viz_view_maxz; extern float m2geo_viz_fx, m2geo_viz_fy;   /* the focal lengths the scene's objects use */
              if (keep[11] < m2geo_viz_view_maxz) { m2geo_viz_fx = G.focus.x; m2geo_viz_fy = G.focus.y; } }
            extern int m2geo_viz_view_on; extern float m2geo_viz_view[12], m2geo_viz_view_maxz;
            for (int pass = 0; pass < 2; pass++) {   /* carried objects: X; then the view turn: every object nearer than maxz */
                const float *X = pass ? m2geo_viz_view : m2geo_viz_x, *M = G.matrix; float r[12];
                if (pass == 0 && !hit) continue;
                if (pass == 1) {   /* the rider's head (on-bike camera): its matrix before the view turn */
                    extern uint32_t m2geo_viz_head_oba; extern float m2geo_viz_head_m[12]; extern int m2geo_viz_head_have;
                    if (oba == m2geo_viz_head_oba) { memcpy(m2geo_viz_head_m, G.matrix, sizeof m2geo_viz_head_m); m2geo_viz_head_have = 1; }
                }
                if (pass == 1 && !(m2geo_viz_view_on && keep[11] < m2geo_viz_view_maxz)) continue;
                for (int c = 0; c < 3; c++) for (int i = 0; i < 3; i++) r[c * 3 + i] = X[i] * M[c * 3] + X[3 + i] * M[c * 3 + 1] + X[6 + i] * M[c * 3 + 2];
                for (int i = 0; i < 3; i++) r[9 + i] = X[i] * M[9] + X[3 + i] * M[10] + X[6 + i] * M[11] + X[9 + i];
                memcpy(G.matrix, r, sizeof r);
            }
            float anchor_m[12]; memcpy(anchor_m, G.matrix, sizeof anchor_m);   /* the cabinet parts go with this matrix */
            if (hit) {   /* a carried anchor (Manx TT's cabinet pose): the parts stay where the game drew it, only the view turn */
                memcpy(anchor_m, keep, sizeof anchor_m);
                if (m2geo_viz_view_on && keep[11] < m2geo_viz_view_maxz) {
                    const float *X = m2geo_viz_view, *M = keep;
                    for (int c = 0; c < 3; c++) for (int i = 0; i < 3; i++) anchor_m[c * 3 + i] = X[i] * M[c * 3] + X[3 + i] * M[c * 3 + 1] + X[6 + i] * M[c * 3 + 2];
                    for (int i = 0; i < 3; i++) anchor_m[9 + i] = X[i] * M[9] + X[3 + i] * M[10] + X[6 + i] * M[11] + X[9 + i];
                }
            }
            if (skip_from >= 0) G.matrix[11] += 1.0e6f;   /* framing pass: drawn far away, past the depth the visualizer measures */
            { extern uint32_t m2geo_viz_head_oba; extern int m2geo_viz_head_hide;   /* on-bike camera: the head we look out of, left out */
              if (m2geo_viz_head_hide && oba == m2geo_viz_head_oba) G.matrix[11] += 1.0e6f; }
            { extern int m2video_viz_bg_on;   /* a background colour picked (B): the far backdrop (Motor Raid's, past maxz) left out the same way */
              if (m2video_viz_bg_on && m2geo_viz_view_on && keep[11] >= m2geo_viz_view_maxz) G.matrix[11] += 1.0e6f; }
            {   /* measuring pass (cabinet visualizer): every point of the object, camera space, as parse_object reads them */
                extern int m2geo_viz_measure, m2geo_viz_npts, m2geo_viz_cap; extern float (*m2geo_viz_pts)[3];
                if (m2geo_viz_measure && skip_from < 0 && keep[11] < m2geo_viz_view_maxz) {
                    { static int shown; if (getenv("CABVIZ_DEBUG") && shown < 4) { shown++; fprintf(stdout, "measure oba %06x obc %u words %08x %08x %08x %08x %08x %08x  m %g %g %g  t %g %g %g\n", oba, obc, obp[0], obp[1], obp[2], obp[3], obp[4], obp[5], G.matrix[0], G.matrix[4], G.matrix[8], G.matrix[9], G.matrix[10], G.matrix[11]); } }
                    const uint32_t *q = obp;
                    for (uint32_t i = 0; q + 3 <= obend; i++) {
                        int npt = i == 0 ? 2 : 0;
                        if (i > 0) { if (i > obc || q + 10 > obend) break; uint32_t at = *q++; if ((at & 3) == 0) break; q += 3; npt = (at & 1) ? 2 : 1; }
                        for (int k = 0; k < (i == 0 ? 2 : 2); k++) {
                            V3 pt = read_point(&q);
                            if (k < npt) { xform_point(&pt, G.matrix);
                                if (m2geo_viz_npts < m2geo_viz_cap) { m2geo_viz_pts[m2geo_viz_npts][0] = pt.x; m2geo_viz_pts[m2geo_viz_npts][1] = pt.y; m2geo_viz_pts[m2geo_viz_npts][2] = pt.z; m2geo_viz_npts++; } }
                        }
                    }
                }
            }
            parse_object(obp, obc, (G.mode & 2) == 0, (G.mode & 1) != 0, obend);
            memcpy(G.matrix, keep, sizeof keep);
            {   /* the rest of the cabinet (the visualizer's own model), in this object's space */
                extern void (*m2geo_viz_after)(const float *m); extern int m2geo_viz_is_anchor(uint32_t oba);
                if (m2geo_viz_after && m2geo_viz_is_anchor(oba)) m2geo_viz_after(anchor_m);
            }
        }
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
    case 0x0b: case 0x1b: for (int i = 0; i < 12; i++) head_raw[i] = u2f(in[i]); in += 12; head_matrix(); break;
    case 0x0c: case 0x1c: for (int i = 0; i < 3; i++) head_raw[9 + i] = u2f(in[i]); in += 3; head_matrix(); break;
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
    {   /* scratch: M2_CAPTURE=lo-hi:file -- the cabinet visualizer's data: geometrizer + video state at list lo,
         * then every list's buffer RAM (the game's own display lists) up to hi */
        static FILE *capf; static int clo = -2, chi = -1;
        if (clo == -2) { const char *e = getenv("M2_CAPTURE"); char path[512]; clo = -1;
            if (e && sscanf(e, "%d-%d:%511s", &clo, &chi, path) == 3) capf = fopen(path, "wb"); }
        int idx = parsed - 1;
        if (capf && idx >= clo && idx <= chi) {
            extern M2 m2;
            if (idx == clo) {
                uint32_t hdr[8] = { 0x31424143u, (uint32_t)clo, (uint32_t)chi, (uint32_t)sizeof G, (uint32_t)sizeof R, 0, 0, 0 };
                hdr[5] = (uint32_t)(m2.stub[0x104] ? *(int16_t *)m2.stub[0x104] : 0); hdr[6] = (uint32_t)(m2.stub[0x106] ? *(int16_t *)m2.stub[0x106] : 0);
                fwrite(hdr, 4, 8, capf); fwrite(&G, sizeof G, 1, capf); fwrite(&R, sizeof R, 1, capf);
                fwrite(m2.texram0, 4, 0x80000, capf); fwrite(m2.texram1, 4, 0x80000, capf);
                fwrite(m2.pal_page, 1, 0x4000, capf); fwrite(m2.xlat_page, 1, 0xc004, capf); fwrite(m2.lumaram, 1, 0x8000, capf);
                fwrite(m2.tile_ram, 1, 0x10000, capf); fwrite(m2.char_ram, 1, 0x80000, capf); fwrite(m2.tile_writer, 4, 0x4000, capf);
            }
            {   /* M2_CAPTURE_VIDEO=n:file -- the video state (texture sheets, palette, colour tables, luma, tilemap) at list n */
                static int vn = -2; static char vpath[512];
                if (vn == -2) { const char *e = getenv("M2_CAPTURE_VIDEO"); vn = -1; if (e) sscanf(e, "%d:%511s", &vn, vpath); }
                if (idx == vn) {
                    FILE *vf = fopen(vpath, "wb");
                    fwrite(m2.texram0, 4, 0x80000, vf); fwrite(m2.texram1, 4, 0x80000, vf);
                    fwrite(m2.pal_page, 1, 0x4000, vf); fwrite(m2.xlat_page, 1, 0xc004, vf); fwrite(m2.lumaram, 1, 0x8000, vf);
                    fwrite(m2.tile_ram, 1, 0x10000, vf); fwrite(m2.char_ram, 1, 0x80000, vf); fwrite(m2.tile_writer, 4, 0x4000, vf);
                    fclose(vf);
                }
            }
            uint32_t fh[2] = { src->read_start, src->master_z_clip };
            fwrite(fh, 4, 2, capf); fwrite(src->bufferram, 4, 0x8000, capf);
            if (idx == chi) { fclose(capf); capf = NULL; fprintf(stderr, "capture: lists %d-%d written\n", clo, chi); }
        }
    }
    S = src;
    F = out;
    head_corr_on = 0;
    if (m2geo_head_cam && m2geo_head_seen) head_corr_on = m2geo_head_correction(head_corr, m2geo_head_mat);
    m2geo_head_seen = 0;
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
        static int rlo = -2, rhi = -2;   /* scratch: M2_GEOTRACE_RANGE=lo-hi traces every list in the range */
        if (rlo == -2) { const char *e = getenv("M2_GEOTRACE_RANGE"); rlo = rhi = -1; if (e) sscanf(e, "%d-%d", &rlo, &rhi); }
        if (n == 0 && (int)parsed - 1 >= rlo && (int)parsed - 1 <= rhi) { extern M2 m2; fprintf(stderr, "FRAME %d vblank %llu vc %u\n", (int)parsed - 1, (unsigned long long)m2.frame, (unsigned)m2.videocontrol); }
        if (parsed - 1 == m2geo_trace_frame || ((int)parsed - 1 >= rlo && (int)parsed - 1 <= rhi)) {   /* capture (M2_GEOTRACE=<list>): each command with its writers, for tools/m2chars.py */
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

/* scratch: the cabinet visualizer restores the captured geometrizer state (same source, same layout) */
int m2geo_cap_state(const void *g, uint32_t gsize, const void *r, uint32_t rsize)
{
    if (gsize != sizeof G || rsize != sizeof R) return 0;
    memcpy(&G, g, sizeof G); memcpy(&R, r, sizeof R);
    return 1;
}

int m2geo_viz_n; uint32_t m2geo_viz_oba[512]; float m2geo_viz_x[12] = { 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0 };   /* identity until the visualizer sets it */
int m2geo_viz_view_on; float m2geo_viz_view[12] = { 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0 }, m2geo_viz_view_maxz = 1e30f;
float m2geo_viz_fx = 1, m2geo_viz_fy = 1;
void m2geo_viz_focus(float *fx, float *fy) { *fx = m2geo_viz_fx; *fy = m2geo_viz_fy; }   /* focal lengths of the last object nearer than maxz */
uint32_t m2geo_viz_skip, m2geo_viz_skip2;
int m2geo_viz_measure, m2geo_viz_npts, m2geo_viz_cap; float (*m2geo_viz_pts)[3];

/* the rest of the cabinet (DX cabinet visualizer): after an anchor object (the game's cabinet base), the visualizer
 * draws its own polygon data (the Model 2 object layout) with that object's matrix, as op 01 would */
void (*m2geo_viz_after)(const float *m);
uint32_t m2geo_viz_anchors[128]; int m2geo_viz_nanchors;
int m2geo_viz_is_anchor(uint32_t oba)
{
    for (int i = 0; i < m2geo_viz_nanchors; i++) if (m2geo_viz_anchors[i] == oba) return 1;
    return 0;
}
void m2geo_viz_object(const uint32_t *obj, uint32_t count, const uint32_t *end, uint32_t tpa, uint32_t tha, const float *m, int bank)
{
    float keep[12]; memcpy(keep, G.matrix, sizeof keep); memcpy(G.matrix, m, sizeof keep);
    if (m2geo_viz_measure) {   /* framing pass: its points too */
        const uint32_t *q = obj;
        for (uint32_t i = 0; i <= count && q + 6 <= end; i++) {
            if (i > 0) { if ((*q & 3) == 0) break; q += 4; }
            for (int k = 0; k < 2; k++) {
                V3 pt = read_point(&q); xform_point(&pt, G.matrix);
                if (m2geo_viz_npts < m2geo_viz_cap) { m2geo_viz_pts[m2geo_viz_npts][0] = pt.x; m2geo_viz_pts[m2geo_viz_npts][1] = pt.y; m2geo_viz_pts[m2geo_viz_npts][2] = pt.z; m2geo_viz_npts++; }
            }
        }
    }
    push(1); push(tpa); push(tha);
    cur_bank = (uint8_t)bank;
    parse_object(obj, count, 1, 0, end);
    cur_bank = 0;
    memcpy(G.matrix, keep, sizeof keep);
}

uint32_t m2geo_viz_head_oba; float m2geo_viz_head_m[12]; int m2geo_viz_head_have, m2geo_viz_head_hide;   /* on-bike camera */

/* the visualizer's interpolation between two recorded frames (see the object command) */
int m2geo_viz_interp; float m2geo_viz_t;
#define VIZ_IMAX 4096
static struct { uint32_t oba; int occ; float m[12]; } viz_ient[VIZ_IMAX];
static int viz_nient, viz_ianc_have;
static uint32_t viz_ianc_oba; static float viz_ianc_m[12];
static struct { uint32_t oba; int n; } viz_occ[VIZ_IMAX]; static int viz_nocc;
void m2geo_viz_interp_begin(int mode, float t)   /* 1: record the other frame; 2: draw this one t of the way to it; 0: off */
{
    m2geo_viz_interp = mode; m2geo_viz_t = t; viz_nocc = 0;
    if (mode == 1) { viz_nient = 0; viz_ianc_have = 0; }
}
int m2geo_viz_iocc(uint32_t oba)
{
    for (int k = 0; k < viz_nocc; k++) if (viz_occ[k].oba == oba) return ++viz_occ[k].n;
    if (viz_nocc < VIZ_IMAX) { viz_occ[viz_nocc].oba = oba; viz_occ[viz_nocc++].n = 0; }
    return 0;
}
void m2geo_viz_irec(uint32_t oba, int occ, int anc, const float *m)
{
    if (anc) { if (!viz_ianc_have) { viz_ianc_have = 1; viz_ianc_oba = oba; memcpy(viz_ianc_m, m, sizeof viz_ianc_m); } return; }
    if (viz_nient < VIZ_IMAX) { viz_ient[viz_nient].oba = oba; viz_ient[viz_nient].occ = occ; memcpy(viz_ient[viz_nient].m, m, 48); viz_nient++; }
}
const float *m2geo_viz_ifind(uint32_t oba, int occ, int anc, uint32_t *anc_oba)
{
    if (anc) { if (!viz_ianc_have) return NULL; *anc_oba = viz_ianc_oba; return viz_ianc_m; }
    for (int k = 0; k < viz_nient; k++) if (viz_ient[k].oba == oba && viz_ient[k].occ == occ) return viz_ient[k].m;
    return NULL;
}
