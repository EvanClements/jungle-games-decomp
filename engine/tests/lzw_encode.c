#include "lzw_encode.h"

/* Greedy longest-match encoder with the same dictionary schedule as
   jg_lzw_decode: adds prev+first(current) after each emitted code, freezes
   at EOI. Uses a flat (prefix<<8 | byte) hash-free lookup: fine for tests. */
size_t jg_lzw_encode(const uint8_t *src, size_t n, int width,
                     uint8_t *dst, size_t dst_cap) {
    if (width < 9 || width > 12) return 0;
    const uint32_t eoi = (1u << width) - 1;

    /* dict[code] = (prefix_code << 8) | last_byte; literals are implicit. */
    uint32_t dict[4096];
    uint32_t next = 0x100;

    uint32_t acc = 0; int nbits = 0; size_t out = 0;

    /* emit one code, MSB-first */
    #define EMIT(code) do { \
        acc = (acc << width) | (uint32_t)(code); \
        nbits += width; \
        while (nbits >= 8) { \
            if (out >= dst_cap) return 0; \
            dst[out++] = (uint8_t)((acc >> (nbits - 8)) & 0xFF); \
            nbits -= 8; \
            acc &= (1u << nbits) - 1; \
        } \
    } while (0)

    long cur = -1;                 /* current code, -1 = empty */
    for (size_t i = 0; i < n; i++) {
        uint8_t b = src[i];
        if (cur < 0) { cur = b; continue; }
        /* look for (cur, b) among defined entries */
        uint32_t want = ((uint32_t)cur << 8) | b;
        long found = -1;
        for (uint32_t c = 0x100; c < next; c++) {
            if (dict[c] == want) { found = (long)c; break; }
        }
        if (found >= 0) { cur = found; continue; }
        EMIT((uint32_t)cur);
        if (next < eoi) dict[next++] = want;
        cur = b;
    }
    if (cur >= 0) EMIT((uint32_t)cur);
    EMIT(eoi);

    /* Flush the final partial byte, if any. */
    if (nbits) {
        if (out >= dst_cap) return 0;
        dst[out++] = (uint8_t)((acc << (8 - nbits)) & 0xFF);
    }
    #undef EMIT
    return out;
}
