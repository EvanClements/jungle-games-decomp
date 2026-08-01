#ifndef JG_LZW_ENCODE_H
#define JG_LZW_ENCODE_H
#include <stddef.h>
#include <stdint.h>
/* Test-only greedy LZW encoder matching jg_lzw_decode's schedule.
   Returns encoded length, or 0 if dst_cap is too small. Emits EOI. */
size_t jg_lzw_encode(const uint8_t *src, size_t n, int width,
                     uint8_t *dst, size_t dst_cap);
#endif
