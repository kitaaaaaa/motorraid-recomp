/* DX cabinet physics visualizer: the game's own DX start-sequence display lists (captured, M2_CAPTURE), drawn by
 * the port's renderer (src/video/m2geo.c + m2video.c), with the simulated cabinet bike's lean choosing which
 * recorded frame is shown (the frame whose measured cabinet tilt is nearest the lean).
 *
 * Physics: Manx TT DX -- src/board/cabinet.c (the build's own motorised bike: motor level 0..14 from the game,
 * motor torque 8-25 N.m, rider weight, gyroscopic mode at the game's speed); Motor Raid DX -- src/platform/input_win.c's model (constant centring force).
 *
 * usage: cabviz_<game>.exe <capture .cab> <tilt .txt> <rom folder> [game exe]
 *   game exe: motoraid_dx.exe / manx_dx.exe; its picture goes on the cabinet model's screen. With none running, the
 *   visualizer starts this one with its window hidden (and closes it on exit).
 * keys: Left/Right or A/D (or pad stick) lean    Page Up/Down motor level (Manx)    7/8 motor torque down/up (Manx)
 *       mouse drag (left button) or pad right stick: turn the cabinet and rider round
 *       L lock (motor holds the bike centred)    P play the recorded sequence as the game showed it    T 2D layer
 *       S the cabinet screen: the game's picture on / off
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <xinput.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "video/glload.h"
#include "video/m2geo.h"
#include "video/m2video.h"

#include "board/model2.h"
M2 m2;                            /* referenced by the renderer copy's capture / trace paths only (unused here) */
uint32_t geo_chain[0x8000][4];
int m2geo_cluster_on; float m2geo_cluster[4];   /* the race HUD's dial cluster turn (src/video/m2geo.c): off here */
int m2geo_cap_state(const void *g, uint32_t gsize, const void *r, uint32_t rsize);
void m2geo_viz_focus(float *fx, float *fy);
#ifdef CAB_MANX
float cabinet_step(float stick, float dt);
void cabinet_command(uint8_t raw);
void cabinet_set_motor_nm(float nm), cabinet_set_rider_kg(float kg), cabinet_set_gyro(int on), cabinet_set_speed(float ms);
#define GAME "Manx TT DX"
#define RIGHT_TILT 1.0f    /* measured (side.py): a positive cabinet tilt leans the bike to the rider's right */
/* on-bike camera: the rider's head = the highest of the rider's parts (caller 5b70c) at the upright frame (1012),
 * object 81d791; the eye at its vertices' centre, in its own space */
#define HEAD_OBA 0x81d791u
static const float HEAD_C[3] = { 1.5554f, 0.0855f, -0.0117f };
#else
#define GAME "Motor Raid DX"
#define RIGHT_TILT -1.0f   /* measured (side.py): a positive cabinet tilt leans the bike to the rider's left */
/* on-bike camera: the rider's head = the highest of the rider's parts (caller 95e8) at the upright frame (1970),
 * object 80176c; the eye at its vertices' centre, in its own space */
#define HEAD_OBA 0x80176cu
static const float HEAD_C[3] = { 0.4906f, 1.2203f, -0.0001f };
#endif
void cabmenu_draw(int w, int h, const char *title, const char *sub, const char **labels, const char **values, int n, int sel,
                  const char *help, float t);

static uint8_t *read_all(const char *path, size_t *n)
{
    FILE *f = fopen(path, "rb");
    if (!f) { MessageBoxA(NULL, path, "cabviz: can't open", MB_OK); exit(1); }
    fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc(sz); fread(b, 1, sz, f); fclose(f);
    if (n) *n = (size_t)sz;
    return b;
}

static void load32_word(uint8_t *dst, const char *dir, const char *even, const char *odd, size_t each)
{   /* as src/board/model2.c: 16-bit halves interleaved into 32-bit words */
    char p[1024];
    snprintf(p, sizeof p, "%s/%s", dir, even); uint8_t *e = read_all(p, NULL);
    snprintf(p, sizeof p, "%s/%s", dir, odd); uint8_t *o = read_all(p, NULL);
    for (size_t i = 0; i < each; i += 2) { memcpy(dst + i * 2, e + i, 2); memcpy(dst + i * 2 + 2, o + i, 2); }
    free(e); free(o);
}

/* geometrizer 3x4 matrices (columns c0 c1 c2 t, as m2geo.c xform_point) */
static void m_mul(float *r, const float *a, const float *b)
{
    float o[12];
    for (int c = 0; c < 3; c++) for (int i = 0; i < 3; i++) o[c * 3 + i] = a[i] * b[c * 3] + a[3 + i] * b[c * 3 + 1] + a[6 + i] * b[c * 3 + 2];
    for (int i = 0; i < 3; i++) o[9 + i] = a[i] * b[9] + a[3 + i] * b[10] + a[6 + i] * b[11] + a[9 + i];
    memcpy(r, o, sizeof o);
}
static void m_inv_rigid(float *r, const float *m)   /* rotation + translation */
{
    float o[12];
    for (int c = 0; c < 3; c++) for (int i = 0; i < 3; i++) o[c * 3 + i] = m[i * 3 + c];
    for (int i = 0; i < 3; i++) o[9 + i] = -(o[i] * m[9] + o[3 + i] * m[10] + o[6 + i] * m[11]);
    memcpy(r, o, sizeof o);
}
static void m_inv(float *r, const float *m)   /* general 3x3 + translation */
{
    float a = m[0], b = m[3], c = m[6], d = m[1], e = m[4], f = m[7], g = m[2], h = m[5], k = m[8];
    float det = a * (e * k - f * h) - b * (d * k - f * g) + c * (d * h - e * g), o[12];
    float I[9] = { (e * k - f * h) / det, (c * h - b * k) / det, (b * f - c * e) / det,
                   (f * g - d * k) / det, (a * k - c * g) / det, (c * d - a * f) / det,
                   (d * h - e * g) / det, (b * g - a * h) / det, (a * e - b * d) / det };   /* row-major inverse */
    for (int col = 0; col < 3; col++) for (int row = 0; row < 3; row++) o[col * 3 + row] = I[row * 3 + col];
    for (int i = 0; i < 3; i++) o[9 + i] = -(o[i] * m[9] + o[3 + i] * m[10] + o[6 + i] * m[11]);
    memcpy(r, o, sizeof o);
}
/* Motor Raid DX body pose vs the base (measured, pivot.py): turn about axis through the base origin + sideways slide */
static float mr_axis[3], (*mr_slide)[4]; static int mr_nslide;   /* per tilt: x y z shift (Motor Raid: x only; Manx TT: manx_pivot.py) */
static void slide(float a, float *o)
{
    int n = mr_nslide, i = 1;
    while (i < n - 1 && mr_slide[i][0] < a) i++;   /* the segment around a (the end segments carry on past the table) */
    float a0 = mr_slide[i - 1][0], a1 = mr_slide[i][0];
    for (int k = 0; k < 3; k++) { float x0 = mr_slide[i - 1][1 + k], x1 = mr_slide[i][1 + k]; o[k] = a1 == a0 ? x0 : x0 + (x1 - x0) * (a - a0) / (a1 - a0); }
}
static void body_pose(float *r, float a)
{
    float x = mr_axis[0], y = mr_axis[1], z = mr_axis[2], c = cosf(a), s = sinf(a), t = 1 - c;
    float R[3][3] = { { t * x * x + c, t * x * y - s * z, t * x * z + s * y }, { t * x * y + s * z, t * y * y + c, t * y * z - s * x },
                      { t * x * z - s * y, t * y * z + s * x, t * z * z + c } };
    for (int col = 0; col < 3; col++) for (int row = 0; row < 3; row++) r[col * 3 + row] = R[row][col];
    slide(a, r + 9);   /* the turn about the axis through the origin, then the measured shift */
}
extern int m2geo_viz_n; extern uint32_t m2geo_viz_oba[512]; extern float m2geo_viz_x[12];

