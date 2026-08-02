#include "jungle/rle.h"

jg_status jg_rle_decode_row(const uint8_t *src, size_t src_len, uint16_t width,
                            uint8_t *dst, jg_error *e) {
    size_t i = 0, out = 0;
    while (i < src_len) {
        uint8_t c = src[i++];
        if (c == 0) break;                        /* end of row */
        if (c < 0x80) {                            /* run of c copies */
            if (i >= src_len) { jg_error_set(e, "RLE: run has no byte"); return JG_ERR; }
            uint8_t v = src[i++];
            if (out + c > width) { jg_error_set(e, "RLE: run overruns width"); return JG_ERR; }
            for (int k = 0; k < c; k++) dst[out++] = v;
        } else {                                   /* literal run */
            size_t n = (size_t)(0xFF - c);
            if (n == 0) {                          /* 0xFF NN explicit count */
                if (i >= src_len) { jg_error_set(e, "RLE: 0xFF has no count"); return JG_ERR; }
                n = src[i++];
            }
            if (i + n > src_len) { jg_error_set(e, "RLE: literal past end"); return JG_ERR; }
            if (out + n > width) { jg_error_set(e, "RLE: literal overruns width"); return JG_ERR; }
            for (size_t k = 0; k < n; k++) dst[out++] = src[i++];
        }
    }
    while (out < width) dst[out++] = 0;            /* zero pad = transparent */
    return JG_OK;
}
