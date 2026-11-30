/* Stage 7: a Manx TT circuit added to Motor Raid.
 *
 * Motor Raid has stages 0-6; nearly 40 tables and several code switches are indexed by the stage number
 * (0x517AE0), with no entries for a stage 7 (forcing 7 ends in the game's "memory allocation error !!"). So the
 * game's code sees stage 7 as a donor stage (m2_stage_rd, used for every read of 0x517AE0), and patches in
 * tools/i960recomp.py change only what makes the stage different: the course section list and the course draw.
 *
 * Manx TT's course models (verified against its ROMs): its model table (prog 0xBB00) uses Motor Raid's 16-byte
 * entry {texture points, texture headers, 0x800000 | polygon word, polygon count}; course records at prog
 * 0x401E0 + course * 20 = {section list, first, last, extra model, sections drawn}. Course 2 (the attract demo
 * course): list 0x3FF10, sections 0-0xB3. Its polygons lie in polygon ROM words 0xA2419-0x13DE8F, so Manx TT's
 * polygon words 0-0x1FFFFF go to MANX_POLY_WORD and its texture ROM to MANX_TEX_U16. The entries are rebased
 * and written to program space 0x100000 (free: the program ROM is 1 MB), model number = MANX_MODEL_BASE + Manx
 * model number; the section list goes to 0x1F0000.
 *
 * Textures, palette, colour tables and luma come from Manx TT itself (captured from its attract demo with the
 * scratch Manx TT build, M2_STATEDUMP), in <statedir>: the renderer draws polygons from Manx TT models with
 * these instead of Motor Raid's (bank 1). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "model2.h"
#include "manx.h"

#define MANX_MODEL_TABLE 0x100000u                            /* entries for Manx TT model numbers 0.. */
#define MANX_MODEL_BASE  ((MANX_MODEL_TABLE - 0x4F500u) / 16u)  /* Motor Raid model number of Manx model 0 */
#define MANX_LIST        0x1F0000u                            /* {count, list address}, then the list */
#define MANX_DONOR       5u   /* the stage the game's code runs for stage 7: How to Play (attract only, no objects) */
#define MANX_SECTIONS    180u  /* course 2's sections (its course record: 0..0xB3) */

int manx_ok;
uint8_t *manx_grid;          /* stage 7's collision grids at MANX_GRID_ADDR (tools/manxcourse.py) */
uint32_t manx_grid_size;
static uint32_t grid_a, grid_b, path;
static struct { float px, pz, inner, outer; } *walls;   /* per collision quad: a Manx wall strip's push, inner and back edges */
static uint32_t nwall;
uint32_t *manx_texram0, *manx_texram1;
uint16_t *manx_pal, *manx_xlat;
uint8_t *manx_luma;

static uint8_t *read_all(const char *dir, const char *name, size_t want)
{
    char p[512];
    snprintf(p, sizeof p, "%s/%s", dir, name);
    FILE *f = fopen(p, "rb");
    if (!f) { fprintf(stderr, "manx: %s not found; no stage 7\n", p); return NULL; }
    uint8_t *b = malloc(want);
    size_t n = fread(b, 1, want, f);
    fclose(f);
    if (n != want) { fprintf(stderr, "manx: %s: %zu bytes, expected %zu; no stage 7\n", p, n, want); free(b); return NULL; }
    return b;
}

/* ROM_LOAD32_WORD pair */
static int pair(uint8_t *dst, const char *dir, const char *even, const char *odd, size_t each)
{
    uint8_t *e = read_all(dir, even, each), *o = read_all(dir, odd, each);
    if (!e || !o) { free(e); free(o); return 0; }
    for (size_t i = 0; i < each; i += 2) { memcpy(dst + i * 2, e + i, 2); memcpy(dst + i * 2 + 2, o + i, 2); }
    free(e); free(o);
    return 1;
}

static uint32_t u32(const uint8_t *b, uint32_t a) { uint32_t v; memcpy(&v, b + a, 4); return v; }
static void put32(uint32_t a, uint32_t v) { memcpy(m2.prog + a, &v, 4); }

