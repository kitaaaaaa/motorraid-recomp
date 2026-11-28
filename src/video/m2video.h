#ifndef M2VIDEO_H
#define M2VIDEO_H
#include <stdint.h>

typedef struct M2Video {
    const uint8_t *tile_ram;    /* 0x10000 bytes */
    const uint8_t *char_ram;    /* 0x80000 bytes */
    const uint16_t *palette;    /* 0x2000 entries, xBBBBBGGGGGRRRRR */
    const uint16_t *colorxlat;  /* 0x6000 entries: R rows 0-31, G 32-63, B 64-95, 256 wide */
} M2Video;

int  m2video_init(int gamma);   /* needs a current GL 4.3 context */
void m2video_frame(const M2Video *in, int win_w, int win_h);

#endif
