/* DX cabinet physics visualizer: the game's own DX start-sequence display lists (captured, M2_CAPTURE), drawn by
 * the port's renderer (src/video/m2geo.c + m2video.c), with the simulated cabinet bike's lean choosing which
 * recorded frame is shown (the frame whose measured cabinet tilt is nearest the lean).
 *
 * Physics: Manx TT DX -- src/board/cabinet.c (the build's own motorised bike: motor level 0..14 from the game,
 * light / medium / heavy motor); Motor Raid DX -- src/platform/input_win.c's model (constant centring force).
 *
 * usage: cabviz_<game>.exe <capture .cab> <tilt .txt> <rom folder> [game exe]
 *   game exe: motoraid_dx.exe / manx_dx.exe; its picture goes on the cabinet model's screen. With none running, the
 *   visualizer starts this one with its window hidden (and closes it on exit).
 * keys: Left/Right or A/D (or pad stick) lean    Up/Down motor level (Manx)    1/2/3 light/medium/heavy (Manx)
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
void cabinet_set_motor(const char *s);
#define GAME "Manx TT DX"
#define RIGHT_TILT 1.0f    /* measured (side.py): a positive cabinet tilt leans the bike to the rider's right */
#else
#define GAME "Motor Raid DX"
#define RIGHT_TILT -1.0f   /* measured (side.py): a positive cabinet tilt leans the bike to the rider's left */
#endif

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
static float mr_axis[3], (*mr_slide)[2]; static int mr_nslide;
static float slide_x(float a)
{
    int n = mr_nslide, i = 1;
    while (i < n - 1 && mr_slide[i][0] < a) i++;   /* the segment around a (the end segments carry on past the table) */
    float a0 = mr_slide[i - 1][0], a1 = mr_slide[i][0], x0 = mr_slide[i - 1][1], x1 = mr_slide[i][1];
    return a1 == a0 ? x0 : x0 + (x1 - x0) * (a - a0) / (a1 - a0);
}
static void body_pose(float *r, float a)
{
    float x = mr_axis[0], y = mr_axis[1], z = mr_axis[2], c = cosf(a), s = sinf(a), t = 1 - c;
    float R[3][3] = { { t * x * x + c, t * x * y - s * z, t * x * z + s * y }, { t * x * y + s * z, t * y * y + c, t * y * z - s * x },
                      { t * x * z - s * y, t * y * z + s * x, t * z * z + c } };
    for (int col = 0; col < 3; col++) for (int row = 0; row < 3; row++) r[col * 3 + row] = R[row][col];
    r[9] = slide_x(a); r[10] = 0; r[11] = 0;
}
extern int m2geo_viz_n; extern uint32_t m2geo_viz_oba[64]; extern float m2geo_viz_x[12];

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
static LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m) {
    case WM_CLOSE: running = 0; return 0;
    case WM_KEYDOWN: if (w < 256) keys[w] = 1; if (w == VK_ESCAPE) running = 0; return 0;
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
#define CAB_TEX 0x600000u   /* u16 index in the texture ROM buffer: past both games' texture ROMs */
static uint32_t f2w(float f) { uint32_t w; memcpy(&w, &f, 4); return w; }
static void cab_draw(const float *m)
{
    for (int k = 0; k < 3; k++) if (cab_cnt[k]) m2geo_viz_object(cab_obj[k], cab_cnt[k], cab_obj[k] + cab_words[k], cab_tpa[k], cab_tha[k], m, k == 2 ? 2 : 0);
}
static int cab_load(const char *capture, uint16_t *tex, const uint16_t *pal)
{
    char p[1024]; snprintf(p, sizeof p, "%s", capture); char *dot = strstr(p, ".cab"); if (!dot) return 0;
    strcpy(dot, "_anchor.txt");
    FILE *f = fopen(p, "r"); if (!f) return 0;
    while (m2geo_viz_nanchors < 128 && fscanf(f, "%x", &m2geo_viz_anchors[m2geo_viz_nanchors]) == 1) m2geo_viz_nanchors++;
    fclose(f);
    strcpy(dot, "_cabinet.txt");
    f = fopen(p, "r"); if (!f) return 0;
    static float q[3][8192][23]; int nq[3] = { 0, 0, 0 };   /* normal, 4 corners, 4 uv */
    char line[1024];
    while (fgets(line, sizeof line, f)) {
        if (line[0] == '#') continue;
        int mat, n = 0, used; float v[23]; const char *c = line;
        if (sscanf(c, "%d%n", &mat, &used) != 1) continue;
        c += used;
        while (n < 23 && sscanf(c, "%f%n", &v[n], &used) == 1) { c += used; n++; }
        if (n != 23) continue;
        if (mat < 0 || mat > 2 || nq[mat] >= 8192) continue;
        memcpy(q[mat][nq[mat]++], v, sizeof v);
    }
    fclose(f);
#ifdef CAB_MANX
    const uint16_t body[4] = { 0x00c0, 0, 0, 0x2740 };   /* the game's base slab polygons' header (flat, colour 0x9d) */
    const uint32_t tp = 8;                               /* ... and their lighting entry (attr bits 18-22) */
#else
    /* grey like Manx TT's cabinet: the palette colour nearest Manx TT's base slab colour (0x9d, rgb5 8,8,8) */
    int grey = 0, gbest = 1 << 30;
    for (int i = 0; i < 0x400; i++) {
        uint16_t c = pal[0x1000 + i]; int r = (c & 31) - 8, g = ((c >> 5) & 31) - 8, b = ((c >> 10) & 31) - 8, d = r * r + g * g + b * b;
        if (d < gbest) { gbest = d; grey = i; }
    }
    printf("cabinet colour %03x (rgb5 %d %d %d)\n", grey, pal[0x1000 + grey] & 31, (pal[0x1000 + grey] >> 5) & 31, (pal[0x1000 + grey] >> 10) & 31);
    const uint16_t body[4] = { 0x00c0, 0, 0, (uint16_t)(grey << 6) };   /* flat, that colour */
    const uint32_t tp = 10;   /* the game's pedestal polygons' lighting entry */
#endif
    int dark = 0, best = 1 << 30;   /* the screen surround: the darkest polygon colour in the palette */
    for (int i = 0; i < 0x400; i++) { uint16_t c = pal[0x1000 + i]; int s = (c & 31) + ((c >> 5) & 31) + ((c >> 10) & 31); if (s < best) { best = s; dark = i; } }
    const uint16_t hdr[3][4] = { { body[0], body[1], body[2], body[3] }, { 0x00c0, 0, 0, (uint16_t)(dark << 6) }, { 0x00c0, 0, 0, 0 } };
    uint32_t t = CAB_TEX;
    for (int k = 0; k < 3; k++) { cab_tha[k] = t; memcpy(tex + t, hdr[k], 8); t += 4; }
    for (int k = 0; k < 3; k++) {
        if (!nq[k]) continue;
        uint32_t polys = 2 * (uint32_t)nq[k] - 1;           /* a hidden link polygon before each quad but the first */
        cab_words[k] = 6 + 10 * polys + 10;
        uint32_t *o = cab_obj[k] = calloc(cab_words[k], 4), *w = o;
        cab_tpa[k] = t; cab_cnt[k] = polys;
        const uint32_t real = 1u | (2u << 8) | (2u << 10) | (tp << 18), link = 1u | (0u << 8) | (2u << 10) | (tp << 18);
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
            *w++ = real; for (int j = 0; j < 3; j++) *w++ = f2w(v[j]);
            for (int j = 0; j < 3; j++) *w++ = f2w(C[j]); for (int j = 0; j < 3; j++) *w++ = f2w(D[j]);
            for (int c = 0; c < 4; c++) { tex[t + 2 * c] = (uint16_t)(uv[2 * c + 1] * 4096.0f); tex[t + 2 * c + 1] = (uint16_t)(uv[2 * c] * 4096.0f); }   /* v, u */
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
                mr_slide = malloc(sizeof *mr_slide * mr_nslide);
                for (int i = 0; i < mr_nslide; i++) fscanf(f, "%f %f", &mr_slide[i][0], &mr_slide[i][1]);
                fscanf(f, "%d", &m2geo_viz_n);
                for (int i = 0; i < m2geo_viz_n; i++) fscanf(f, "%x", &m2geo_viz_oba[i]);
                bases = malloc(sizeof *bases * nframes);
                for (int i = 0; i < nframes; i++) for (int k = 0; k < 12; k++) fscanf(f, "%f", &bases[i][k]);
            }
            fclose(f);
        }
    }
    const float FULL = 22.9f / 57.29578f;   /* full lean (the end stop): 22.9 degrees both ways (user's choice) */
    float tmin = 0, tmax = 0;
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
        int n = cab_load(argv[1], tex, pal);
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
    const char *motor = "medium";