int manx_init(const char *romdir, const char *statedir)
{
    char dir[512];
    snprintf(dir, sizeof dir, "%s/manxtt", romdir);
    uint8_t *prog = calloc(1, 0x80000);
    uint8_t *tex = malloc(0x400000);
    int ok = pair(prog, dir, "epr-18822d.12", "epr-18823d.13", 0x20000) &&
             pair(prog + 0x40000, dir, "epr-18824d.14", "epr-18825d.15", 0x20000) &&
             pair((uint8_t *)m2.polygon_rom + MANX_POLY_WORD * 4, dir, "mpr-18753.16", "mpr-18756.20", 0x200000) &&
             pair((uint8_t *)m2.polygon_rom + MANX_POLY_WORD * 4 + 0x400000, dir, "mpr-18754.17", "mpr-18757.21", 0x200000) &&
             pair(tex, dir, "mpr-18760.25", "mpr-18759.24", 0x200000);
    if (ok) memcpy(m2.texture_rom + MANX_TEX_U16, tex, 0x400000);
    free(tex);
    uint8_t *t0 = ok ? read_all(statedir, "c2_b1_texram0.bin", 0x200000) : NULL;
    uint8_t *t1 = t0 ? read_all(statedir, "c2_b1_texram1.bin", 0x200000) : NULL;
    uint8_t *pal = t1 ? read_all(statedir, "pal.bin", 0x4000) : NULL;
    uint8_t *xl = pal ? read_all(statedir, "xlat.bin", 0xc000) : NULL;
    uint8_t *lu = xl ? read_all(statedir, "luma.bin", 0x8000) : NULL;
    if (!lu) { free(prog); free(t0); free(t1); free(pal); free(xl); return 0; }
    manx_texram0 = (uint32_t *)t0; manx_texram1 = (uint32_t *)t1;
    manx_pal = (uint16_t *)pal; manx_xlat = (uint16_t *)xl; manx_luma = lu;

    /* course 2: record 0x401E0 + 2 * 20 */
    uint32_t rec = 0x401e0u + 2 * 20, list = u32(prog, rec), first = u32(prog, rec + 4), last = u32(prog, rec + 8);
    uint32_t n = last - first + 1, bad = 0;
    put32(MANX_LIST, n);
    put32(MANX_LIST + 4, MANX_LIST + 16);
    for (uint32_t i = 0; i < n; i++) {
        uint32_t m = u32(prog, list + 4 * (first + i));
        put32(MANX_LIST + 16 + 4 * i, m ? MANX_MODEL_BASE + m : 0);
        if (!m) continue;
        uint32_t e = 0xbb00u + 16 * m, tp = u32(prog, e), th = u32(prog, e + 4), pa = u32(prog, e + 8), cnt = u32(prog, e + 12);
        if ((tp | th) & 0x800000u || !(pa & 0x800000u) || (pa & 0x7fffffu) >= 0x200000u) bad++;
        uint32_t d = MANX_MODEL_TABLE + 16 * m;
        put32(d, tp + MANX_TEX_U16);
        put32(d + 4, th + MANX_TEX_U16);
        put32(d + 8, 0x800000u | (MANX_POLY_WORD + (pa & 0x7fffffu)));
        put32(d + 12, cnt);
    }
    if (bad) fprintf(stderr, "manx: %u course models use texture RAM or polygons outside the copied range\n", bad);

    /* collision (tools/manxcourse.py): copro tables into the free copro space, stage 7's directory entries
     * (copro word table * 16 + 7), the grids for the i960 */
    char p[512];
    snprintf(p, sizeof p, "%s/c2_collision.bin", statedir);
    FILE *f = fopen(p, "rb");
    if (!f) { fprintf(stderr, "manx: %s not found; no stage 7\n", p); return 0; }
    uint32_t h[18];
    if (fread(h, 4, 18, f) != 18 || memcmp(h, "MXC1", 4) || h[1] + h[2] > 0x200000u || h[3] != MANX_GRID_ADDR || h[13] != MANX_SECTIONS) {
        fprintf(stderr, "manx: %s: bad header; no stage 7\n", p); fclose(f); free(prog); return 0;
    }

    /* the course is scaled to Motor Raid's road width (the factor is the converter's, header word 15): the
     * course models' points (polygon data: p0, p1, then 10-word records {attr, normal, p2, p3 if a quad}) */
    float scale;
    memcpy(&scale, &h[15], 4);
    static uint32_t done[0x1000];   /* polygon addresses already scaled (models may share their polygons) */
    uint32_t ndone = 0;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t m = u32(prog, list + 4 * (first + i));
        if (!m) continue;
        uint32_t e = 0xbb00u + 16 * m, pa = u32(prog, e + 8), cnt = u32(prog, e + 12), seen = 0;
        for (uint32_t j = 0; j < ndone; j++) seen |= done[j] == pa;
        if (seen || ndone == 0x1000) continue;
        done[ndone++] = pa;
        float *pt = (float *)(m2.polygon_rom + MANX_POLY_WORD + (pa & 0x7fffffu));
        for (int k = 0; k < 6; k++) pt[k] *= scale;
        float *r = pt + 6;
        for (uint32_t k = 0; k < cnt; k++, r += 10) {
            uint32_t attr;
            memcpy(&attr, r, 4);
            if ((attr & 3) == 0) break;
            r[4] *= scale; r[5] *= scale; r[6] *= scale;
            if (attr & 1) { r[7] *= scale; r[8] *= scale; r[9] *= scale; }
        }
    }
    free(prog);
    uint32_t cw = h[2];
    manx_grid_size = (h[4] + 0xffffu) & ~0xffffu;
    manx_grid = calloc(1, manx_grid_size);
    nwall = h[16];
    walls = calloc(nwall ? nwall : 1, sizeof *walls);
    if (fread(m2.copro_data + 4 * h[1], 4, cw, f) != cw || fread(manx_grid, 1, h[4], f) != h[4] ||
        fread(walls, sizeof *walls, nwall, f) != nwall) {
        fprintf(stderr, "manx: %s: short file; no stage 7\n", p); fclose(f); return 0;
    }
    fclose(f);
    grid_a = h[5]; grid_b = h[6]; path = h[14];
    for (int t = 0; t < 6; t++) memcpy(m2.copro_data + 4 * (t * 16 + MANX_STAGE), &h[7 + t], 4);
    manx_ok = 1;
    return 1;
}

