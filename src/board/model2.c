/* Sega Model 2A-CRX board for the recompiled Motor Raid: memory map, copro (TGP) FIFOs,
 * interrupts, timers, vblank. Register behaviour follows MAME's model2 driver.
 * Devices not yet written (geometrizer, tilemap, palette, I/O, sound) are RAM-backed stubs
 * that count accesses. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../cpu/i960.h"
#include "../tgp/tgp.h"
#include "model2.h"
#include "m2io.h"

#define CPU_HZ 25000000
#define FRAME_CYCLES (CPU_HZ / 16000000.0 * 656 * 424)   /* 16 MHz pixel clock, 656 x 424 */

M2 m2;

/* ---------------- ROM loading ---------------- */
static uint8_t *load_file(const char *dir, const char *name, size_t want)
{
    char p[512];
    snprintf(p, sizeof p, "%s/%s", dir, name);
    FILE *f = fopen(p, "rb");
    if (!f) { fprintf(stderr, "missing ROM %s\n", p); exit(2); }
    uint8_t *b = malloc(want);
    size_t n = fread(b, 1, want, f);
    fclose(f);
    if (n != want) { fprintf(stderr, "ROM %s: %zu bytes, expected %zu\n", p, n, want); exit(2); }
    return b;
}

/* ROM_LOAD32_WORD pair: 16-bit halves interleaved into 32-bit words */
static void load32_word(uint8_t *dst, const char *dir, const char *even, const char *odd, size_t each)
{
    uint8_t *e = load_file(dir, even, each), *o = load_file(dir, odd, each);
    for (size_t i = 0; i < each; i += 2) {
        memcpy(dst + i * 2, e + i, 2);
        memcpy(dst + i * 2 + 2, o + i, 2);
    }
    free(e); free(o);
}

static void load_roms(const char *dir)
{
    m2.prog = calloc(1, 0x200000);
    load32_word(m2.prog, dir, "epr-20007.12", "epr-20008.13", 0x80000);
    m2.data = calloc(1, 0x2400000);
    load32_word(m2.data + 0x0000000, dir, "mpr-20019.10", "mpr-20020.11", 0x400000);
    load32_word(m2.data + 0x0800000, dir, "mpr-20017.8", "mpr-20018.9", 0x400000);
    load32_word(m2.data + 0x1000000, dir, "mpr-20015.6", "mpr-20016.7", 0x400000);
    load32_word(m2.data + 0x1800000, dir, "epr-20013.4", "epr-20014.5", 0x80000);
    for (int i = 1; i < 8; i++) memcpy(m2.data + 0x1800000 + i * 0x100000, m2.data + 0x1800000, 0x100000);
    m2.copro_data = calloc(1, 0x800000);
    load32_word(m2.copro_data, dir, "epr-20011.28", "epr-20012.29", 0x100000);
    m2.tgp_tables = calloc(1, 0x40000);
    load32_word(m2.tgp_tables, dir, "opr-14742a.45", "opr-14743a.46", 0x20000);
}

/* ---------------- memory map ---------------- */
static void map_direct(uint32_t lo, uint32_t size, uint8_t *mem, uint32_t memsize, int writable)
{
    for (uint32_t a = lo; a < lo + size; a += 0x10000) {
        uint8_t *p = mem + ((a - lo) % memsize);
        m2.cpu.rpage[a >> 16] = p;
        m2.cpu.wpage[a >> 16] = writable ? p : NULL;
    }
}

/* RAM-backed stub storage for unimplemented devices, one 64 KB page each, allocated on use */
static uint8_t *stub_page(uint32_t a)
{
    uint32_t pg = a >> 16;
    if (!m2.stub[pg]) m2.stub[pg] = calloc(1, 0x10000);
    return m2.stub[pg];
}

static void stub_count(uint32_t a, int write)
{
    uint32_t pg = a >> 16;
    if (write) m2.stub_writes[pg]++; else m2.stub_reads[pg]++;
}

/* ---------------- TGP (copro) ---------------- */
static uint32_t fin[1 << 16], fout[1 << 16];
static uint32_t fin_r, fin_w, fout_r, fout_w;
#define FIFO_N(r, w) ((w) - (r))

