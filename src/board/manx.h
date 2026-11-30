/* Stage 7: a Manx TT circuit added to Motor Raid (src/board/manx.c). */
#ifndef MANX_H
#define MANX_H
#include <stdint.h>
#include "../cpu/i960.h"

#define MANX_STAGE      7u          /* the new stage number (0x517AE0) */
#define MANX_POLY_WORD  0x600000u   /* Manx TT polygon ROM words 0-0x1FFFFF, in the port's free polygon space */
#define MANX_TEX_U16    0x400000u   /* Manx TT texture ROM (points/headers), in the port's free texture space */
#define MANX_GRID_ADDR  0x7000000u  /* stage 7's collision grids (an i960 range the board leaves unused) */

extern int manx_ok;   /* the Manx TT ROMs and captured video state were found */
extern uint8_t *manx_grid;       /* mapped at MANX_GRID_ADDR (src/board/model2.c) */
extern uint32_t manx_grid_size;

/* video state for polygons from Manx TT models (renderer bank 1) */
extern uint32_t *manx_texram0, *manx_texram1;   /* 0x80000 words each */
extern uint16_t *manx_pal;                      /* 0x2000 entries, as the board's palette page */
extern uint16_t *manx_xlat;                     /* 0x6000 entries, as the board's colour tables */
extern uint8_t  *manx_luma;                     /* 0x8000 bytes */

/* loads Manx TT's program, polygon and texture ROMs from <romdir>/manxtt and the video state from <statedir>;
 * writes the stage 7 model entries and section list into the free program space */
int manx_init(const char *romdir, const char *statedir);

/* game-code hooks (tools/i960recomp.py) */
uint32_t m2_stage_rd(I960 *c);              /* the stage number as the game's code sees it */
int m2_stage7(I960 *c);                     /* the real stage is the Manx stage */
uint32_t m2_stage7_list(void);              /* address of the stage's {count, list} */
int m2_stage7_skip(I960 *c, uint32_t sec);  /* a section beyond the stage's per-section tables */
uint32_t m2_stage7_sections(void);          /* the stage's section count */
uint32_t m2_stage7_grid(int b);             /* the i960 address of collision grid A (0) or B (1) */
uint32_t m2_stage7_path(I960 *c, uint32_t v);   /* racing line head: the stage's for stage 7, else v */
void m2_stage7_wall(I960 *c, uint32_t racer, int rear);   /* keep a wheel out of a wall strip */

#endif
