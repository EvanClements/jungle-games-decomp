#include "jungle/blit.h"

static int clamp_lo(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

void jg_blit_fill(uint8_t *dst, int w, int h, int pitch,
                  int x, int y, int fw, int fh, uint8_t color) {
    int x0 = clamp_lo(x, 0, w);
    int y0 = clamp_lo(y, 0, h);
    int x1 = clamp_lo(x + fw, 0, w);
    int y1 = clamp_lo(y + fh, 0, h);
    for (int row = y0; row < y1; row++) {
        uint8_t *p = dst + (size_t)row * pitch + x0;
        for (int col = x0; col < x1; col++) *p++ = color;
    }
}

static void blit_core(uint8_t *dst, int w, int h, int pitch,
                      int dx, int dy,
                      const uint8_t *src, int src_pitch, int sw, int sh,
                      bool mirror, bool masked) {
    int x0 = clamp_lo(dx, 0, w);
    int y0 = clamp_lo(dy, 0, h);
    int x1 = clamp_lo(dx + sw, 0, w);
    int y1 = clamp_lo(dy + sh, 0, h);
    for (int row = y0; row < y1; row++) {
        int sy = row - dy;                       /* 0..sh-1 */
        const uint8_t *s = src + (size_t)sy * src_pitch;
        uint8_t *d = dst + (size_t)row * pitch;
        /* adjust the source column base for clipping and mirroring */
        for (int col = x0; col < x1; col++) {
            int sx = mirror ? (sw - 1 - (col - dx)) : (col - dx);
            uint8_t p = s[sx];
            if (p == 0) continue;
            if (masked && d[col] == 0) continue;
            d[col] = p;
        }
    }
}

void jg_blit_indexed(uint8_t *dst, int w, int h, int pitch,
                     int dx, int dy,
                     const uint8_t *src, int src_pitch, int sw, int sh,
                     bool mirror) {
    blit_core(dst, w, h, pitch, dx, dy, src, src_pitch, sw, sh, mirror, false);
}

void jg_blit_indexed_masked(uint8_t *dst, int w, int h, int pitch,
                            int dx, int dy,
                            const uint8_t *src, int src_pitch, int sw, int sh,
                            bool mirror) {
    blit_core(dst, w, h, pitch, dx, dy, src, src_pitch, sw, sh, mirror, true);
}