bool tgp_fifo_in_pop(TGP *s, uint32_t *v)
{
    (void)s;
    if (fin_r == fin_w) return false;
    *v = fin[fin_r++ & 0xffff];
    return true;
}
uint32_t tgp_rf_read(TGP *s, unsigned i) { (void)s; (void)i; return 0; }
void tgp_rf_write(TGP *s, unsigned i, uint32_t v)
{
    (void)s;
    if (i == 2) fout[fout_w++ & 0xffff] = v;
    else if (i == 3) m2.tgp_bank = v;
}
static uint32_t table(uint32_t i) { uint32_t v; memcpy(&v, m2.tgp_tables + 4 * (i & 0xffff), 4); return v; }
uint32_t tgp_io_read(TGP *s, uint16_t ea)
{
    (void)s;
    if (m2.tgp_bank & 0xc00000) {
        uint32_t adr = (m2.tgp_bank & 0xff0000) | ea, v = 0;
        if (adr & 0x800000) memcpy(&v, m2.copro_data + 4 * (adr & 0x1fffff), 4);
        else if (adr & 0x400000) memcpy(&v, m2.bufferram + 4 * (adr & 0x7fff), 4);
        return v;
    }
    if (ea == 0x20 || ea == 0x21) {   /* sin/cos */
        uint32_t ang = m2.sincos_base + (ea - 0x20) * 0x4000, idx = ang & 0x3fff;
        if (ang & 0x4000) idx = (0x4000 - idx) < 0x3fff ? 0x4000 - idx : 0x3fff;
        uint32_t r = table(idx);
        return (ang & 0x8000) ? r ^ 0x80000000u : r;
    }
    if (ea >= 0x24 && ea <= 0x27) {   /* atan */
        uint8_t ie = (uint8_t)(0x88 - (m2.atan_base[3] >> 23));
        int s0 = !!(m2.atan_base[0] & 0x80000000u), s1 = !!(m2.atan_base[1] & 0x80000000u);
        int s2 = (m2.atan_base[0] & 0x7fffffffu) <= (m2.atan_base[1] & 0x7fffffffu);
        uint32_t im = m2.atan_base[3] & 0x7fffff;
        uint32_t idx = ie <= 0x17 ? (im | 0x800000) >> ie : 0;
        if (idx == 0x4000) idx = 0x3fff;
        uint32_t r = table(idx | 0x4000);
        if (s0 ^ s1 ^ s2) r >>= 16;
        if (s2) r += 0x4000;
        if ((s0 && !s2) || (s1 && s2)) r += 0x8000;
        return r & 0xffff;
    }
    if (ea == 0x28 || ea == 0x29) {   /* 1/x */
        uint32_t idx = ((m2.inv_base >> 9) & 0x3ffe) | (ea & 1);
        uint32_t r = table(idx | 0x8000);
        uint8_t bexp = (m2.inv_base >> 23) & 0xff;
        uint8_t ex = (uint8_t)((r >> 23) + (0x7f - bexp));
        r = (r & 0x007fffff) | ((uint32_t)ex << 23);
        if ((m2.inv_base & 0x80000000u) && (ea & 1)) r |= 0x80000000u;
        return r;
    }
    if (ea == 0x2a || ea == 0x2b) {   /* 1/sqrt(x) */
        uint32_t idx = 0x2000 ^ (((m2.isqrt_base >> 10) & 0x3ffe) | (ea & 1));
        uint32_t r = table(idx | 0xc000);
        uint8_t bexp = (m2.isqrt_base >> 24) & 0x7f;
        uint8_t ex = (uint8_t)((r >> 23) + (0x3f - bexp));
        r = (r & 0x807fffff) | ((uint32_t)ex << 23);
        if (!(ea & 1)) r &= 0x7fffffffu;
        return r;
    }
    return 0;
}
void tgp_io_write(TGP *s, uint16_t ea, uint32_t v)
{
    if (m2.tgp_bank & 0xc00000) {
        uint32_t adr = (m2.tgp_bank & 0xff0000) | ea;
        if (adr & 0x400000) memcpy(m2.bufferram + 4 * (adr & 0x7fff), &v, 4);
        return;
    }
    if (ea == 0x20 || ea == 0x21) m2.sincos_base = v;
    else if (ea >= 0x24 && ea <= 0x27) {
        m2.atan_base[ea - 0x24] = v;
        s->gpio[0] = (m2.atan_base[0] & 0x7fffffffu) <= (m2.atan_base[1] & 0x7fffffffu);
    } else if (ea == 0x28 || ea == 0x29) m2.inv_base = v;
    else if (ea == 0x2a || ea == 0x2b) m2.isqrt_base = v;
}
void tgp_log_badreg(TGP *s, int w, unsigned r, uint16_t pc)
{
    (void)s;
    if (m2.tgp_badreg++ < 20) fprintf(stderr, "tgp: unimplemented reg %s %02x at %03x\n", w ? "write" : "read", r, pc);
}

