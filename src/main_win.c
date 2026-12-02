/* Motor Raid: windowed build. Runs the recompiled game and shows its 2D tilemap layer each frame.
 * usage: motoraid.exe [rom folder] [--no-gamma] [--scale N] [--res N|auto] [--aspect W:H] [--max-detail]
 *   --scale N     window size, N x 384 lines (default 2)
 *   --res N|auto  internal resolution, N x 384 lines, or auto to match the window (default 1)
 *   --aspect W:H  widescreen, e.g. 16:9 or 21:9: the 4:3 picture is widened at the sides and HUD
 *                 elements move out to the screen edges (default: the arcade's 496x384)
 *   --max-detail  for this run, both graphics options (F1 > GRAPHICS): draw the whole course every frame
 *                 (no draw distance) and every other racer at full
 *                 detail with its rider (no levels of detail), with no polygon budgets
 *                 (patches in tools/i960recomp.py; docs/model-format.md section 12)
 *   --hidden      run with no window shown (the DX cabinet visualizer's own copy, for its screen)
 *   Alt+Enter     toggles borderless fullscreen
 *   F1 / pad Back+Start  settings menu (src/ui/menu.c); F3 is the arcade Service button
 *   --record N    write N frames as raw bottom-up BGR (window size) to stdout, as fast as it runs,
 *                 with the sound board in step (M2_WAV=file.wav keeps its audio), then exit
 *   --shot N f.bmp save frame N and exit; prints the course camera (the view matrix the course routine
 *                 sent) and the 3D screen offsets
 * Asset capture (tools/m2export.py, m2sky.py; docs/model-format.md):
 *   M2_SCRIPT="first-last:input,..."  hold inputs over frame ranges (coin, start, throttle, left, ...)
 *   M2_POKE="addr=value@first-last"   hold a main-board word over frame ranges (stage number: 517ae0)
 *   M2_STATEDUMP=1  with --shot: write texram0/1, luma, pal, xlat, tile, char, geotex .bin to the current folder
 *   M2_GEOTRACE=<list>  log that display list's commands with the routines that wrote them (stderr; tools/m2chars.py)
 *   M2_TGPCOS=<frame>  write tgpcos.bin: the TGP's env-map rotation for every 16-bit angle (chrome exports)
 *   M2_SKYLOG=1     log camera angles, tile scroll registers and the course camera each frame (stderr) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <io.h>
#include <fcntl.h>
#include "board/model2.h"
#include "board/m2io.h"
#include "board/manx.h"
#include "video/glload.h"
#include "video/m2video.h"
#include "video/m2geo.h"
#include "platform/input_win.h"
#include "snd/sndboard.h"
#include "snd/music.h"
#include "ui/menu.h"

/* each game and cabinet builds to its own exe, with its own saved settings */
#if defined(M2_MANX) && defined(M2_DX)
#define GAME_NAME "Manx TT Superbike DX"
#define GAME_TAG "manx_dx"
#define GAME_ROMS "roms/manxtt"
#elif defined(M2_MANX)
#define GAME_NAME "Manx TT Superbike Twin"
#define GAME_TAG "manx_twin"
#define GAME_ROMS "roms/manxtt"
#elif defined(M2_DX)
#define GAME_NAME "Motor Raid DX"
#define GAME_TAG "motoraid_dx"
#define GAME_ROMS "roms"
#else
#define GAME_NAME "Motor Raid"
#define GAME_TAG "motoraid"
#define GAME_ROMS "roms"
#endif

static HWND hwnd;
static HDC dc;
static LARGE_INTEGER freq, next_tick;
static double frame_ticks;
static uint64_t shot_frame;
static const char *shot_path;
static int max_detail_arg;     /* --max-detail: both graphics options on for this run */
static uint64_t record_frames;   /* --record N: raw frames to stdout, unpaced, sound in lockstep */

