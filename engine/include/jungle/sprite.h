#ifndef JG_SPRITE_H
#define JG_SPRITE_H
#include <stddef.h>
#include <stdint.h>
#include "jungle/blob.h"
#include "jungle/error.h"

typedef struct {
    uint16_t header_size, width, stride, count, flags;
    int16_t  hot_x, hot_y;
    uint16_t uid;
} jg_sprite_hdr;

jg_status jg_sprite_parse_header(const jg_blob *res, jg_sprite_hdr *h, jg_error *e);

/* Decode a type-1 sprite into dst (indexed pixels). On success h_out is set
   and exactly h_out->stride * h_out->count bytes are written. */
jg_status jg_sprite_decode(const jg_blob *res, uint8_t *dst, size_t dst_cap,
                          jg_sprite_hdr *h_out, jg_error *e);

#endif
