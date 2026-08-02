#ifndef JG_PALETTE_H
#define JG_PALETTE_H
#include <stddef.h>
#include <stdint.h>

/* 256-entry ARGB8888 lookup. Alpha 0 means transparent. Backends do a
   straight argb[index] with no palette arithmetic of their own. */
typedef struct { uint32_t argb[256]; } jg_lut;

/* Build the LUT from a raw palette blob (4 bytes/entry, first 3 = R,G,B).
   Resolves the +10 offset and index-0 transparency here and NOWHERE else. */
void jg_palette_build(jg_lut *lut, const uint8_t *pal, size_t pal_len);

#endif