/* --shot: save the back buffer as a 24-bit BMP, then exit */
static void save_shot(int w, int h)
{
    int stride = (w * 3 + 3) & ~3;
    uint8_t *px = malloc((size_t)stride * h);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glReadBuffer(GL_BACK);
    glReadPixels(0, 0, w, h, 0x80E0 /* GL_BGR */, GL_UNSIGNED_BYTE, px);
    FILE *f = fopen(shot_path, "wb");
    if (f) {
        uint32_t size = 54 + (uint32_t)(stride * h);
        uint8_t hd[54] = { 'B', 'M' };
        memcpy(hd + 2, &size, 4); hd[10] = 54; hd[14] = 40;
        memcpy(hd + 18, &w, 4); memcpy(hd + 22, &h, 4); hd[26] = 1; hd[28] = 24;
        fwrite(hd, 1, 54, f); fwrite(px, 1, (size_t)stride * h, f); fclose(f);
        printf("saved %s at frame %llu (%d polygons, %d windows)\n", shot_path, (unsigned long long)m2.frame,
               m2.geo_frame.count, m2.geo_frame.windows);
        for (int i = 0; i < m2.geo_frame.count && i < 3; i++) {
            const M2Poly *p = &m2.geo_frame.polys[i];
            printf("  poly %d: n %d z0 %g x0 %g y0 %g uv %g,%g th %04x %04x %04x %04x vp %d %d %d %d c %d %d win %d\n", i, p->n,
                   p->z[0], p->x[0], p->y[0], p->u[0], p->v[0], p->th[0], p->th[1], p->th[2], p->th[3],
                   p->viewport[0], p->viewport[1], p->viewport[2], p->viewport[3], p->center[0], p->center[1], p->window);
        }
        {   /* capture */
            extern uint32_t m2geo_course_cam[12];
            printf("course camera");
            for (int i = 0; i < 12; i++) printf("%c%08x", i ? ',' : ' ', m2geo_course_cam[i]);
            printf("\ncrtc %d %d\n", 84 + (m2.stub[0x104] ? *(int16_t *)m2.stub[0x104] : 0), 130 + (m2.stub[0x106] ? *(int16_t *)m2.stub[0x106] : 0));
        }
        if (getenv("M2_STATEDUMP")) {   /* capture: video state for the asset decoding */
            static const struct { const char *n; size_t sz; } F[7] = { { "texram0.bin", 0x200000 }, { "texram1.bin", 0x200000 },
                { "luma.bin", 0x8000 }, { "pal.bin", 0x4000 }, { "xlat.bin", 0xc000 }, { "tile.bin", 0x10000 }, { "char.bin", 0x80000 } };
            const void *src[7] = { m2.texram0, m2.texram1, m2.lumaram, m2.pal_page, m2.xlat_page, m2.tile_ram, m2.char_ram };
            for (int i = 0; i < 7; i++) { FILE *o = fopen(F[i].n, "wb"); fwrite(src[i], 1, F[i].sz, o); fclose(o); }
            {   /* the geometrizer's texture RAM: texture points / headers at addresses with bit 23 set */
                extern const uint16_t *m2geo_texture_ram(void);
                FILE *o = fopen("geotex.bin", "wb"); fwrite(m2geo_texture_ram(), 2, 0x10000, o); fclose(o);
            }
            printf("stage %u\n", rd32(&m2.cpu, 0x517ae0));
        }
        fflush(stdout);
    }
    free(px);
    ExitProcess(0);
}

/* Alt+Enter: borderless fullscreen on the window's monitor, and back */
static void toggle_fullscreen(HWND h)
{
    static WINDOWPLACEMENT saved = { sizeof saved };
    LONG style = GetWindowLongA(h, GWL_STYLE);
    if (style & WS_OVERLAPPEDWINDOW) {
        MONITORINFO mi = { sizeof mi };
        if (!GetWindowPlacement(h, &saved) || !GetMonitorInfoA(MonitorFromWindow(h, MONITOR_DEFAULTTOPRIMARY), &mi)) return;
        SetWindowLongA(h, GWL_STYLE, (style & ~WS_OVERLAPPEDWINDOW) | WS_POPUP);
        SetWindowPos(h, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
                     mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    } else {
        SetWindowLongA(h, GWL_STYLE, (style & ~WS_POPUP) | WS_OVERLAPPEDWINDOW);
        SetWindowPlacement(h, &saved);
        SetWindowPos(h, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    }
}

static LRESULT CALLBACK wndproc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_CLOSE || msg == WM_DESTROY) { ExitProcess(0); }
    if (msg == WM_SYSKEYDOWN && wp == VK_RETURN && (lp & (1 << 29))) {
        if (!(lp & (1 << 30))) toggle_fullscreen(h);   /* ignore key repeat */
        return 0;
    }
    if (msg == WM_SYSCHAR && wp == '\r') return 0;   /* no beep */
    return DefWindowProcA(h, msg, wp, lp);
}