extern int m2geo_viz_view_on; extern float m2geo_viz_view[12], m2geo_viz_view_maxz;
static float view_yaw, view_pitch;          /* turning the cabinet and rider for a look round: mouse drag / right stick */
static int drag, drag_x, drag_y;
static void rot_axis(float *r, const float *u, float a)   /* 3x3 (columns) turning by a about unit axis u */
{
    float x = u[0], y = u[1], z = u[2], c = cosf(a), s = sinf(a), t = 1 - c;
    float R[3][3] = { { t * x * x + c, t * x * y - s * z, t * x * z + s * y }, { t * x * y + s * z, t * y * y + c, t * y * z - s * x },
                      { t * x * z - s * y, t * y * z + s * x, t * z * z + c } };
    for (int col = 0; col < 3; col++) for (int row = 0; row < 3; row++) r[col * 3 + row] = R[row][col];
}
static int running = 1, keys[256];
static float zoom = 1.0f;                   /* the look-round view's distance, x zoom: mouse wheel, + / -, pad shoulder buttons */
static int cam_onbike;                      /* on-bike camera: from the rider's head (C, or the F6 menu) */
static int menu_open;                       /* the F6 options menu */
static int game_attached;                   /* a game shows on the cabinet screen: Esc is the game's (its settings menu) */
static void zoom_by(float f) { zoom *= f; if (zoom < 0.15f) zoom = 0.15f; if (zoom > 5.0f) zoom = 5.0f; }
static LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m) {
    case WM_CLOSE: running = 0; return 0;
    case WM_MOUSEWHEEL: zoom_by(powf(0.9f, (float)(short)HIWORD(w) / 120.0f)); return 0;   /* wheel forward: nearer */
    case WM_KEYDOWN: if (w < 256) keys[w] = 1; if (w == VK_ESCAPE) { if (menu_open) menu_open = 0; else if (!game_attached) running = 0; } return 0;
    case WM_KEYUP: if (w < 256) keys[w] = 0; return 0;
    case WM_LBUTTONDOWN: drag = 1; drag_x = (short)LOWORD(l); drag_y = (short)HIWORD(l); SetCapture(h); return 0;
    case WM_LBUTTONUP: drag = 0; ReleaseCapture(); return 0;
    case WM_MOUSEMOVE:
        if (drag) {   /* 0.4 degrees per pixel */
            int x = (short)LOWORD(l), y = (short)HIWORD(l);
            view_yaw += (x - drag_x) * 0.4f / 57.29578f; view_pitch -= (y - drag_y) * 0.4f / 57.29578f;   /* drag down = see more of the top */
            drag_x = x; drag_y = y;
        }
        return 0;
    }
    return DefWindowProcA(h, m, w, l);
}
static int pressed(int k) { static int prev[256]; int r = keys[k] && !prev[k]; prev[k] = keys[k]; return r; }

/* ---- the rest of the cabinet: PTV with billboard and screen, front cabinet, coin chute tower, rear base ----------
 * <capture>_cabinet.txt (cabparts.py: measured from the DX manuals' drawings, scaled and placed by the handlebars),
 * one quad per line in the game cabinet model's space; drawn after the game's own cabinet base (<capture>_anchor.txt:
 * that object's addresses) with its matrix, through the same geometrizer as the game's polygons. Each material
 * becomes one object in the Model 2 polygon data layout; its texture points and header live in unused texture ROM. */
void m2geo_viz_object(const uint32_t *obj, uint32_t count, const uint32_t *end, uint32_t tpa, uint32_t tha, const float *m, int bank);
extern void (*m2geo_viz_after)(const float *m);
extern uint32_t m2geo_viz_anchors[128]; extern int m2geo_viz_nanchors;
void m2video_viz_screen(const void *bgra, int w, int h);
static uint32_t *cab_obj[3], cab_cnt[3], cab_words[3], cab_tpa[3], cab_tha[3];
void m2video_viz_art(const void *rgba, int w, int h);
#define CAB_TEX 0x600000u   /* u16 index in the texture ROM buffer: past both games' texture ROMs */
static uint32_t f2w(float f) { uint32_t w; memcpy(&w, &f, 4); return w; }
static void cab_draw(const float *m)
{
    static const int bank[3] = { 4, 3, 2 };   /* game polygons (bank 4: as bank 0, textures at full detail), panel art (bank 3), the screen (bank 2) */
    for (int k = 0; k < 3; k++) if (cab_cnt[k]) m2geo_viz_object(cab_obj[k], cab_cnt[k], cab_obj[k] + cab_words[k], cab_tpa[k], cab_tha[k], m, bank[k]);
}
/* the game palette's polygon colour whose displayed colour (palette value through the colour translation table, at
 * full brightness, MAME gamma: the renderer's flat-polygon colour) is nearest an 8-bit colour */