uint32_t m2_stage_rd(I960 *c)
{
    uint32_t v = rd32(c, 0x517ae0u);
    return (manx_ok && v == MANX_STAGE) ? MANX_DONOR : v;
}

int m2_stage7(I960 *c) { return manx_ok && rd32(c, 0x517ae0u) == MANX_STAGE; }

uint32_t m2_stage7_list(void) { return MANX_LIST; }

int m2_stage7_skip(I960 *c, uint32_t sec) { return m2_stage7(c) && sec >= MANX_SECTIONS; }

uint32_t m2_stage7_sections(void) { return MANX_SECTIONS; }

uint32_t m2_stage7_grid(int b) { return b ? grid_b : grid_a; }

/* Walls (tools/manxcourse.py): after the racer update's ground lookup for a wheel (0x215370 at 0x20F7D4 front,
 * 0x20F808 rear; the point looked up is the wheel's position plus the racer's velocity, so next frame's), if that
 * point is in a Manx TT wall strip: Manx TT's test, the point's distance past the strip's inner edge along its
 * push. The velocity is turned so the point lands on the edge instead; the bike keeps its speed along the wall.
 * Motor Raid's own answer to a wheel on a wall bank (attribute 1; measured on stage 1, a hard hit: the heading is
 * kicked 7.4 degrees away from the wall and the speed cut 18% in one frame) takes its direction from the bank's
 * normal, which the lookup stores in the racer. A Manx wall strip is flat, so that normal is replaced with Motor
 * Raid's wall-bank normal (its walled street, How to Play: y 0.469, all 598 banks) turned along Manx TT's push;
 * the ground height stays the strip's.
 * Racer: velocity +0x88/+0x90; wheels +0x494/+0x49C and +0x53C/+0x544; quad, normal and attribute from the
 * lookups +0x508/+0x4B8/+0x524 and +0x5B0/+0x560/+0x5CC (measured, traces 2026-11-29). */
void m2_stage7_wall(I960 *c, uint32_t racer, int rear)
{
    uint32_t q = rd32(c, racer + (rear ? 0x5b0u : 0x508u)), attr = rd32(c, racer + (rear ? 0x5ccu : 0x524u));
    if (attr != 1 || q >= nwall || (walls[q].px == 0 && walls[q].pz == 0)) return;
    float vx, vz, wx, wz;
    uint32_t t;
    t = rd32(c, racer + 0x88); memcpy(&vx, &t, 4);
    t = rd32(c, racer + 0x90); memcpy(&vz, &t, 4);
    t = rd32(c, racer + (rear ? 0x53cu : 0x494u)); memcpy(&wx, &t, 4);
    t = rd32(c, racer + (rear ? 0x544u : 0x49cu)); memcpy(&wz, &t, 4);
    /* Manx TT's walls work from either side. A wall between two roads is two thin strips back to back, pushing
     * opposite ways (the pit-lane wall; the final corner's, 2.2 deep at this scale), and a hard hit can carry the
     * point past the first into the second. So the side comes from where the wheel is now: on the strip's road side
     * or in it, the strip's inner edge holds it; beyond its back edge, the back edge does, facing the other way. */
    float px = walls[q].px, pz = walls[q].pz, edge = walls[q].inner;
    if (wx * px + wz * pz < walls[q].outer) { px = -px; pz = -pz; edge = -walls[q].outer; }
    static const float ny = 0.469f, nh = 0.88319f;   /* How to Play wall banks: normal y, sqrt(1 - y * y) */
    float n[3] = { px * nh, ny, pz * nh };
    for (int i = 0; i < 3; i++) { memcpy(&t, &n[i], 4); wr32(c, racer + (rear ? 0x560u : 0x4b8u) + 4u * (uint32_t)i, t); }
    float d = edge - ((wx + vx) * px + (wz + vz) * pz);
    if (d <= 0) return;
    vx += px * d;
    vz += pz * d;
    memcpy(&t, &vx, 4); wr32(c, racer + 0x88, t);
    memcpy(&t, &vz, 4); wr32(c, racer + 0x90, t);
}

uint32_t m2_stage7_path(I960 *c, uint32_t v) { return m2_stage7(c) ? path : v; }

