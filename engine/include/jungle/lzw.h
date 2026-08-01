#ifndef JG_LZW_H
#define JG_LZW_H
#include <stddef.h>
#include <stdint.h>
#include "jungle/error.h"

/* Fixed-width, MSB-first LZW. width must be 9..12. Writes to dst without
   exceeding dst_cap; sets *out_len. Returns JG_ERR on bad width, a stream
   that ends before EOI, an output that would exceed dst_cap, or an illegal
   first code. */
jg_status jg_lzw_decode(const uint8_t *src, size_t src_len, int width,
                        uint8_t *dst, size_t dst_cap, size_t *out_len,
                        jg_error *e);

/* The 0x2000 byte-run codec. (Implemented in Task 3.) */
jg_status jg_runs_decode(const uint8_t *src, size_t src_len,
                         uint8_t *dst, size_t dst_cap, size_t *out_len,
                         jg_error *e);

#endif