static const uint16_t *cab_xlat;
static int pal_disp(uint16_t c, int ch) { int v = cab_xlat[(ch * 32 + ((c >> (5 * ch)) & 31)) * 256 + 0x3f] & 0xff; v = (v - 64) * 255 / 191; return v < 0 ? 0 : v; }
static int pal_nearest(const uint16_t *pal, int r8, int g8, int b8)
{
    int best = 0, bd = 1 << 30;
    for (int i = 0; i < 0x400; i++) {
        uint16_t c = pal[0x1000 + i]; int dr = pal_disp(c, 0) - r8, dg = pal_disp(c, 1) - g8, db = pal_disp(c, 2) - b8;
        int d = dr * dr + dg * dg + db * db;
        if (d < bd) { bd = d; best = i; }
    }
    return best;
}
static int cab_load(const char *capture, uint16_t *tex, const uint16_t *pal, const uint16_t *xlat)
{
    cab_xlat = xlat;
    char p[1024]; snprintf(p, sizeof p, "%s", capture); char *dot = strstr(p, ".cab"); if (!dot) return 0;
    strcpy(dot, "_anchor.txt");
    FILE *f = fopen(p, "r"); if (!f) return 0;
    while (m2geo_viz_nanchors < 128 && fscanf(f, "%x", &m2geo_viz_anchors[m2geo_viz_nanchors]) == 1) m2geo_viz_nanchors++;
    fclose(f);
    strcpy(dot, "_art.raw");   /* panel art atlas (art.py): 1024 x 2048 RGBA, r g b = 5-bit colour components */
    f = fopen(p, "rb");
    if (f) { uint8_t *a = malloc(1024 * 2048 * 4); if (fread(a, 1, 1024 * 2048 * 4, f) == 1024 * 2048 * 4) m2video_viz_art(a, 1024, 2048); free(a); fclose(f); }
    strcpy(dot, "_cabinet.txt");
    f = fopen(p, "r"); if (!f) return 0;
    /* objects: 0 game polygons (flat colours, the game's textures, the surround; each quad its own texture header),
     * 1 panel art, 2 the screen */
    static float q[3][8192][23]; static uint16_t qh[3][8192][4]; static uint8_t qc[3][8192]; int nq[3] = { 0, 0, 0 };
    int dark = 0, best = 1 << 30;   /* the screen surround: the darkest polygon colour in the palette */
    for (int i = 0; i < 0x400; i++) { uint16_t c = pal[0x1000 + i]; int s = (c & 31) + ((c >> 5) & 31) + ((c >> 10) & 31); if (s < best) { best = s; dark = i; } }
    char line[1024];
    while (fgets(line, sizeof line, f)) {
        if (line[0] == '#') continue;
        int kind, a, b, c, d, n = 0, used; float v[23]; const char *s = line;
        if (sscanf(s, "%d %d %d %d %d%n", &kind, &a, &b, &c, &d, &used) != 5) continue;
        s += used;
        while (n < 23 && sscanf(s, "%f%n", &v[n], &used) == 1) { s += used; n++; }
        if (n != 23) continue;
        int coef = (kind >> 4) & 31; kind &= 15;   /* bits 4-8: the distance coefficient (attr bits 27-31: texture detail) */
        int k = kind == 2 ? 1 : kind == 3 ? 2 : 0;
        if (nq[k] >= 8192) continue;
        uint16_t *h = qh[k][nq[k]];
        if (kind == 0) { h[0] = 0x00c0; h[1] = 0; h[2] = 0; h[3] = (uint16_t)(pal_nearest(pal, a, b, c) << 6); }   /* flat */
        if (kind == 0 && getenv("CABVIZ_DEBUG")) { static int lastc = -1; int ix = pal_nearest(pal, a, b, c); if (ix != lastc) { lastc = ix; printf("flat %d %d %d -> %03x rgb5 %d %d %d\n", a, b, c, ix, pal[0x1000 + ix] & 31, (pal[0x1000 + ix] >> 5) & 31, (pal[0x1000 + ix] >> 10) & 31); } }
        else if (kind == 1) { h[0] = (uint16_t)a; h[1] = (uint16_t)b; h[2] = (uint16_t)c; h[3] = (uint16_t)d; }   /* the game's texture */
        else if (kind == 4) { h[0] = 0x00c0; h[1] = 0; h[2] = 0; h[3] = (uint16_t)(dark << 6); }
        else { h[0] = 0x00c0; h[1] = 0; h[2] = 0; h[3] = 0; }
        qc[k][nq[k]] = (uint8_t)coef;
        memcpy(q[k][nq[k]++], v, sizeof v);
    }
    fclose(f);
#ifdef CAB_MANX
    const uint32_t tp = 8;    /* the game's base slab polygons' lighting entry (attr bits 18-22) */
#else
    const uint32_t tp = 10;   /* the game's pedestal polygons' lighting entry */
#endif
    uint32_t t = CAB_TEX;
    for (int k = 0; k < 3; k++) {   /* texture headers: one per quad, in draw order (each drawn quad steps on by one) */
        cab_tha[k] = t;
        for (int i = 0; i < nq[k]; i++) { memcpy(tex + t, qh[k][i], 8); t += 4; }
        memset(tex + t, 0, 8); t += 4;
    }
    for (int k = 0; k < 3; k++) {
        if (!nq[k]) continue;
        uint32_t polys = 2 * (uint32_t)nq[k] - 1;           /* a hidden link polygon before each quad but the first */
        cab_words[k] = 6 + 10 * polys + 10;
        uint32_t *o = cab_obj[k] = calloc(cab_words[k], 4), *w = o;
        cab_tpa[k] = t; cab_cnt[k] = polys;
        const uint32_t real = 1u | (2u << 8) | (2u << 10) | (1u << 12) | (tp << 18), link = 1u | (0u << 8) | (2u << 10) | (tp << 18);
        for (int i = 0; i < nq[k]; i++) {
            const float *v = q[k][i], *A = v + 3, *B = v + 6, *C = v + 9, *D = v + 12, *uv = v + 15;
            /* corners A B C D drawn in that order: the first two go into the rasterizer's slots first (p0 = B, p1 = A,
             * or a hidden polygon whose new corners are B, A), then the quad brings C, D */
            if (i == 0) { for (int j = 0; j < 3; j++) w[j] = f2w(B[j]); for (int j = 0; j < 3; j++) w[3 + j] = f2w(A[j]); w += 6; }
            else {
                *w++ = link; for (int j = 0; j < 3; j++) *w++ = f2w(v[j]);
                for (int j = 0; j < 3; j++) *w++ = f2w(B[j]); for (int j = 0; j < 3; j++) *w++ = f2w(A[j]);
                memset(tex + t, 0, 16); t += 8;
            }
            *w++ = real | ((uint32_t)qc[k][i] << 27); for (int j = 0; j < 3; j++) *w++ = f2w(v[j]);
            for (int j = 0; j < 3; j++) *w++ = f2w(C[j]); for (int j = 0; j < 3; j++) *w++ = f2w(D[j]);
            for (int c = 0; c < 4; c++) { tex[t + 2 * c] = (uint16_t)(uv[2 * c + 1] * 4096.0f + 0.5f); tex[t + 2 * c + 1] = (uint16_t)(uv[2 * c] * 4096.0f + 0.5f); }   /* v, u */
            t += 8;
        }
    }
    m2geo_viz_after = cab_draw;
    return nq[0] + nq[1] + nq[2];
}

/* ---- the screen: the game's own picture, from a running motoraid_dx.exe / manx_dx.exe (src/main_win.c
 * cabscreen_publish); with none running, the visualizer starts its own copy with its window hidden ------------------ */
#define CABSCREEN_BYTES (32 + 2048 * 384 * 4)
static volatile uint32_t *scr_hd; static uint8_t *scr_px;
static uint32_t scr_seq; static int scr_have;
static HANDLE game_job; static DWORD game_pid;
static void screen_open(void)
{
#ifdef CAB_MANX
    HANDLE m = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, CABSCREEN_BYTES, "Local\\M2CabScreen_manx_dx");
#else
    HANDLE m = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, CABSCREEN_BYTES, "Local\\M2CabScreen_motoraid_dx");
#endif
    if (!m) return;
    uint8_t *v = MapViewOfFile(m, FILE_MAP_WRITE | FILE_MAP_READ, 0, 0, CABSCREEN_BYTES);
    if (!v) return;
    scr_hd = (volatile uint32_t *)v; scr_px = v + 32;
    scr_hd[4] = GetTickCount();
}
static void game_start(const char *exe)
{
    char dir[1024], cmd[1200]; snprintf(dir, sizeof dir, "%s", exe);
    char *s = strrchr(dir, '\\'), *s2 = strrchr(dir, '/'); if (s2 > s) s = s2; if (s) *s = 0; else strcpy(dir, ".");
    snprintf(cmd, sizeof cmd, "\"%s\" --hidden", exe);
    game_job = CreateJobObjectA(NULL, NULL);   /* the copy goes when the visualizer does */
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION li = { 0 }; li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(game_job, JobObjectExtendedLimitInformation, &li, sizeof li);
    STARTUPINFOA si = { sizeof si }; PROCESS_INFORMATION pi;
    if (CreateProcessA(exe, cmd, NULL, NULL, FALSE, CREATE_SUSPENDED, NULL, dir, &si, &pi)) {
        AssignProcessToJobObject(game_job, pi.hProcess); ResumeThread(pi.hThread);
        game_pid = pi.dwProcessId; CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
        printf("started %s (hidden) for the cabinet screen\n", exe);
    } else printf("could not start %s (error %lu)\n", exe, GetLastError());
}
/* a new game frame -> the screen's picture (the arcade's 496 x 384 middle of a widescreen frame); 1 if one came */
static int screen_poll(int on)
{
    static uint8_t crop[496 * 384 * 4]; static int was_on = -1;
    if (!scr_hd) return 0;
    scr_hd[4] = GetTickCount();
    uint32_t s0 = scr_hd[0];
    int got = 0;
    if (!(s0 & 1) && s0 != scr_seq && (!game_pid || scr_hd[3] == game_pid)) {
        int w = (int)scr_hd[1], h = (int)scr_hd[2];
        if (w >= 496 && w <= 2048 && h == 384) {
            int x0 = (w - 496) / 2;
            for (int y = 0; y < 384; y++) memcpy(crop + (size_t)y * 496 * 4, scr_px + ((size_t)y * w + x0) * 4, 496 * 4);
            MemoryBarrier();
            if (scr_hd[0] == s0) { scr_seq = s0; scr_have = got = 1; }
        }
    }
    static const uint8_t black[4] = { 0, 0, 0, 255 };
    if (on && scr_have && (got || was_on != 1)) { m2video_viz_screen(crop, 496, 384); was_on = 1; }
    else if ((!on || !scr_have) && was_on != 0) { m2video_viz_screen(black, 1, 1); was_on = 0; }
    return got;
}