#ifdef CAB_MANX
    cabinet_set_motor(motor);
    cabinet_command(0x3e);                                  /* game start: bike free */
    cabinet_command((uint8_t)(0xff - (0x11 + level)));      /* motor level */
#endif
    /* test: CABVIZ_TEST="<stick> <frames> <out.bmp>" holds the stick for that many game frames, saves the window, exits */
    float test_stick = 0; int test_frames = -1; char test_out[512] = "";
    { const char *e = getenv("CABVIZ_TEST"); if (e) sscanf(e, "%f %d %511s", &test_stick, &test_frames, test_out); }
    { const char *e = getenv("CABVIZ_VIEW"); if (e) { sscanf(e, "%f %f", &view_yaw, &view_pitch); view_yaw /= 57.29578f; view_pitch /= 57.29578f; } }
    int game_frames = 0;
    int bg_i = 0; static const char *bg_name[5] = { "game", "black", "magenta", "green", "blue" };
    while (running) {
        MSG msg;
        while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageA(&msg); }
        QueryPerformanceCounter(&now);
        double dt = (double)(now.QuadPart - t0.QuadPart) / qpf.QuadPart; t0 = now;
        acc += dt;
        if (pressed('L')) locked = !locked;
        if (pressed('P')) { play = !play; play_i = 0; }
        if (pressed('T')) show2d = !show2d;
        if (pressed('S')) screen_on = !screen_on;
        if (pressed('B')) {   /* background: the game's, black, magenta, green, blue (for keying a recording) */
            extern float m2video_viz_bg[3];
            static const float bgc[4][3] = { { 0, 0, 0 }, { 1, 0, 1 }, { 0, 1, 0 }, { 0, 0, 1 } };
            extern int m2video_viz_bg_on;
            bg_i = (bg_i + 1) % 5; m2video_viz_bg_on = bg_i > 0; if (bg_i) memcpy(m2video_viz_bg, bgc[bg_i - 1], sizeof bgc[0]); else memset(m2video_viz_bg, 0, sizeof bgc[0]);
        }
        screen_poll(screen_on);
        if (!launched && argc > 4 && !scr_have && GetTickCount() - started > 2000) { launched = 1; game_start(argv[4]); }   /* no game running */
