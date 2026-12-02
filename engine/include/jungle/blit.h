#ifndef JG_BLIT_H
#define JG_BLIT_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Indexed (palette-entry) blit primitives. Ports of JUNGS01 S_020 / S_019 /
   the masked S_015+S_019 variant (0x21a6). All primitives clip against the
   destination rectangle (0,0)-(w,h); pixel value 0 is the transparent
   colour key for the blit primitives. */

/* S_020: solid fill. */
void jg_blit_fill(uint8_t *dst, int w, int h, int pitch,
                  int x, int y, int fw, int fh, uint8_t color);

/* S_019: raw indexed blit, colour-key 0 transparent, optional horizontal
   mirror. `src` holds `src_pitch * sh` bytes. */
void jg_blit_indexed(uint8_t *dst, int w, int h, int pitch,
                     int dx, int dy,
                     const uint8_t *src, int src_pitch, int sw, int sh,
                     bool mirror);

/* 0x21a6: masked variant -- a source pixel is written only where the
   destination pixel is already non-zero (overlay layers). */
void jg_blit_indexed_masked(uint8_t *dst, int w, int h, int pitch,
                            int dx, int dy,
                            const uint8_t *src, int src_pitch, int sw, int sh,
                            bool mirror);

#endif