/* Motor Raid DX's simulated bike (src/platform/input_win.c, kept identical) */
static float mr_lean, mr_vel;
static float mr_step(float stick, int locked, float dt)
{
    const float Kr = 100.0f, C = 20.0f, WEIGHT = 0.25f * Kr, CENTRE = 0.5f * Kr;
    if (dt > 0.1f) dt = 0.1f;
    for (float left = dt; left > 0; left -= 0.001f) {
        float h = left < 0.001f ? left : 0.001f;
        float rider = locked ? 0.0f : Kr * (stick - mr_lean);
        if (rider > Kr) rider = Kr;
        if (rider < -Kr) rider = -Kr;
        float acc = rider - (locked ? Kr : CENTRE) * mr_lean + WEIGHT * mr_lean - C * mr_vel;
        mr_vel += acc * h;
        mr_lean += mr_vel * h;
        if (mr_lean > 1.0f) { mr_lean = 1.0f; if (mr_vel > 0) mr_vel = 0; }
        if (mr_lean < -1.0f) { mr_lean = -1.0f; if (mr_vel < 0) mr_vel = 0; }
    }
    return mr_lean;
}

int main(int argc, char **argv)
{
    if (argc < 4) { MessageBoxA(NULL, "usage: cabviz <capture .cab> <tilt .txt> <rom folder>", "cabviz", MB_OK); return 1; }
    /* the game's polygon and texture ROMs, as the port loads them */
    uint32_t *poly = calloc(1, 0x2000000); uint16_t *tex = calloc(1, 0x1000000);
#ifdef CAB_MANX
    load32_word((uint8_t *)poly + 0x000000, argv[3], "mpr-18753.16", "mpr-18756.20", 0x200000);
    load32_word((uint8_t *)poly + 0x400000, argv[3], "mpr-18754.17", "mpr-18757.21", 0x200000);
    load32_word((uint8_t *)poly + 0x800000, argv[3], "mpr-18755.18", "mpr-18758.22", 0x200000);
    load32_word((uint8_t *)tex, argv[3], "mpr-18760.25", "mpr-18759.24", 0x200000);
#else
    load32_word((uint8_t *)poly + 0x0000000, argv[3], "mpr-20023.16", "mpr-20026.20", 0x400000);
    load32_word((uint8_t *)poly + 0x0800000, argv[3], "mpr-20024.17", "mpr-20027.21", 0x400000);
    load32_word((uint8_t *)poly + 0x1000000, argv[3], "mpr-20025.18", "mpr-20028.22", 0x400000);
    load32_word((uint8_t *)tex, argv[3], "mpr-20022.25", "mpr-20021.24", 0x400000);
#endif
    /* the capture: header, geometrizer state, video state, then each display list */
    size_t csz; uint8_t *cap = read_all(argv[1], &csz), *p = cap;
    uint32_t hdr[8]; memcpy(hdr, p, 32); p += 32;
    if (hdr[0] != 0x31424143u) { MessageBoxA(NULL, "not a cabinet capture", "cabviz", MB_OK); return 1; }
    int nframes = (int)(hdr[2] - hdr[1] + 1);
    if (!m2geo_cap_state(p, hdr[3], p + hdr[3], hdr[4])) { MessageBoxA(NULL, "capture made by another renderer build", "cabviz", MB_OK); return 1; }
    p += hdr[3] + hdr[4];
    const uint32_t *texram0 = (const uint32_t *)p; p += 0x200000;
    const uint32_t *texram1 = (const uint32_t *)p; p += 0x200000;
    const uint16_t *pal = (const uint16_t *)p; p += 0x4000;
    const uint16_t *xlat = (const uint16_t *)p; p += 0xc004;
    const uint8_t *luma = p; p += 0x8000;
    const uint8_t *tile = p; p += 0x10000;
    const uint8_t *chr = p; p += 0x80000;
    const uint32_t *writer = (const uint32_t *)p; p += 0x10000;
    {   /* <capture>.video (M2_CAPTURE_VIDEO): the video state from a frame inside the sequence, used instead */
        char vp[1024]; snprintf(vp, sizeof vp, "%s.video", argv[1]);
        FILE *vf = fopen(vp, "rb");
        if (vf) {
            fclose(vf); uint8_t *v = read_all(vp, NULL);
            texram0 = (const uint32_t *)v; texram1 = (const uint32_t *)(v + 0x200000);
            pal = (const uint16_t *)(v + 0x400000); xlat = (const uint16_t *)(v + 0x404000); luma = v + 0x410004;
            tile = v + 0x418004; chr = v + 0x428004; writer = (const uint32_t *)(v + 0x4a8004);
        }
    }
    static uint8_t blank_tile[0x10000];
    const uint8_t *lists = p;
    const size_t list_size = 8 + 0x20000;
    if ((size_t)(p - cap) + (size_t)nframes * list_size != csz) { MessageBoxA(NULL, "capture size mismatch", "cabviz", MB_OK); return 1; }
    int hs = (int16_t)hdr[5], vs = (int16_t)hdr[6];
    /* measured cabinet tilt per frame and whether the physics may show it (rider on, steady camera) */
    float *tilt = calloc(nframes, sizeof(float)); int *use = calloc(nframes, sizeof(int));
    { FILE *f = fopen(argv[2], "r"); if (!f) { MessageBoxA(NULL, argv[2], "cabviz: can't open", MB_OK); return 1; }
      for (int i = 0; i < nframes; i++) if (fscanf(f, "%f %d", &tilt[i], &use[i]) != 2) break; fclose(f); }
    float (*bases)[12] = NULL;
    {   /* <capture without .cab>_xform.txt: Motor Raid's measured body turn/slide, carried objects, frame bases */
        char xp[1024]; snprintf(xp, sizeof xp, "%s", argv[1]); char *dot = strstr(xp, ".cab"); if (dot) strcpy(dot, "_xform.txt");
        FILE *f = fopen(xp, "r");
        if (f) {
            if (fscanf(f, "%f %f %f %d", &mr_axis[0], &mr_axis[1], &mr_axis[2], &mr_nslide) == 4) {
                int xyz = mr_nslide < 0; if (xyz) mr_nslide = -mr_nslide;   /* negative count: x y z shifts (Manx TT); else x only */
                mr_slide = calloc(mr_nslide, sizeof *mr_slide);
                for (int i = 0; i < mr_nslide; i++)
                    if (xyz) fscanf(f, "%f %f %f %f", &mr_slide[i][0], &mr_slide[i][1], &mr_slide[i][2], &mr_slide[i][3]);
                    else fscanf(f, "%f %f", &mr_slide[i][0], &mr_slide[i][1]);
                fscanf(f, "%d", &m2geo_viz_n);
                if (m2geo_viz_n > 512) m2geo_viz_n = 512;
                for (int i = 0; i < m2geo_viz_n; i++) fscanf(f, "%x", &m2geo_viz_oba[i]);
                bases = malloc(sizeof *bases * nframes);
                for (int i = 0; i < nframes; i++) for (int k = 0; k < 12; k++) fscanf(f, "%f", &bases[i][k]);
            }
            fclose(f);
        }
    }
    const float FULL = 22.9f / 57.29578f;   /* full lean (the end stop): 22.9 degrees both ways (user's choice) */
    float tmin = 0, tmax = 0;
    /* the frames the lean picks from, by tilt (one per tilt) */
    int *ord = malloc(sizeof(int) * (nframes + 1)), n_ord = 0;
    for (int i = 0; i < nframes; i++) if (use[i]) ord[n_ord++] = i;
    for (int i = 1; i < n_ord; i++) for (int j = i; j > 0 && tilt[ord[j]] < tilt[ord[j - 1]]; j--) { int t = ord[j]; ord[j] = ord[j - 1]; ord[j - 1] = t; }
    { int m = 0; for (int i = 0; i < n_ord; i++) if (!m || tilt[ord[i]] != tilt[ord[m - 1]]) ord[m++] = ord[i]; n_ord = m; }
    for (int i = 0; i < nframes; i++) if (use[i]) { if (tilt[i] < tmin) tmin = tilt[i]; if (tilt[i] > tmax) tmax = tilt[i]; }

    WNDCLASSA wc = { CS_OWNDC, wndproc, 0, 0, GetModuleHandleA(NULL), NULL, LoadCursor(NULL, IDC_ARROW), NULL, NULL, "cabviz" };
    RegisterClassA(&wc);
    RECT r = { 0, 0, 496 * 2, 384 * 2 };
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    HWND hwnd = CreateWindowA("cabviz", GAME " cabinet", WS_OVERLAPPEDWINDOW | WS_VISIBLE, CW_USEDEFAULT, CW_USEDEFAULT,
                              r.right - r.left, r.bottom - r.top, NULL, NULL, wc.hInstance, NULL);
    HDC dc; HGLRC rc;
    if (!gl_create_context(hwnd, &dc, &rc)) return 1;
    gl_swap_interval(1);
    m2video_config(496, 0, 0);
    if (!m2video_init(1)) return 1;
    m2video_options(0, 0);   /* no dither, nearest texels (texture filtering off) */

    {   /* the rest of the cabinet, and its screen */
        int n = cab_load(argv[1], tex, pal, xlat);
        printf("cabinet parts: %d quads\n", n);
        screen_open();
    }
    M2Frame geo = { 0 };
    /* framing, measured once from the upright frame: the cabinet + rider's centre (bounding box, camera space) goes to
     * the middle of the screen (248, 192), at the distance where the whole model just fits with a 6% margin all round
     * (the renderer's projection: screen x = crtc_x + window centre x + focal * x / z, y = 384 - centre y + crtc_y - ...) */
    float centre[3] = { 0, 0, 0 }, aim_x = 0, aim_y = 0, dist = 0;
    if (bases) {
        int z0 = 0; float bt = 1e9f;
        for (int i = 0; i < nframes; i++) if (use[i] && fabsf(tilt[i]) < bt) { bt = fabsf(tilt[i]); z0 = i; }
        const uint8_t *L0 = lists + (size_t)z0 * list_size; uint32_t h0[2]; memcpy(h0, L0, 8);
        M2GeoSources s0 = { (const uint32_t *)(L0 + 8), h0[0], poly, 0x2000000 / 4 - 1, tex, 0x1000000 / 2 - 1, h0[1] };
        float maxz = bases[z0][11] + 20.0f;
        extern uint32_t m2geo_viz_skip, m2geo_viz_skip2;
#ifndef CAB_MANX   /* Motor Raid: framed on the bike body, steps and rider -- not the 20 x 20 squares (model 0x823: floor
                    * shadow, backdrop) nor the big base (model 0x120E, ~22 units across, mostly off-screen in the game) */
        if (!getenv("CABVIZ_NOSKIP")) { m2geo_viz_skip = 0x8e2bc3; m2geo_viz_skip2 = 0xb626ff; }
#endif
        extern int m2geo_viz_measure, m2geo_viz_npts, m2geo_viz_cap; extern float (*m2geo_viz_pts)[3];
        m2geo_viz_cap = 1 << 20; m2geo_viz_pts = malloc(sizeof *m2geo_viz_pts * m2geo_viz_cap); m2geo_viz_npts = 0; m2geo_viz_measure = 1;
        m2geo_viz_view_on = 0; m2geo_viz_view_maxz = maxz; m2geo_parse(&s0, &geo);
        m2geo_viz_measure = 0; m2geo_viz_skip = m2geo_viz_skip2 = 0;
        float fx, fy, lo[3] = { 1e30f, 1e30f, 1e30f }, hi[3] = { -1e30f, -1e30f, -1e30f };
        m2geo_viz_focus(&fx, &fy);
        int nv = m2geo_viz_npts, pc0 = 248, pc1 = 192; float (*vt)[3] = m2geo_viz_pts;   /* the model's points, camera space */
        for (int k = 0; k < geo.count; k++) if (geo.polys[k].z[0] > 1e-3f) { pc0 = geo.polys[k].center[0]; pc1 = geo.polys[k].center[1]; break; }
        for (int k = 0; k < nv; k++) for (int a = 0; a < 3; a++) { if (vt[k][a] < lo[a]) lo[a] = vt[k][a]; if (vt[k][a] > hi[a]) hi[a] = vt[k][a]; }
        if (getenv("CABVIZ_DEBUG")) printf("framing pass: %d points, lo %.2f %.2f %.2f hi %.2f %.2f %.2f, window centre %d %d, focal %.0f\n", nv, lo[0], lo[1], lo[2], hi[0], hi[1], hi[2], pc0, pc1, fx);
        for (int a = 0; a < 3; a++) centre[a] = (lo[a] + hi[a]) / 2;
        float pcx = (float)(84 + hs + pc0), pcy = (float)(384 - pc1 + 130 + vs);   /* projection centre on screen */
        aim_x = (248.0f - pcx) / fx; aim_y = (pcy - 192.0f) / fy;   /* x/z, y/z that put a point mid-screen */
        const float MARGIN = 0.06f;
        float dlo = 0.01f, dhi = 1e5f;
        for (int it = 0; it < 80; it++) {   /* the nearest distance where every point stays on screen inside the margin */
            float d = sqrtf(dlo * dhi), worst = 0;
            for (int k = 0; k < nv; k++) {
                float px = d * aim_x + vt[k][0] - centre[0], py = d * aim_y + vt[k][1] - centre[1], pz = d + vt[k][2] - centre[2];
                if (pz < 0.01f) { worst = 9; break; }
                float sx = pcx + fx * px / pz, sy = pcy - fy * py / pz;
                float ex = fabsf(sx - 248.0f) / (248.0f * (1 - MARGIN)), ey = fabsf(sy - 192.0f) / (192.0f * (1 - MARGIN));
                if (ex > worst) worst = ex;
                if (ey > worst) worst = ey;
            }
            if (worst > 1) dlo = d; else dhi = d;
        }
        dist = dhi;
        free(vt); m2geo_viz_pts = NULL; m2geo_viz_cap = 0;
        printf("framing: centre %.2f %.2f %.2f, distance %.2f (was %.2f), frame %d\n", centre[0], centre[1], centre[2], dist, centre[2], (int)hdr[1] + z0);
    }
    LARGE_INTEGER qpf, t0, now; QueryPerformanceFrequency(&qpf); QueryPerformanceCounter(&t0);
    const double frame_s = 656.0 * 424.0 / 16000000.0;   /* one Model 2 frame, 57.52 Hz */
    double acc = 0;
    float stick = 0, lean = 0;
    int level = 14, locked = 0, play = 0, show2d = 0, shown = 0, play_i = 0;   /* 2D text off at start (T) */
    int screen_on = 1;                                     /* the cabinet screen shows the game (S) */
    DWORD started = GetTickCount(); int launched = 0;
    float shown_want = 0;
    int motor_nm = 8, rider_lb = 145, gyro = 0;   /* as the game's menu starts (src/ui/menu.c) */
