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

/* Type-5 path interpolation (port of JUNGS01 FUN_1000_1754). Given a start
   c0, control c1, and end c2 coordinate, plus the current frame and max
   frame, return the smooth-path coordinate at that frame. Fixed-point
   identical to the original: t = (frame*1024 + max/2)/max (0..1024),
   c = (t^2*(c2-c0) + t*(1024-t)*((c1-c0)*4 - (c2-c0))) >> 20 + c0. */
int16_t jg_sprite_path_step(int16_t c0, int16_t c1, int16_t c2,
                            uint16_t frame, uint16_t max);

#endif
