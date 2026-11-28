/* Boot test: run the recompiled game for N frames, then report what it touched. */
#include <stdio.h>
#include <stdlib.h>
#include "board/model2.h"

extern int i960_profile;
void i960_profile_dump(int top);

static uint64_t stop_frame = 120;

static void report(void)
{
    printf("frames %llu, cycles %lld, ip %08x, intena %03x, TGP %s, %llu TGP cycles\n",
           (unsigned long long)m2.frame, (long long)m2.cpu.cycles, m2.cpu.ip, m2.intena,
           m2.tgp_running ? "running" : "not booted", (unsigned long long)m2.tgp.cycles);
    printf("geometrizer: %llu frames parsed; last: %d polygons, %d windows, %u commands, %u unknown raster commands\n",
           (unsigned long long)m2.geo_frames, m2.geo_frame.count, m2.geo_frame.windows, m2.geo_frame.ops, m2.geo_frame.unknown_ops);
    printf("tgp: %u words in, %u out (%u non-zero), bank writes %u, bank reads %u, last bank %08x\n", m2.tgp_in, m2.tgp_out, m2.tgp_out_nz, m2.tgp_bankw, m2.tgp_bankr, m2.tgp_last_bank);
    if (m2.stub[0x104] && m2.stub[0x106])
        printf("sync registers: H %d, V %d\n", *(int16_t *)m2.stub[0x104], *(int16_t *)m2.stub[0x106]);
    printf("unimplemented device pages touched (reads / writes):\n");
    for (int p = 0; p < 0x10000; p++)
        if (m2.stub_reads[p] || m2.stub_writes[p])
            printf("  %08x  %8u / %8u\n", (unsigned)p << 16, m2.stub_reads[p], m2.stub_writes[p]);
    if (i960_profile) { printf("most-called functions:\n"); i960_profile_dump(25); }
}

static void on_frame(void)
{
    { extern int tgp_trace; static uint64_t at; if (!at) { const char *t = getenv("TGP_TRACE_AT"); at = t ? strtoull(t, NULL, 10) : ~0ull; } if (m2.frame == at) tgp_trace = 120; }
    if (m2.frame >= stop_frame) { report(); exit(0); }
}

int main(int argc, char **argv)
{
    const char *roms = argc > 1 ? argv[1] : "roms";
    if (argc > 2) stop_frame = strtoull(argv[2], NULL, 10);
    i960_profile = getenv("I960_PROFILE") != NULL;
    { extern int m2geo_dump_frame; const char *d = getenv("M2GEO_DUMP"); if (d) m2geo_dump_frame = atoi(d); }
    m2_init(roms, getenv("M2_EEPROM"));   /* default: blank EEPROM, not saved */
    m2.on_frame = on_frame;
    i960_run(&m2.cpu);
    return 0;
}
