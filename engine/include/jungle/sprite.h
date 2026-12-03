#ifndef JG_SPRITE_H
#define JG_SPRITE_H
#include <stdbool.h>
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

/* Row count of a sprite. Both codecs store the display height in header+6:
   the RLE form also uses that word as its offset-table entry count (one entry
   per row boundary plus the shared row-data start), and its LAST row has no
   table entry -- it is closed by its own 0x00. Verified over all 11,478 RLE
   sprites in the shipped containers: header_size + 2*count + table[0] is
   always the last row's start, that row always decodes to exactly `width`
   pixels, and the chunk ends with exactly one trailing 0x00. (The engine used
   to decode count-1 rows, dropping a real bottom row of every RLE sprite.) */
uint16_t jg_sprite_rows(const jg_sprite_hdr *h);

/* Destination box for a sprite placed at (x, y), from JUNGS01 1000:61DE:
       left  = x + (flip_x ? -hot_x : +hot_x) - (width - 1) / 2
       top   = y + (flip_y ? -hot_y : +hot_y) - (count - 1) / 2
       right = left + width,  bottom = top + count
   `(dim - 1) / 2` is arithmetic-shift floor division on the signed value, and
   the hot-spot sign follows the flip flag, exactly as the original's two
   branches do. The object anchor is therefore the sprite's centre, displaced
   by the hot spot -- not its top-left corner. */
void jg_sprite_box(const jg_sprite_hdr *h, int32_t x, int32_t y,
                   bool flip_x, bool flip_y, int16_t rect[4]);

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
