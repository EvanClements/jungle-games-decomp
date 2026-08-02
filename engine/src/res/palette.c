#include "jungle/palette.h"

void jg_palette_build(jg_lut *lut, const uint8_t *pal, size_t pal_len) {
    size_t entries = pal_len / 4;
    for (int v = 0; v < 256; v++) {
        if (v < 10) { lut->argb[v] = 0u; continue; }   /* 0 = transparent, 1..9 unused */
        size_t idx = (size_t)v - 10;
        if (idx >= entries) { lut->argb[v] = 0u; continue; }
        uint8_t r = pal[idx * 4 + 0];
        uint8_t g = pal[idx * 4 + 1];
        uint8_t b = pal[idx * 4 + 2];
        lut->argb[v] = 0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
    }
}
