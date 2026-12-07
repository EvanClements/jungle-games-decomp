#include "jungle/png.h"
#include <stdlib.h>
#include <string.h>

/* See jungle/png.h. Only the subset the converter emits, and that on purpose:
   a general PNG decoder would need interlace, 16-bit, truecolour and gamma
   handling that no shipped asset uses and no test can witness. */

#ifdef JG_HAVE_ZLIB
#include <zlib.h>
#endif

bool jg_png_supported(void) {
#ifdef JG_HAVE_ZLIB
    return true;
#else
    return false;
#endif
}

void jg_png_free(jg_png *p) {
    if (!p) return;
    free(p->indices);
    p->indices = NULL;
    p->width = p->height = 0;
    p->count = 0;
}

#ifndef JG_HAVE_ZLIB

jg_status jg_png_decode(const uint8_t *png, size_t n, jg_png *out, jg_error *e) {
    (void)png; (void)n;
    if (out) { out->indices = NULL; out->count = 0; }
    jg_error_set(e, "png: this build has no zlib, so converted assets cannot "
                    "be read (reconfigure with zlib present)");
    return JG_ERR;
}

#else

typedef struct { uint32_t w, h; uint8_t depth, colour, interlace; } ihdr;

static uint32_t be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

/* Undo the per-row filter in place, row by row (bpp = 1 for 8-bit paletted). */
static void unfilter(uint8_t *data, size_t h, size_t stride) {
    for (size_t y = 0; y < h; y++) {
        uint8_t *row = data + y * (stride + 1);
        uint8_t type = row[0];
        uint8_t *cur = row + 1;
        const uint8_t *prev = y ? data + (y - 1) * (stride + 1) + 1 : NULL;
        switch (type) {
        case 0:
            break;
        case 1:                                  /* Sub */
            for (size_t x = 1; x < stride; x++) cur[x] = (uint8_t)(cur[x] + cur[x - 1]);
            break;
        case 2:                                  /* Up */
            if (prev) for (size_t x = 0; x < stride; x++) cur[x] = (uint8_t)(cur[x] + prev[x]);
            break;
        case 3:                                  /* Average */
            for (size_t x = 0; x < stride; x++) {
                unsigned a = x ? cur[x - 1] : 0;
                unsigned b = prev ? prev[x] : 0;
                cur[x] = (uint8_t)(cur[x] + ((a + b) >> 1));
            }
            break;
        case 4:                                  /* Paeth */
            for (size_t x = 0; x < stride; x++) {
                int a = x ? cur[x - 1] : 0;
                int b = prev ? prev[x] : 0;
                int c = (x && prev) ? prev[x - 1] : 0;
                int p = a + b - c;
                int pa = p > a ? p - a : a - p;
                int pb = p > b ? p - b : b - p;
                int pc = p > c ? p - c : c - p;
                int pr = (pa <= pb && pa <= pc) ? a : (pb <= pc ? b : c);
                cur[x] = (uint8_t)(cur[x] + pr);
            }
            break;
        default:
            /* Unreachable: the caller rejected a bad filter byte below. */
            break;
        }
    }
}