#ifdef CAB_MANX
        if (pressed(VK_UP) && level < 14) level++;
        if (pressed(VK_DOWN) && level > 0) level--;
        if (pressed('1')) motor = "light";
        if (pressed('2')) motor = "medium";
        if (pressed('3')) motor = "heavy";
        cabinet_set_motor(motor);
        cabinet_command(locked ? 0x3d : (uint8_t)(0xff - (0x11 + level)));
#endif
        while (acc >= frame_s) {   /* one game frame: input ramp as the port (0.07 per frame), then the physics */
            acc -= frame_s;
            int lf = keys[VK_LEFT] || keys['A'], rt = keys[VK_RIGHT] || keys['D'];
            float target = (float)(rt - lf);
            if (stick < target) { stick += 0.07f; if (stick > target) stick = target; }
            else if (stick > target) { stick -= 0.07f; if (stick < target) stick = target; }
            if (test_frames >= 0) stick = test_stick;
            game_frames++;
            {   /* right stick: up to 120 degrees per second, past XInput's standard right-stick dead zone */
                XINPUT_STATE rs;
                for (DWORD i = 0; i < 4; i++)
                    if (XInputGetState(i, &rs) == 0) {
                        float rx = rs.Gamepad.sThumbRX, ry = rs.Gamepad.sThumbRY, dz = XINPUT_GAMEPAD_RIGHT_THUMB_DEADZONE;
                        float mx = fabsf(rx) > dz ? (rx - copysignf(dz, rx)) / (32767.0f - dz) : 0;
                        float my = fabsf(ry) > dz ? (ry - copysignf(dz, ry)) / (32767.0f - dz) : 0;
                        view_yaw += mx * (120.0f / 57.29578f) * (float)frame_s; view_pitch += my * (120.0f / 57.29578f) * (float)frame_s;   /* stick down = see more of the top */
                    }
            }
            XINPUT_STATE xs;
            for (DWORD i = 0; test_frames < 0 && i < 4; i++)
                if (XInputGetState(i, &xs) == 0) {
                    float lx = xs.Gamepad.sThumbLX / 32767.0f;
                    if (lx < -0.001f || lx > 0.001f) stick = lx < -1 ? -1 : lx;
                }
#ifdef CAB_MANX
            lean = cabinet_step(stick, (float)frame_s);
#else
            lean = mr_step(stick, locked, (float)frame_s);
#endif
            if (play) { shown = play_i; play_i = (play_i + 1) % nframes; }
            else {   /* the recorded frame whose cabinet tilt is nearest the lean (lean 1 = the most-tilted frame) */
                float l = lean * RIGHT_TILT, want = l * FULL, best = 1e9f;   /* lean > 0 = right */
                float pick = want < tmin ? tmin : want > tmax ? tmax : want;
                for (int i = 0; i < nframes; i++)
                    if (use[i] && fabsf(tilt[i] - pick) < best) { best = fabsf(tilt[i] - pick); shown = i; }
                shown_want = want;
            }
        }
        if (bases && mr_nslide && !play) {   /* Motor Raid: the body, steps and rider carried from the frame's tilt to the wanted one */
            float Pw[12], Pf[12], iPf[12], ib[12], X[12];
            body_pose(Pw, shown_want); body_pose(Pf, tilt[shown]); m_inv_rigid(iPf, Pf); m_inv(ib, bases[shown]);
            m_mul(X, Pw, iPf); m_mul(X, X, ib); m_mul(X, bases[shown], X);
            memcpy(m2geo_viz_x, X, sizeof X);
        } else { static const float I[12] = { 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0 }; memcpy(m2geo_viz_x, I, sizeof I); }
        if (bases) {   /* the view: the model's centre in the middle of the screen, turned about the cabinet's up axis and the screen's x axis */
            const float *bm = bases[shown];
            if (view_pitch > 1.396f) view_pitch = 1.396f;   /* +-80 degrees */
            if (view_pitch < -1.396f) view_pitch = -1.396f;
            float up[3] = { bm[3], bm[4], bm[5] }, n = sqrtf(up[0] * up[0] + up[1] * up[1] + up[2] * up[2]), sx[3] = { 1, 0, 0 };
            up[0] /= n; up[1] /= n; up[2] /= n;
            float Ry[12] = { 0 }, Rp[12] = { 0 }, V[12], Tc[12] = { 1, 0, 0, 0, 1, 0, 0, 0, 1, dist * aim_x, dist * aim_y, dist },   /* the centre to mid-screen */
                  Tm[12] = { 1, 0, 0, 0, 1, 0, 0, 0, 1, -centre[0], -centre[1], -centre[2] };   /* turning about the model's centre */
            rot_axis(Ry, up, view_yaw); rot_axis(Rp, sx, view_pitch);
            m_mul(V, Ry, Tm); m_mul(V, Rp, V); m_mul(V, Tc, V);
            memcpy(m2geo_viz_view, V, sizeof V);
            m2geo_viz_view_on = 1; m2geo_viz_view_maxz = bm[11] + 20.0f;   /* not the far backdrop (Motor Raid's, at 70) */
        }
        const uint8_t *L = lists + (size_t)shown * list_size;
        uint32_t fh[2]; memcpy(fh, L, 8);
        M2GeoSources src = { (const uint32_t *)(L + 8), fh[0], poly, 0x2000000 / 4 - 1, tex, 0x1000000 / 2 - 1, fh[1] };
        m2geo_parse(&src, &geo);
        RECT cr; GetClientRect(hwnd, &cr);
        M2Video in = { show2d ? tile : blank_tile, chr, pal, xlat, &geo, texram0, texram1, luma, 84 + hs, 130 + vs, writer,
                       NULL, NULL, NULL, NULL, NULL };
        m2video_frame(&in, cr.right - cr.left, cr.bottom - cr.top);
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
        snprintf(title, sizeof title, GAME "  stick %+.2f  lean %+.2f  tilt %+.1f deg  motor %s level %d%s  frame %d%s  screen %s  background %s",
                 stick, lean, (bases && mr_nslide && !play ? shown_want : tilt[shown]) * 57.29578f, motor, level, locked ? "  LOCKED" : "", (int)hdr[1] + shown, play ? "  (recorded sequence)" : "",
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