static void tgp_push(uint32_t v)
{
    fin[fin_w++ & 0xffff] = v;
    if (FIFO_N(fin_r, fin_w) > 0x8000) tgp_run(&m2.tgp, 1 << 30);
}

static void tgp_catch_up(void)
{
    if (m2.tgp_running) tgp_run(&m2.tgp, 1 << 30);   /* runs until it waits for input */
}

static uint32_t copro_fifo_read(void)
{
    if (fout_r == fout_w) tgp_catch_up();
    if (fout_r == fout_w) {
        if (m2.fifo_starve++ < 10) fprintf(stderr, "copro: i960 read an empty output FIFO (ip %08x)\n", m2.cpu.ip);
        return 0;
    }
    return fout[fout_r++ & 0xffff];
}

static void copro_ctl1_write(uint32_t v)
{
    if ((v ^ m2.coproctl) == 0x80000000u) {
        if (v & 0x80000000u) { m2.coprocnt = 0; m2.tgp_running = 0; }
        else {
            fprintf(stderr, "copro: booting TGP with %u words\n", m2.coprocnt);
            tgp_reset(&m2.tgp);
            fin_r = fin_w = fout_r = fout_w = 0;
            m2.tgp_running = 1;
            tgp_catch_up();
        }
    }
    m2.coproctl = v;
}

/* ---------------- interrupts / timers ---------------- */
static void irq_update(void)
{
    i960_set_irq_line(&m2.cpu, 0, (m2.intreq & 0x001) != 0);
    i960_set_irq_line(&m2.cpu, 1, (m2.intreq & 0x002) != 0);
    i960_set_irq_line(&m2.cpu, 2, (m2.intreq & 0x3fc) != 0);
    i960_set_irq_line(&m2.cpu, 3, (m2.intreq & 0xc00) != 0);
}

static uint32_t timer_read(int i)
{
    if (m2.timerrun[i]) {
        int64_t el = m2.cpu.cycles - m2.timerstart[i];
        m2.timervals[i] = m2.timerorig[i] - (uint32_t)el;
    }
    return m2.timervals[i];
}

static void timer_write(int i, uint32_t v)
{
    m2.timervals[i] = m2.timerorig[i] = v;
    m2.timerstart[i] = m2.cpu.cycles;
    m2.timerrun[i] = 1;
    m2.cpu.next_event = 0;
}

void m2_scheduler(I960 *c)
{
    int64_t now = c->cycles, next = (int64_t)m2.next_vblank;
    for (int i = 0; i < 4; i++) {
        if (!m2.timerrun[i]) continue;
        int64_t due = m2.timerstart[i] + (int64_t)m2.timerorig[i];
        if (now >= due) {
            m2.timerrun[i] = 0;
            m2.timervals[i] = 0xfffff;
            uint32_t line = 1u << (i + 2);
            if (m2.intena & line) { m2.intreq |= line; irq_update(); }
        } else if (due < next) next = due;
    }
    if (now >= (int64_t)m2.next_vblank) {
        m2.frame++;
        m2.next_vblank += FRAME_CYCLES;
        if (m2.intena & 1) { m2.intreq |= 1; irq_update(); }
        if (m2.on_frame) m2.on_frame();
        next = (int64_t)m2.next_vblank;
        for (int i = 0; i < 4; i++)
            if (m2.timerrun[i] && m2.timerstart[i] + (int64_t)m2.timerorig[i] < next)
                next = m2.timerstart[i] + (int64_t)m2.timerorig[i];
    }
    c->next_event = next;
}