jg_status jg_png_decode(const uint8_t *png, size_t n, jg_png *out, jg_error *e) {
    static const uint8_t sig[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n' };
    if (!out) { jg_error_set(e, "png: no output"); return JG_ERR; }
    memset(out, 0, sizeof *out);
    if (n < 8 || memcmp(png, sig, 8) != 0) {
        jg_error_set(e, "png: bad signature");
        return JG_ERR;
    }
    ihdr hdr = { 0, 0, 0, 0, 0 };
    const uint8_t *idat[64];
    size_t idat_len[64], idat_n = 0, idat_total = 0;
    bool have_plte = false, have_end = false;
    size_t p = 8;
    while (p + 8 <= n) {
        uint32_t len = be32(png + p);
        const uint8_t *type = png + p + 4;
        const uint8_t *body = png + p + 8;
        if (len > n - p - 12) { jg_error_set(e, "png: chunk past end"); return JG_ERR; }
        if (memcmp(type, "IHDR", 4) == 0) {
            if (len != 13) { jg_error_set(e, "png: IHDR size %u", len); return JG_ERR; }
            hdr.w = be32(body);
            hdr.h = be32(body + 4);
            hdr.depth = body[8];
            hdr.colour = body[9];
            hdr.interlace = body[12];
            if (body[10] != 0 || body[11] != 0) {
                jg_error_set(e, "png: compression/filter method unsupported");
                return JG_ERR;
            }
        } else if (memcmp(type, "PLTE", 4) == 0) {
            have_plte = true;
        } else if (memcmp(type, "IDAT", 4) == 0) {
            if (idat_n == sizeof idat / sizeof idat[0]) {
                jg_error_set(e, "png: too many IDAT chunks");
                return JG_ERR;
            }
            idat[idat_n] = body;
            idat_len[idat_n++] = len;
            idat_total += len;
        } else if (memcmp(type, "IEND", 4) == 0) {
            have_end = true;
            break;
        }
        p += 12 + (size_t)len;                   /* len + type + body + CRC */
    }
    if (!hdr.w || !hdr.h) { jg_error_set(e, "png: no IHDR"); return JG_ERR; }
    if (hdr.depth != 8 || hdr.colour != 3) {
        jg_error_set(e, "png: only 8-bit palette PNGs are supported (depth %u, "
                        "colour type %u)", hdr.depth, hdr.colour);
        return JG_ERR;
    }
    if (hdr.interlace != 0) { jg_error_set(e, "png: interlaced PNG"); return JG_ERR; }
    if (!have_plte) { jg_error_set(e, "png: palette PNG without PLTE"); return JG_ERR; }
    if (!idat_n) { jg_error_set(e, "png: no IDAT"); return JG_ERR; }
    if (!have_end) { jg_error_set(e, "png: no IEND"); return JG_ERR; }
    if (hdr.w > 65535 || hdr.h > 65535) { jg_error_set(e, "png: image too large"); return JG_ERR; }

    size_t stride = hdr.w;
    size_t raw_len = (stride + 1) * (size_t)hdr.h;
    uint8_t *raw = malloc(raw_len ? raw_len : 1);
    if (!raw) { jg_error_set(e, "png: out of memory"); return JG_ERR; }

    /* Concatenate the IDAT payloads: a zlib stream may be split anywhere. */
    uint8_t *z = malloc(idat_total ? idat_total : 1);
    if (!z) { free(raw); jg_error_set(e, "png: out of memory"); return JG_ERR; }
    size_t zoff = 0;
    for (size_t i = 0; i < idat_n; i++) {
        memcpy(z + zoff, idat[i], idat_len[i]);
        zoff += idat_len[i];
    }
    uLongf out_len = (uLongf)raw_len;
    int rc = uncompress(raw, &out_len, z, (uLong)zoff);
    free(z);
    if (rc != Z_OK || out_len != raw_len) {
        free(raw);
        jg_error_set(e, "png: inflate failed (zlib %d, %lu of %lu bytes)", rc,
                     (unsigned long)out_len, (unsigned long)raw_len);
        return JG_ERR;
    }
    /* Reject an unknown filter type before mutate-in-place filtering. */
    for (size_t y = 0; y < hdr.h; y++) {
        uint8_t f = raw[y * (stride + 1)];
        if (f <= 4) continue;
        free(raw);
        jg_error_set(e, "png: bad filter type %u on row %zu", f, y);
        return JG_ERR;
    }
    unfilter(raw, hdr.h, stride);

    /* Drop the filter byte per row into the caller's packed buffer. */
    uint8_t *idx = malloc(stride * (size_t)hdr.h);
    if (!idx) { free(raw); jg_error_set(e, "png: out of memory"); return JG_ERR; }
    for (size_t y = 0; y < hdr.h; y++)
        memcpy(idx + y * stride, raw + y * (stride + 1) + 1, stride);
    free(raw);
    out->width = (uint16_t)hdr.w;
    out->height = (uint16_t)hdr.h;
    out->indices = idx;
    out->count = stride * (size_t)hdr.h;
    return JG_OK;
}

#endif /* JG_HAVE_ZLIB */