/* test runs: M2_SCRIPT="first-last:input,..." holds an input over a frame range
 * (coin, start, punch, kick, throttle, brake, left, right) */
/* test runs: M2_POKE="addr=value@first-last,..." (hex addr/value, decimal frames) holds a 32-bit word in
 * main-board memory over a frame range, e.g. the stage number for asset capture */
static void script_pokes(void)
{
    static const char *s;
    static int checked;
    if (!checked) { checked = 1; s = getenv("M2_POKE"); }
    if (!s) return;
    const char *p = s;
    while (*p) {
        unsigned a = 0, v = 0;
        unsigned long long f0 = 0, f1 = 0;
        int n = 0;
        if (sscanf(p, "%x=%x@%llu-%llu%n", &a, &v, &f0, &f1, &n) < 4) break;
        p += n;
        if (*p == ',') p++;
        if (m2.frame >= f0 && m2.frame <= f1) wr32(&m2.cpu, a, v);
    }
}

static void sky_log(void)   /* capture: camera angles vs tile scroll registers */
{
    static int on = -1;
    if (on < 0) on = getenv("M2_SKYLOG") != NULL;
    if (!on) return;
    const uint16_t *t = (const uint16_t *)m2.tile_ram;
    fprintf(stderr, "sky %llu yaw %08x pitch %08x roll %08x fx %08x fy %08x h %04x %04x %04x %04x v %04x %04x %04x %04x ls0 %04x ls2 %04x\n",
            (unsigned long long)m2.frame, rd32(&m2.cpu, 0x577e2c), rd32(&m2.cpu, 0x577e38), rd32(&m2.cpu, 0x577e34),
            rd32(&m2.cpu, 0x577e3c), rd32(&m2.cpu, 0x577e40), t[0x5000], t[0x5001], t[0x5002], t[0x5003],
            t[0x5004], t[0x5005], t[0x5006], t[0x5007], t[0x4000 + 100], t[0x4400 + 100]);
    extern uint32_t m2geo_course_cam[12];
    fprintf(stderr, "cam %llu", (unsigned long long)m2.frame);
    for (int i = 0; i < 12; i++) fprintf(stderr, " %08x", m2geo_course_cam[i]);
    fprintf(stderr, "\n");
}

static void script_inputs(void)
{
    sky_log();
    script_pokes();
    static const char *s;
    static int checked;
    if (!checked) { checked = 1; s = getenv("M2_SCRIPT"); }
    if (!s) return;
    const char *p = s;
    while (*p) {
        unsigned long long a = 0, b = 0;
        char name[16] = { 0 };
        int n = 0;
        if (sscanf(p, "%llu-%llu:%15[a-z]%n", &a, &b, name, &n) < 3) break;
        p += n;
        if (*p == ',') p++;
        if (m2.frame < a || m2.frame > b) continue;
        if (!strcmp(name, "coin")) m2_inputs.in0 &= (uint8_t)~0x01;
        else if (!strcmp(name, "start")) m2_inputs.in0 &= (uint8_t)~0x40;
        else if (!strcmp(name, "punch")) m2_inputs.in1 &= (uint8_t)~0x10;
        else if (!strcmp(name, "kick")) m2_inputs.in1 &= (uint8_t)~0x20;
        else if (!strcmp(name, "throttle")) m2_inputs.analog[0] = 0xff;
        else if (!strcmp(name, "brake")) m2_inputs.analog[1] = 0xff;
        else if (!strcmp(name, "left")) m2_inputs.analog[2] = 0xff;
        else if (!strcmp(name, "right")) m2_inputs.analog[2] = 0x00;
    }
}

/* DX cabinet visualizer (work/export/dx_cabinet/visualizer): while one is open it holds the shared memory
 * "Local\M2CabScreen_<tag>" and writes its tick count there; each frame then goes there at native size for the
 * cabinet model's screen. Layout: u32 sequence (odd while writing), width, height, process id, visualizer tick, then
 * bottom-up BGRA rows. Word 6: the player's bike speed (float, m/s). Word 5: the visualizer's window, whose focus counts as this game's (src/platform/input_win.c). --hidden starts the game with no window shown (the visualizer's own copy). */
