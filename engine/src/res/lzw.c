#include "jungle/lzw.h"

jg_status jg_lzw_decode(const uint8_t *src, size_t src_len, int width,
                        uint8_t *dst, size_t dst_cap, size_t *out_len,
                        jg_error *e) {
    if (width < 9 || width > 12) {
        jg_error_set(e, "LZW: bad width %d", width);
        return JG_ERR;
    }
    const uint32_t eoi = (1u << width) - 1;
    uint16_t prefix[4096];
    uint8_t  append[4096];
    uint8_t  stack[4096];
    uint32_t next = 0x100;
    uint32_t acc = 0;
    int nbits = 0;
    size_t pos = 0, out = 0;
    long prev = -1;
    uint8_t first = 0;

    for (;;) {
        while (nbits < width) {
            if (pos >= src_len) {
                jg_error_set(e, "LZW: stream ended without EOI");
                return JG_ERR;
            }
            acc = (acc << 8) | src[pos++];
            nbits += 8;
        }
        uint32_t code = (acc >> (nbits - width)) & eoi;
        nbits -= width;
        acc &= nbits ? (1u << nbits) - 1 : 0u;

        if (code == eoi) { *out_len = out; return JG_OK; }

        if (prev < 0) {                       /* first code must be a literal */
            if (code >= 0x100) {
                jg_error_set(e, "LZW: first code %u is not a literal", code);
                return JG_ERR;
            }
            if (out >= dst_cap) {
                jg_error_set(e, "LZW: output exceeds %zu bytes", dst_cap);
                return JG_ERR;
            }
            dst[out++] = (uint8_t)code;
            prev = (long)code;
            first = (uint8_t)code;
            continue;
        }

        uint32_t sp = 0, cur;
        if (code >= next) {                   /* KwKwK: code not yet defined */
            stack[sp++] = first;
            cur = (uint32_t)prev;
        } else {
            cur = code;
        }
        while (cur >= 0x100) { stack[sp++] = append[cur]; cur = prefix[cur]; }
        stack[sp++] = (uint8_t)cur;
        first = (uint8_t)cur;

        if (out + sp > dst_cap) {
            jg_error_set(e, "LZW: output exceeds %zu bytes", dst_cap);
            return JG_ERR;
        }
        while (sp) dst[out++] = stack[--sp];

        if (next < eoi) {                     /* add prev + first(current) */
            prefix[next] = (uint16_t)prev;
            append[next] = first;
            next++;
        }
        prev = (long)code;
    }
}

jg_status jg_runs_decode(const uint8_t *src, size_t src_len,
                         uint8_t *dst, size_t dst_cap, size_t *out_len,
                         jg_error *e) {
    size_t i = 0, out = 0;
    while (i < src_len) {
        uint8_t c = src[i++];
        if (c == 0) {
            if (i + 2 > src_len) { jg_error_set(e, "runs: truncated int16"); return JG_ERR; }
            int16_t v = (int16_t)(src[i] | (src[i + 1] << 8));
            i += 2;
            if (v < 0) {                       /* literal run of -v */
                size_t n = (size_t)(-v);
                if (i + n > src_len)   { jg_error_set(e, "runs: literal past end"); return JG_ERR; }
                if (out + n > dst_cap) { jg_error_set(e, "runs: output overflow"); return JG_ERR; }
                for (size_t k = 0; k < n; k++) dst[out++] = src[i++];
            } else {                            /* fill run of v */
                if (i >= src_len)      { jg_error_set(e, "runs: fill has no byte"); return JG_ERR; }
                uint8_t fill = src[i++];
                if (out + (size_t)v > dst_cap) { jg_error_set(e, "runs: output overflow"); return JG_ERR; }
                for (int k = 0; k < v; k++) dst[out++] = fill;
            }
        } else if (c <= 200) {                  /* fill run of c */
            if (i >= src_len)      { jg_error_set(e, "runs: fill has no byte"); return JG_ERR; }
            uint8_t fill = src[i++];
            if (out + c > dst_cap) { jg_error_set(e, "runs: output overflow"); return JG_ERR; }
            for (int k = 0; k < c; k++) dst[out++] = fill;
        } else {                                /* literal run of c-200 */
            size_t n = (size_t)c - 200;
            if (i + n > src_len)   { jg_error_set(e, "runs: literal past end"); return JG_ERR; }
            if (out + n > dst_cap) { jg_error_set(e, "runs: output overflow"); return JG_ERR; }
            for (size_t k = 0; k < n; k++) dst[out++] = src[i++];
        }
    }
    *out_len = out;
    return JG_OK;
}