#ifdef CAB_MANX
    cabinet_set_motor_nm((float)motor_nm); cabinet_set_rider_kg(rider_lb * 0.45359237f); cabinet_set_gyro(gyro);
    cabinet_command(0x3e);                                  /* game start: bike free */
    cabinet_command((uint8_t)(0xff - (0x11 + level)));      /* motor level */
#endif
    /* test: CABVIZ_TEST="<stick> <frames> <out.bmp>" holds the stick for that many game frames, saves the window, exits */
    float test_stick = 0; int test_frames = -1; char test_out[512] = "";
    { const char *e = getenv("CABVIZ_TEST"); if (e) sscanf(e, "%f %d %511s", &test_stick, &test_frames, test_out); }
    { const char *e = getenv("CABVIZ_VIEW"); if (e) { sscanf(e, "%f %f", &view_yaw, &view_pitch); view_yaw /= 57.29578f; view_pitch /= 57.29578f; } }
    int game_frames = 0;
    { extern uint32_t m2geo_viz_head_oba; m2geo_viz_head_oba = HEAD_OBA; }
    { const char *e = getenv("CABVIZ_ONBIKE"); if (e) cam_onbike = atoi(e); }   /* test shots */
    { const char *e = getenv("CABVIZ_MENU"); if (e) menu_open = atoi(e); }
    int bg_i = 0; static const char *bg_name[6] = { "game", "black", "grey", "magenta", "green", "blue" };
    while (running) {
        MSG msg;
        while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageA(&msg); }
        QueryPerformanceCounter(&now);
        double dt = (double)(now.QuadPart - t0.QuadPart) / qpf.QuadPart; t0 = now;
        acc += dt;
        int bg_next = bg_i;
        if (pressed('L')) locked = !locked;
        if (pressed('P')) { play = !play; play_i = 0; }
        if (pressed('T')) show2d = !show2d;
        if (pressed('V')) screen_on = !screen_on;   /* not S: the game's brake (the game takes this window's keys) */
        if (pressed('C')) cam_onbike = !cam_onbike;
        if (pressed('B')) bg_next = (bg_i + 1) % 6;
        if (pressed(VK_F6)) menu_open = !menu_open;
        if (keys[VK_OEM_PLUS] || keys[VK_ADD]) zoom_by(powf(0.5f, (float)dt));       /* held: half the distance a second */
        if (keys[VK_OEM_MINUS] || keys[VK_SUBTRACT]) zoom_by(powf(2.0f, (float)dt));
        {   /* pad shoulder buttons: right nearer, left farther */
            XINPUT_STATE ps;
            for (DWORD i = 0; i < 4; i++)
                if (XInputGetState(i, &ps) == 0) {
                    if (ps.Gamepad.wButtons & XINPUT_GAMEPAD_RIGHT_SHOULDER) zoom_by(powf(0.5f, (float)dt));
                    if (ps.Gamepad.wButtons & XINPUT_GAMEPAD_LEFT_SHOULDER) zoom_by(powf(2.0f, (float)dt));
                }
        }
        /* the F6 menu: up/down pick a row, left/right (or enter) change it */