static int hidden;
#define CABSCREEN_BYTES (32 + 2048 * 384 * 4)
static HWND cabscreen_input;   /* the visualizer's window (header word 5): this game takes input while it has focus */
HWND cabscreen_input_window(void) { return cabscreen_input; }
static HANDLE cabscreen_map;
static uint8_t *cabscreen_view;
/* the settings menu (src/ui/menu.c) is drawn over the window, not the game's picture: while it is open the window's
 * back buffer goes to the visualizer instead, scaled to the game's 384 lines */
void cabscreen_publish_window(int w, int h)
{
    if (!cabscreen_view || w <= 0 || h <= 0) return;
    volatile uint32_t *hd = (volatile uint32_t *)cabscreen_view;
    static uint8_t *px; static size_t cap;
    if ((size_t)w * h * 4 > cap) { cap = (size_t)w * h * 4; free(px); px = malloc(cap); }
    glPixelStorei(GL_PACK_ALIGNMENT, 4); glReadBuffer(GL_BACK);
    glReadPixels(0, 0, w, h, 0x80E1 /* GL_BGRA */, GL_UNSIGNED_BYTE, px);
    int ow = (int)((double)w * 384 / h + 0.5), oh = 384;
    if (ow > 2048) ow = 2048;
    uint32_t seq = hd[0] | 1;
    hd[0] = seq;
    MemoryBarrier();
    uint32_t *o = (uint32_t *)(cabscreen_view + 32);
    for (int y = 0; y < oh; y++) for (int x = 0; x < ow; x++) o[y * ow + x] = ((uint32_t *)px)[(y * h / oh) * w + x * w / ow];
    hd[1] = (uint32_t)ow; hd[2] = (uint32_t)oh; hd[3] = GetCurrentProcessId();
    MemoryBarrier();
    hd[0] = seq + 1;
}
static void cabscreen_publish(void)
{
    HANDLE map = cabscreen_map;
    uint8_t *view = cabscreen_view;
    static unsigned probe;
    cabscreen_input = NULL;
    if (!view) {
        if (probe++ % 60) return;   /* look for a visualizer about once a second */
        map = OpenFileMappingA(FILE_MAP_WRITE | FILE_MAP_READ, FALSE, "Local\\M2CabScreen_" GAME_TAG);
        if (!map) return;
        view = MapViewOfFile(map, FILE_MAP_WRITE | FILE_MAP_READ, 0, 0, CABSCREEN_BYTES);
        if (!view) { CloseHandle(map); map = NULL; return; }
        cabscreen_map = map; cabscreen_view = view;
    }
    volatile uint32_t *hd = (volatile uint32_t *)view;
    if (GetTickCount() - hd[4] > 3000) {   /* the visualizer has gone */
        UnmapViewOfFile(view); CloseHandle(map); cabscreen_view = NULL; cabscreen_map = NULL;
        return;
    }
    cabscreen_input = (HWND)(uintptr_t)hd[5];   /* 0 while its options menu is open */
    int w, h;
    uint32_t seq = hd[0] | 1;
    hd[0] = seq;
    MemoryBarrier();
    if (m2video_native_frame(view + 32, CABSCREEN_BYTES - 32, &w, &h)) { hd[1] = (uint32_t)w; hd[2] = (uint32_t)h; hd[3] = GetCurrentProcessId(); }
    memcpy((void *)&hd[6], m2.workram + (0x578a3cu - 0x500000u), 4);   /* word 6: the player's bike speed (float, m/s), for the gyro */
    MemoryBarrier();
    hd[0] = seq + 1;
}

/* the last game frame again, for the settings menu (the game is paused under it) */
static void redraw_game(int w, int h)
{
    int16_t hs = m2.stub[0x104] ? *(int16_t *)m2.stub[0x104] : 0, vs = m2.stub[0x106] ? *(int16_t *)m2.stub[0x106] : 0;
    M2Video in = { m2.tile_ram, m2.char_ram, (const uint16_t *)m2.pal_page, (const uint16_t *)m2.xlat_page,
                   &m2.geo_frame, m2.texram0, m2.texram1, m2.lumaram, 84 + hs, 130 + vs, m2.tile_writer,
                   manx_texram0, manx_texram1, manx_pal, manx_xlat, manx_luma };
    m2video_frame(&in, w, h);
}

