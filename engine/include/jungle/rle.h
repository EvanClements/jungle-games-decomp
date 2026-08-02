#ifndef JG_RLE_H
#define JG_RLE_H
#include <stddef.h>
#include <stdint.h>
#include "jungle/error.h"

/* Decode one sprite RLE row into dst[0..width). Always writes exactly width
   bytes (decoded pixels then zero pad). Returns JG_ERR if the decoded pixels
   would exceed width or the source ends mid-opcode. */
jg_status jg_rle_decode_row(const uint8_t *src, size_t src_len, uint16_t width,
                            uint8_t *dst, jg_error *e);

#endif