#ifdef CAB_MANX
        enum { M_CAM, M_ZOOM, M_SCREEN, M_2D, M_BG, M_LOCK, M_PLAY, M_MOTOR, M_WEIGHT, M_GYRO, M_LEVEL, M_RESET, M_CLOSE, M_N };
#else
        enum { M_CAM, M_ZOOM, M_SCREEN, M_2D, M_BG, M_LOCK, M_PLAY, M_RESET, M_CLOSE, M_N, M_MOTOR = 100, M_LEVEL = 101, M_WEIGHT = 102, M_GYRO = 103 };
#endif
        static int menu_sel;
        if (menu_open) {
            int up = pressed(VK_UP), dn = pressed(VK_DOWN), lf = pressed(VK_LEFT), rt = pressed(VK_RIGHT), ok = pressed(VK_RETURN);
            if (up) menu_sel = (menu_sel + M_N - 1) % M_N;
            if (dn) menu_sel = (menu_sel + 1) % M_N;
            int d = rt || ok ? 1 : lf ? -1 : 0;
            if (d) switch (menu_sel) {
            case M_CAM: cam_onbike = !cam_onbike; break;
            case M_ZOOM: zoom_by(d > 0 ? 0.8f : 1.25f); break;
            case M_SCREEN: screen_on = !screen_on; break;
            case M_2D: show2d = !show2d; break;
            case M_BG: bg_next = (bg_i + d + 6) % 6; break;
            case M_LOCK: locked = !locked; break;
            case M_PLAY: play = !play; play_i = 0; break;
#ifdef CAB_MANX
            case M_MOTOR: motor_nm += d; if (motor_nm < 8) motor_nm = 8; if (motor_nm > 25) motor_nm = 25; break;
            case M_WEIGHT: rider_lb += 5 * d; if (rider_lb < 90) rider_lb = 90; if (rider_lb > 265) rider_lb = 265; break;
            case M_GYRO: gyro = !gyro; break;
            case M_LEVEL: level += d; if (level < 0) level = 0; if (level > 14) level = 14; break;
#endif
            case M_RESET: if (ok) { zoom = 1.0f; view_yaw = view_pitch = 0; } break;
            case M_CLOSE: if (ok) menu_open = 0; break;
            }
        }
        if (bg_next != bg_i) {   /* background: the game's, black, grey, magenta, green, blue (for keying a recording) */
            extern float m2video_viz_bg[3];
            static const float bgc[5][3] = { { 0, 0, 0 }, { 0.5f, 0.5f, 0.5f }, { 1, 0, 1 }, { 0, 1, 0 }, { 0, 0, 1 } };
            extern int m2video_viz_bg_on;
            bg_i = bg_next; m2video_viz_bg_on = bg_i > 0; if (bg_i) memcpy(m2video_viz_bg, bgc[bg_i - 1], sizeof bgc[0]); else memset(m2video_viz_bg, 0, sizeof bgc[0]);
        }
        screen_poll(screen_on);
        game_attached = scr_have;
        if (scr_hd) scr_hd[5] = menu_open ? 0 : (uint32_t)(uintptr_t)hwnd;   /* the game takes this window's keys and pad (not while the menu is open) */
        if (!launched && argc > 4 && !scr_have && GetTickCount() - started > 2000) { launched = 1; game_start(argv[4]); }   /* no game running */
#ifdef CAB_MANX
        if (pressed(VK_PRIOR) && level < 14) level++;   /* not up / down: the game's throttle and brake */
        if (pressed(VK_NEXT) && level > 0) level--;
        if (pressed('7') && motor_nm > 8) motor_nm--;   /* not 1: the game's start */
        if (pressed('8') && motor_nm < 25) motor_nm++;
        cabinet_set_motor_nm((float)motor_nm); cabinet_set_rider_kg(rider_lb * 0.45359237f); cabinet_set_gyro(gyro);
        { float v = 0; if (scr_hd && scr_have) memcpy(&v, (const void *)&scr_hd[6], 4); cabinet_set_speed(v); }   /* the game's speed (src/main_win.c) */
        cabinet_command(locked ? 0x3d : (uint8_t)(0xff - (0x11 + level)));