static void on_frame(void)
{
    MSG msg;
    while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageA(&msg); }
    if (!record_frames && !shot_path) menu_poll(hwnd, dc, redraw_game);
    if (!record_frames) input_update(hwnd);
    script_inputs();
    RECT r;
    GetClientRect(hwnd, &r);
    /* 3D screen offsets: MAME horizontal_sync_w / vertical_sync_w, from the tile chip's sync registers */
    int16_t hs = m2.stub[0x104] ? *(int16_t *)m2.stub[0x104] : 0, vs = m2.stub[0x106] ? *(int16_t *)m2.stub[0x106] : 0;
    M2Video in = { m2.tile_ram, m2.char_ram, (const uint16_t *)m2.pal_page, (const uint16_t *)m2.xlat_page,
                   &m2.geo_frame, m2.texram0, m2.texram1, m2.lumaram, 84 + hs, 130 + vs, m2.tile_writer,
                   manx_texram0, manx_texram1, manx_pal, manx_xlat, manx_luma };
    m2video_frame(&in, r.right - r.left, r.bottom - r.top);
    cabscreen_publish();
    if (shot_path && m2.frame >= shot_frame) save_shot(r.right - r.left, r.bottom - r.top);
    if (record_frames) {
        /* bottom-up BGR rows, window size */
        static uint8_t *px;
        int w = r.right - r.left, h = r.bottom - r.top;
        if (!px) px = malloc((size_t)w * h * 3);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadBuffer(GL_BACK);
        glReadPixels(0, 0, w, h, 0x80E0 /* GL_BGR */, GL_UNSIGNED_BYTE, px);
        fwrite(px, 1, (size_t)w * h * 3, stdout);
        if (m2.frame >= record_frames) { fflush(stdout); snd_close_wav(); ExitProcess(0); }
        SwapBuffers(dc);
        return;
    }
    SwapBuffers(dc);
    /* pace to the board's 57.5 Hz */
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    next_tick.QuadPart += (LONGLONG)frame_ticks;
    if (now.QuadPart > next_tick.QuadPart + (LONGLONG)(frame_ticks * 4)) next_tick = now;   /* fell behind: resync */
    while (now.QuadPart < next_tick.QuadPart) {
        LONGLONG left = (next_tick.QuadPart - now.QuadPart) * 1000 / freq.QuadPart;
        if (left > 2) Sleep((DWORD)(left - 1));
        QueryPerformanceCounter(&now);
    }
    if ((m2.frame % 300) == 0) {
        extern uint32_t i960_game_frames, uart_busy_reads, uart_bytes_sent;
        static uint32_t gf0, busy0, sent0;
        extern volatile long snd_underruns, scsp_midi_overflows;
        fprintf(stderr, "frame %llu, %d polygons, game frames %u / 300, uart: %u bytes sent, %u busy polls, audio underruns %ld, midi overflows %ld\n",
                (unsigned long long)m2.frame, m2.geo_frame.count, i960_game_frames - gf0, uart_bytes_sent - sent0, uart_busy_reads - busy0,
                snd_underruns, scsp_midi_overflows);
        gf0 = i960_game_frames; busy0 = uart_busy_reads; sent0 = uart_bytes_sent;
    }
}