/* ---------------- link board (M2COMM), as MAME without its network simulation ----------------
 * 0x1a00000-0x1a03fff shared RAM, 0x1a04000 CN (enable), 0x1a04002 FG (flag); mirror 0x10000 */
static uint8_t comm_shared[0x4000];
static uint8_t comm_cn, comm_fg, comm_zfg;

static int comm_byte_read(uint32_t a, uint8_t *v)
{
    uint32_t o = a & 0xffff;
    if (o < 0x4000) { *v = comm_shared[o]; return 1; }
    if (o == 0x4000) { *v = (uint8_t)(comm_cn | 0xfe); return 1; }
    if (o == 0x4002) { *v = (uint8_t)(comm_fg | (uint8_t)(~comm_zfg << 7) | 0x7e); return 1; }
    *v = 0;
    return 0;
}

static void comm_byte_write(uint32_t a, uint8_t v)
{
    uint32_t o = a & 0xffff;
    if (o < 0x4000) comm_shared[o] = v;
    else if (o == 0x4000) { comm_cn = v & 1; if (!comm_cn) comm_zfg = comm_cn = comm_fg = 0; }
    else if (o == 0x4002) comm_fg = v & 1;
}

/* ---------------- MMIO ---------------- */
int m2_mmio_burst(I960 *c, uint32_t a)
{
    (void)c;
    /* the copro FIFO port is the one non-burst device the game reads with ldl/ldq */
    return !(a >= 0x884000 && a < 0x888000);
}

uint32_t m2_mmio_read(I960 *c, uint32_t a, int size)
{
    (void)c;
    if (a >= 0x884000 && a < 0x888000) return copro_fifo_read();
    switch (a) {
    case 0x980000: return m2.coproctl;
    case 0x980004: if (fout_r == fout_w) tgp_catch_up(); return fout_r == fout_w ? 1 : 0;
    case 0x98000c: return (((uint32_t)m2.frame & 2) << 1) | (m2.videocontrol & 3);
    case 0xe80000: return m2.intreq;
    case 0xe80004: return m2.intena;
    case 0xf00000: case 0xf00004: case 0xf00008: case 0xf0000c: return timer_read((a >> 2) & 3);
    }
    if (a >= 0x1c00000 && a < 0x1c00020) {   /* 315-5649: register n at byte (n/2)*4 + (n&1)*2 */
        uint32_t v = 0;
        for (int i = 0; i < size; i++) {
            uint32_t b = a + (uint32_t)i, lane = b & 3;
            if (lane == 0 || lane == 2) v |= (uint32_t)m2io_read((int)(((b - 0x1c00000) >> 2) * 2 + (lane >> 1))) << (8 * i);
        }
        return v;
    }
    if ((a & ~0x1ffffu) == 0x1a00000) {
        uint32_t v = 0;
        for (int i = 0; i < size; i++) { uint8_t b; comm_byte_read(a + (uint32_t)i, &b); v |= (uint32_t)b << (8 * i); }
        m2.comm_reads++;
        return v;
    }
    stub_count(a, 0);
    uint8_t *p = stub_page(a);
    uint32_t v = 0;
    memcpy(&v, p + (a & 0xffff), (size_t)size);
    return v;
}

