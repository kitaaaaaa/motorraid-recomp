#ifndef MODEL2_H
#define MODEL2_H
#include <stdint.h>
#include "../cpu/i960.h"
#include "../tgp/tgp.h"

typedef struct M2 {
    I960 cpu;
    TGP tgp;
    uint8_t *prog, *data, *copro_data, *tgp_tables;
    uint8_t *ram200, *workram, *bufferram, *backup;
    uint8_t *tile_ram, *char_ram, *pal_page, *xlat_page;   /* System 24 tilemap, palette, colour tables */
    uint8_t *stub[0x10000];
    uint32_t stub_reads[0x10000], stub_writes[0x10000];
    uint32_t coproctl, coprocnt, tgp_bank, tgp_running, tgp_badreg, fifo_starve;
    uint32_t sincos_base, inv_base, isqrt_base, atan_base[4];
    uint32_t intreq, intena, videocontrol;
    uint32_t comm_reads, comm_writes;
    uint32_t timervals[4], timerorig[4], timerrun[4];
    int64_t timerstart[4];
    double next_vblank;
    uint64_t frame;
    void (*on_frame)(void);
} M2;

extern M2 m2;
void m2_init(const char *romdir, const char *eeprom_path);   /* eeprom_path NULL = blank, not saved */

#endif