int main(int argc, char **argv)
{
    const char *roms = GAME_ROMS;
    int gamma = 1, scale = 2, res = 1;
    float aspect = 0;
    int aspect_given = 0, res_given = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--no-gamma")) gamma = 0;
        else if (!strcmp(argv[i], "--scale") && i + 1 < argc) scale = atoi(argv[++i]);
#if defined(M2_MANX) && defined(M2_DX)
        else if (!strcmp(argv[i], "--motor") && i + 1 < argc) { extern void cabinet_set_motor(const char *s); cabinet_set_motor(argv[++i]); }
#endif
#ifdef M2_DX
        else if (!strcmp(argv[i], "--m1vol") && i + 1 < argc) { extern void m1_set_volume(int percent); m1_set_volume(atoi(argv[++i])); }
#endif
        else if (!strcmp(argv[i], "--res") && i + 1 < argc) { i++; res_given = 1; res = !strcmp(argv[i], "auto") ? 0 : atoi(argv[i]); if (res < 0) res = 1; }
        else if (!strcmp(argv[i], "--aspect") && i + 1 < argc) {
            float aw = 0, ah = 0;
            if (sscanf(argv[++i], "%f:%f", &aw, &ah) == 2 && aw > 0 && ah > 0) { aspect = aw / ah; aspect_given = 1; }
        }
        else if (!strcmp(argv[i], "--max-detail")) max_detail_arg = 1;
        else if (!strcmp(argv[i], "--hidden")) hidden = 1;
        else if (!strcmp(argv[i], "--record") && i + 1 < argc) record_frames = strtoull(argv[++i], NULL, 10);
        else if (!strcmp(argv[i], "--shot") && i + 2 < argc) { shot_frame = strtoull(argv[++i], NULL, 10); shot_path = argv[++i]; }
        else roms = argv[i];
    }
    if (scale < 1) scale = 1;
    /* the window has no console: keep messages (including why the game stopped) in a log */
    CreateDirectoryA("work", NULL);
    if (!shot_path) { freopen("work/" GAME_TAG "_log.txt", "w", stderr); setvbuf(stderr, NULL, _IONBF, 0); }
    WNDCLASSA wc = { CS_OWNDC, wndproc, 0, 0, GetModuleHandleA(NULL), NULL, LoadCursor(NULL, IDC_ARROW), NULL, NULL, "motoraid" };
    RegisterClassA(&wc);
    /* port options first: the saved widescreen shape and resolution (--aspect / --res replace them for this run);
     * widescreen: the arcade picture fills 4:3, the frame grows sideways to the asked shape */
    menu_init("nvram/" GAME_TAG "_port.ini");
    menu_video(&aspect, &res, aspect_given, res_given);
    if (aspect > 0 && aspect < 4.0f / 3.0f) aspect = 4.0f / 3.0f;
    int ww = aspect > 0 ? (int)(384 * scale * aspect + 0.5f) : 496 * scale;
    RECT r = { 0, 0, ww, 384 * scale };
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    hwnd = CreateWindowA("motoraid", GAME_NAME, WS_OVERLAPPEDWINDOW | (hidden ? 0 : WS_VISIBLE), CW_USEDEFAULT, CW_USEDEFAULT,
                         r.right - r.left, r.bottom - r.top, NULL, NULL, wc.hInstance, NULL);
    HGLRC rc;
    if (!gl_create_context(hwnd, &dc, &rc)) return 1;
    gl_swap_interval(0);
    if (!m2video_init(gamma)) return 1;
    input_init();
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&next_tick);
    frame_ticks = (double)freq.QuadPart * 656.0 * 424.0 / 16000000.0;
    CreateDirectoryA("nvram", NULL);
    { extern int m2geo_trace_frame; const char *d = getenv("M2_GEOTRACE"); if (d) m2geo_trace_frame = atoi(d); }   /* capture */
#if defined(M2_MANX) && defined(M2_DX)
    {   /* first run: MAME's default EEPROM for this set (manxtt_dx_nvran, in the ROM set) sets the cabinet to DX;
         * without it the game's own defaults are the Twin's */
        FILE *e = fopen("nvram/" GAME_TAG "_eeprom.bin", "rb");
        if (e) fclose(e);
        else {
            char p[512]; snprintf(p, sizeof p, "%s/manxtt_dx_nvran", roms);
            FILE *d = fopen(p, "rb"), *o = d ? fopen("nvram/" GAME_TAG "_eeprom.bin", "wb") : NULL;
            uint8_t b[128]; size_t n = d ? fread(b, 1, sizeof b, d) : 0;
            if (o) { fwrite(b, 1, n, o); fclose(o); }
            if (d) fclose(d);
        }
    }
#endif
    m2_init(roms, "nvram/" GAME_TAG "_eeprom.bin");
    if (max_detail_arg) m2_max_detail = m2_inf_draw = 1;
    if (record_frames) _setmode(_fileno(stdout), _O_BINARY);
    if (!snd_start(roms, !record_frames)) fprintf(stderr, "sound board failed to start; running without sound\n");
#ifndef M2_MANX
    else if (music_start(roms, !record_frames)) {
        /* Junos (stage 0) starts song 00 from the race-start table (one "A0 10 nn" per stage; Twin prog 0x26390, DX
         * 0x28850: the same table, read at DX 0x28CDC / 0xA1FB0), the same song as the title screen; with the Manx TT
         * music on it starts song 12 (unused by Motor Raid) instead, so music_map can give Junos its own song */
        uint32_t junos = 0xa01012;
#ifdef M2_DX
        memcpy(m2.prog + 0x28850, &junos, 4);
#else
        memcpy(m2.prog + 0x26390, &junos, 4);
#endif
    }
#endif
    m2.on_frame = on_frame;
    i960_run(&m2.cpu);
    return 0;
}