#endif
        {   /* every drawn frame (smooth, no waiting for a whole game frame): the input ramp as the port (0.07 per game
             * frame, so 0.07 x elapsed / game frame), the right stick, then the physics over the time since the last one */
            float sdt = (float)(dt > 0.1 ? 0.1 : dt), ramp = 0.07f * sdt / (float)frame_s;
            int lf = (!menu_open && keys[VK_LEFT]) || keys['A'], rt = (!menu_open && keys[VK_RIGHT]) || keys['D'];   /* arrows drive the menu while it is open */
            float target = (float)(rt - lf);
            if (stick < target) { stick += ramp; if (stick > target) stick = target; }
            else if (stick > target) { stick -= ramp; if (stick < target) stick = target; }
            if (test_frames >= 0) stick = test_stick;
            {   /* right stick: up to 120 degrees per second, past XInput's standard right-stick dead zone */
                XINPUT_STATE rs;
                for (DWORD i = 0; i < 4; i++)
                    if (XInputGetState(i, &rs) == 0) {
                        float rx = rs.Gamepad.sThumbRX, ry = rs.Gamepad.sThumbRY, dz = XINPUT_GAMEPAD_RIGHT_THUMB_DEADZONE;
                        float mx = fabsf(rx) > dz ? (rx - copysignf(dz, rx)) / (32767.0f - dz) : 0;
                        float my = fabsf(ry) > dz ? (ry - copysignf(dz, ry)) / (32767.0f - dz) : 0;
                        view_yaw += mx * (120.0f / 57.29578f) * sdt; view_pitch += my * (120.0f / 57.29578f) * sdt;   /* stick down = see more of the top */
                    }
            }
            XINPUT_STATE xs;
            for (DWORD i = 0; test_frames < 0 && i < 4; i++)
                if (XInputGetState(i, &xs) == 0) {
                    float lx = xs.Gamepad.sThumbLX / 32767.0f;
                    if (lx < -0.001f || lx > 0.001f) stick = lx < -1 ? -1 : lx;
                }
            if (sdt > 0) {
#ifdef CAB_MANX
                lean = cabinet_step(stick, sdt);
#else
                lean = mr_step(stick, locked, sdt);
#endif
            }
        }
        while (acc >= frame_s) {   /* game frames: test-shot count, the recorded sequence's playback rate */
            acc -= frame_s;
            game_frames++;
            if (play) play_i = (play_i + 1) % nframes;
        }
        if (play) shown = play_i;
        int other = -1; float itp = 0;
        if (!play) {   /* the two recorded frames either side of the lean (lean 1 = full lean), and how far between them:
                        * the frame drawn is blended that far towards the other (past the last recorded tilt, the last pair
                        * carries on at the same rate) */
            float want = lean * RIGHT_TILT * FULL;   /* lean > 0 = right */
            int k = 0;
            while (k < n_ord - 2 && tilt[ord[k + 1]] < want) k++;
            int a = ord[k], b = ord[k + 1];
            float ta = tilt[a], tb = tilt[b];
            itp = tb != ta ? (want - ta) / (tb - ta) : 0;
            if (itp > 0.5f) { int sw = a; a = b; b = sw; itp = 1 - itp; }   /* draw the nearer one (past b: from b, away from a) */
            shown = a; other = b;
            shown_want = want;
        }
        { static const float I[12] = { 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0 }; memcpy(m2geo_viz_x, I, sizeof I); }   /* no carry: interpolation */
        if (bases) {   /* the view: the model's centre in the middle of the screen, turned about the cabinet's up axis and the screen's x axis */
            const float *bm = bases[shown];
            if (view_pitch > 1.396f) view_pitch = 1.396f;   /* +-80 degrees */
            if (view_pitch < -1.396f) view_pitch = -1.396f;
            float up[3] = { bm[3], bm[4], bm[5] }, n = sqrtf(up[0] * up[0] + up[1] * up[1] + up[2] * up[2]), sx[3] = { 1, 0, 0 };
            up[0] /= n; up[1] /= n; up[2] /= n;
            float zd = dist * zoom;
            float Ry[12] = { 0 }, Rp[12] = { 0 }, V[12], Tc[12] = { 1, 0, 0, 0, 1, 0, 0, 0, 1, zd * aim_x, zd * aim_y, zd },   /* the centre to mid-screen */
                  Tm[12] = { 1, 0, 0, 0, 1, 0, 0, 0, 1, -centre[0], -centre[1], -centre[2] };   /* turning about the model's centre */
            rot_axis(Ry, up, view_yaw); rot_axis(Rp, sx, view_pitch);
            m_mul(V, Ry, Tm); m_mul(V, Rp, V); m_mul(V, Tc, V);
            extern float m2geo_viz_head_m[12]; extern int m2geo_viz_head_have, m2geo_viz_head_hide;
            m2geo_viz_head_hide = cam_onbike && m2geo_viz_head_have;
            { extern float m2geo_viz_focal; m2geo_viz_focal = cam_onbike && m2geo_viz_head_have ? 1.0f / zoom : 1.0f; }   /* on bike, zoom is the field of view */
            if (cam_onbike && m2geo_viz_head_have) {
                /* on-bike camera: the eye at the centre of the rider's head (HEAD_C, in the head part's own space, from its
                 * matrix as last drawn), looking along the cabinet's forward axis (model +z), rolled with the bike's lean;
                 * mouse / right stick turn the look */
                const float *hm = m2geo_viz_head_m;
                float E[3];
                for (int i = 0; i < 3; i++) E[i] = hm[i] * HEAD_C[0] + hm[3 + i] * HEAD_C[1] + hm[6 + i] * HEAD_C[2] + hm[9 + i];
                float r[3] = { bm[0], bm[1], bm[2] }, u[3] = { bm[3], bm[4], bm[5] }, f[3] = { bm[6], bm[7], bm[8] };
                if (getenv("CABVIZ_DEBUG")) {   /* the eye in the cabinet model's space */
                    float ib[12], e2[3]; m_inv(ib, bm);
                    for (int i = 0; i < 3; i++) e2[i] = ib[i] * E[0] + ib[3 + i] * E[1] + ib[6 + i] * E[2] + ib[9 + i];
                    printf("eye (cabinet) %.3f %.3f %.3f  camera %.2f %.2f %.2f\n", e2[0], e2[1], e2[2], E[0], E[1], E[2]);
                }
                float nr = sqrtf(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]), nf = sqrtf(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
                for (int i = 0; i < 3; i++) { r[i] /= nr; u[i] /= n; f[i] /= nf; }
                float a = (bases && mr_nslide && !play ? shown_want : tilt[shown]) * RIGHT_TILT;   /* lean to the rider's right, radians */
                float R1[12] = { 0 }, Y1[12] = { 0 }, P1[12] = { 0 };
                rot_axis(R1, f, a);              /* roll: the bike's top goes the way it leans */
                rot_axis(Y1, u, view_yaw);
                rot_axis(P1, r, -view_pitch);
                float axes[3][3] = { { r[0], r[1], r[2] }, { u[0], u[1], u[2] }, { f[0], f[1], f[2] } };
                for (int k = 0; k < 3; k++) {   /* each axis: pitch, then yaw, then the lean roll (all about the cabinet's own axes) */
                    float t1[3], t2[3];
                    for (int i = 0; i < 3; i++) t1[i] = P1[i] * axes[k][0] + P1[3 + i] * axes[k][1] + P1[6 + i] * axes[k][2];
                    for (int i = 0; i < 3; i++) t2[i] = Y1[i] * t1[0] + Y1[3 + i] * t1[1] + Y1[6 + i] * t1[2];
                    for (int i = 0; i < 3; i++) axes[k][i] = R1[i] * t2[0] + R1[3 + i] * t2[1] + R1[6 + i] * t2[2];
                }
                /* the view: game camera space -> the eye's space (x right, y up, z forward), rows = the eye's axes */
                for (int k = 0; k < 3; k++) for (int i = 0; i < 3; i++) V[k * 3 + i] = axes[i][k];
                for (int i = 0; i < 3; i++) V[9 + i] = -(V[i] * E[0] + V[3 + i] * E[1] + V[6 + i] * E[2]);
            }
            memcpy(m2geo_viz_view, V, sizeof V);
            m2geo_viz_view_on = 1; m2geo_viz_view_maxz = bm[11] + 20.0f;   /* not the far backdrop (Motor Raid's, at 70) */
        }
        extern void m2geo_viz_interp_begin(int mode, float t);
        if (other >= 0) {   /* the other frame first: its objects' matrices (and cabinet pose mesh) recorded */
            static M2Frame geo2 = { 0 };
            const uint8_t *L2 = lists + (size_t)other * list_size;
            uint32_t fh2[2]; memcpy(fh2, L2, 8);
            M2GeoSources src2 = { (const uint32_t *)(L2 + 8), fh2[0], poly, 0x2000000 / 4 - 1, tex, 0x1000000 / 2 - 1, fh2[1] };
            m2geo_viz_interp_begin(1, 0); m2geo_parse(&src2, &geo2);
            m2geo_viz_interp_begin(2, itp);
        }
        const uint8_t *L = lists + (size_t)shown * list_size;
        uint32_t fh[2]; memcpy(fh, L, 8);
        M2GeoSources src = { (const uint32_t *)(L + 8), fh[0], poly, 0x2000000 / 4 - 1, tex, 0x1000000 / 2 - 1, fh[1] };
        m2geo_parse(&src, &geo);
        m2geo_viz_interp_begin(0, 0);
        if (getenv("CABVIZ_DEBUG")) { static int once; if (once++ == 2) for (int i = 0; i < geo.count; i++) { const M2Poly *pp = &geo.polys[i]; if ((pp->th[0] & 0x4000) && (pp->bank == 0 || pp->bank == 4)) printf("poly th %04x %04x %04x %04x texlod %d z %.1f luma %d lum %.1f %.1f\n", pp->th[0], pp->th[1], pp->th[2], pp->th[3], pp->texlod, pp->z[0], pp->luma, pp->lum[0], pp->lum[1]); } }
        RECT cr; GetClientRect(hwnd, &cr);
        M2Video in = { show2d ? tile : blank_tile, chr, pal, xlat, &geo, texram0, texram1, luma, 84 + hs, 130 + vs, writer,
                       NULL, NULL, NULL, NULL, NULL };
        m2video_frame(&in, cr.right - cr.left, cr.bottom - cr.top);
        if (menu_open) {
            static const char *bgn[6] = { "GAME'S", "BLACK", "GREY", "MAGENTA", "GREEN", "BLUE" };
            char zt[32]; snprintf(zt, sizeof zt, "%d%%", (int)(100.0f / zoom + 0.5f));
            const char *lab[M_N], *val[M_N]; const char *help = "";
            for (int i = 0; i < M_N; i++) val[i] = NULL;
            lab[M_CAM] = "CAMERA"; val[M_CAM] = cam_onbike ? "ON BIKE" : "LOOK ROUND";
            lab[M_ZOOM] = "ZOOM"; val[M_ZOOM] = zt;
            lab[M_SCREEN] = "CABINET SCREEN"; val[M_SCREEN] = screen_on ? "GAME" : "OFF";
            lab[M_2D] = "2D LAYER"; val[M_2D] = show2d ? "ON" : "OFF";
            lab[M_BG] = "BACKGROUND"; val[M_BG] = bgn[bg_i];
            lab[M_LOCK] = "BIKE LOCK"; val[M_LOCK] = locked ? "ON" : "OFF";
            lab[M_PLAY] = "RECORDED SEQUENCE"; val[M_PLAY] = play ? "PLAYING" : "OFF";
#ifdef CAB_MANX
            char lt[8]; snprintf(lt, sizeof lt, "%d", level);
            char mtx[16], wtx[16]; snprintf(mtx, sizeof mtx, "%d NM", motor_nm); snprintf(wtx, sizeof wtx, "%d LB", rider_lb);
            lab[M_MOTOR] = "MOTOR TORQUE"; val[M_MOTOR] = mtx;
            lab[M_WEIGHT] = "RIDER WEIGHT"; val[M_WEIGHT] = wtx;
            lab[M_GYRO] = "GYRO"; val[M_GYRO] = gyro ? "ON" : "OFF";
            lab[M_LEVEL] = "MOTOR LEVEL"; val[M_LEVEL] = lt;
#endif
            lab[M_RESET] = "RESET VIEW"; lab[M_CLOSE] = "CLOSE";
            switch (menu_sel) {
            case M_CAM: help = "Look round the cabinet, or ride it from the rider's head (C)"; break;
            case M_ZOOM: help = "Distance, or on the bike the field of view: wheel, + / -, pad LB / RB"; break;
            case M_SCREEN: help = "The game's own picture on the cabinet screen (V)"; break;
            case M_2D: help = "The game's text layer over the scene (T)"; break;
            case M_BG: help = "A plain colour behind the cabinet, for keying a recording (B)"; break;
            case M_LOCK: help = "The motor holds the bike centred, as in attract and at race end (L)"; break;
            case M_PLAY: help = "The game's recorded start sequence, as it showed it (P)"; break;
#ifdef CAB_MANX
            case M_MOTOR: help = "The most the motor holds against the lean, 8-25 N.m (7 / 8)"; break;
            case M_WEIGHT: help = "The rider's weight: it tips the bike and pushes the motor round"; break;
            case M_GYRO: help = "The wheels' gyroscopic pull at the game's speed (needs the game on the screen)"; break;
            case M_LEVEL: help = "The motor level the game sends in a race (Page Up / Page Down)"; break;
#endif
            case M_RESET: help = "Enter: zoom 100%, the view turned back to the start"; break;
            case M_CLOSE: help = "Enter: close the menu (also F6 or Esc)"; break;
            }
            LARGE_INTEGER mt; QueryPerformanceCounter(&mt);
            cabmenu_draw(cr.right - cr.left, cr.bottom - cr.top, "OPTIONS", GAME, lab, val, M_N, menu_sel, help, (float)((double)mt.QuadPart / (double)qpf.QuadPart));
        }
        if (test_frames >= 0 && game_frames >= test_frames) {   /* test shot: the back buffer as a 24-bit BMP */
            int w = cr.right - cr.left, h = cr.bottom - cr.top, rowb = (w * 3 + 3) & ~3;
            uint8_t *px = malloc((size_t)rowb * h);
            glPixelStorei(GL_PACK_ALIGNMENT, 4); glReadBuffer(GL_BACK);
            glReadPixels(0, 0, w, h, GL_BGR_EXT, GL_UNSIGNED_BYTE, px);
            FILE *f = fopen(test_out, "wb");
            uint32_t fsz = 54 + rowb * h; uint8_t bh[54] = { 'B', 'M' };
            memcpy(bh + 2, &fsz, 4); bh[10] = 54; bh[14] = 40; memcpy(bh + 18, &w, 4); memcpy(bh + 22, &h, 4); bh[26] = 1; bh[28] = 24;
            fwrite(bh, 1, 54, f); fwrite(px, 1, (size_t)rowb * h, f); fclose(f);
            printf("shot: stick %.2f lean %.3f frame %d tilt %.2f deg\n", stick, lean, (int)hdr[1] + shown, (bases && mr_nslide && !play ? shown_want : tilt[shown]) * 57.29578f);
            running = 0;
        }
        SwapBuffers(dc);
        char title[256];