void m2_mmio_write(I960 *c, uint32_t a, uint32_t v, int size)
{
    (void)c;
    if (a >= 0x884000 && a < 0x888000) {
        if (m2.coproctl & 0x80000000u) { if (m2.coprocnt < TGP_PROG_WORDS) m2.tgp.prog[m2.coprocnt] = v; m2.coprocnt++; }
        else tgp_push(v);
        return;
    }
    if (a >= 0x880000 && a < 0x884000) {   /* copro function port */
        tgp_push((v & 0x800fffffu) | ((((a - 0x880000) >> 4) & 0xff) << 23));
        return;
    }
    switch (a) {
    case 0x980000: copro_ctl1_write(v); return;
    case 0x98000c: m2.videocontrol = v; return;
    case 0xe80000: m2.intreq &= v; irq_update(); return;
    case 0xe80004: m2.intena = v; return;
    case 0xf00000: case 0xf00004: case 0xf00008: case 0xf0000c: timer_write((a >> 2) & 3, v); return;
    }
    if (a < 0x200000) return;   /* ROM */
    if (a >= 0x1c00000 && a < 0x1c00020) {
        for (int i = 0; i < size; i++) {
            uint32_t b = a + (uint32_t)i, lane = b & 3;
            if (lane == 0 || lane == 2) m2io_write((int)(((b - 0x1c00000) >> 2) * 2 + (lane >> 1)), (uint8_t)(v >> (8 * i)));
        }
        return;
    }
    if ((a & ~0x1ffffu) == 0x1a00000) {
        for (int i = 0; i < size; i++) comm_byte_write(a + (uint32_t)i, (uint8_t)(v >> (8 * i)));
        m2.comm_writes++;
        return;
    }
    stub_count(a, 1);
    memcpy(stub_page(a) + (a & 0xffff), &v, (size_t)size);
}

/* ---------------- setup ---------------- */
void m2_init(const char *romdir, const char *eeprom_path)
{
    m2io_init(eeprom_path);
    load_roms(romdir);
    m2.ram200 = calloc(1, 0x40000);
    m2.workram = calloc(1, 0x100000);
    m2.bufferram = calloc(1, 0x20000);
    for (int i = 0; i < 0x20000 / 4; i++) ((uint32_t *)m2.bufferram)[i] = 0x07800f0f;
    m2.backup = calloc(1, 0x10000);
    memset(m2.backup, 0xff, 0x10000);
    I960 *c = &m2.cpu;
    map_direct(0x000000, 0x200000, m2.prog, 0x200000, 0);
    map_direct(0x200000, 0x40000, m2.ram200, 0x40000, 1);
    map_direct(0x500000, 0x100000, m2.workram, 0x100000, 1);
    map_direct(0x900000, 0x80000, m2.bufferram, 0x20000, 1);
    map_direct(0x1d00000, 0x10000, m2.backup, 0x10000, 1);
    /* tilemap: tile RAM 0x1000000 mirror 0x110000, char RAM 0x1080000 mirror 0x100000 */
    m2.tile_ram = calloc(1, 0x10000);
    m2.char_ram = calloc(1, 0x80000);
    map_direct(0x1000000, 0x10000, m2.tile_ram, 0x10000, 1);
    map_direct(0x1010000, 0x10000, m2.tile_ram, 0x10000, 1);
    map_direct(0x1100000, 0x10000, m2.tile_ram, 0x10000, 1);
    map_direct(0x1110000, 0x10000, m2.tile_ram, 0x10000, 1);
    map_direct(0x1080000, 0x80000, m2.char_ram, 0x80000, 1);
    map_direct(0x1180000, 0x80000, m2.char_ram, 0x80000, 1);
    /* palette 0x1800000-0x1803fff, colorxlat 0x1810000-0x181bfff (0x181c000 z-clip lands in this page too) */
    m2.pal_page = calloc(1, 0x10000);
    m2.xlat_page = calloc(1, 0x10000);
    map_direct(0x1800000, 0x10000, m2.pal_page, 0x10000, 1);
    map_direct(0x1810000, 0x10000, m2.xlat_page, 0x10000, 1);
    map_direct(0x2000000, 0x2000000, m2.data, 0x2000000, 0);
    map_direct(0x6000000, 0x1000000, m2.data + 0x1000000, 0x1000000, 0);
    m2.next_vblank = FRAME_CYCLES;
    c->host = &m2;
    i960_reset(c);
    c->next_event = 0;
}