#ifdef CAB_MANX
        snprintf(title, sizeof title, GAME "  stick %+.2f  lean %+.2f  tilt %+.1f deg  motor %d N.m level %d  rider %d lb%s%s  frame %d%s  screen %s  background %s",
                 stick, lean, (bases && mr_nslide && !play ? shown_want : tilt[shown]) * 57.29578f, motor_nm, level, rider_lb, gyro ? "  GYRO" : "", locked ? "  LOCKED" : "", (int)hdr[1] + shown, play ? "  (recorded sequence)" : "",
                 !screen_on ? "off" : scr_have ? "game" : launched ? "starting the game" : "waiting for the game", bg_name[bg_i]);
#else
        snprintf(title, sizeof title, GAME "  stick %+.2f  lean %+.2f  tilt %+.1f deg%s  frame %d%s  screen %s  background %s",
                 stick, lean, (bases && mr_nslide && !play ? shown_want : tilt[shown]) * 57.29578f, locked ? "  LOCKED" : "", (int)hdr[1] + shown, play ? "  (recorded sequence)" : "",
                 !screen_on ? "off" : scr_have ? "game" : launched ? "starting the game" : "waiting for the game", bg_name[bg_i]);
#endif
        SetWindowTextA(hwnd, title);
    }
    return 0;
}
