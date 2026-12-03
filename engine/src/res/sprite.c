#include "jungle/sprite.h"
#include "jungle/lzw.h"
#include "jungle/rle.h"
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }

jg_status jg_sprite_parse_header(const jg_blob *res, jg_sprite_hdr *h, jg_error *e) {
    if (res->size < 0x14) { jg_error_set(e, "sprite: header truncated"); return JG_ERR; }
    const uint8_t *b = res->data;
    h->header_size = rd16(b + 0);
    h->width       = rd16(b + 2);
    h->stride      = rd16(b + 4);
    h->count       = rd16(b + 6);
    h->flags       = rd16(b + 8);
    h->hot_x       = (int16_t)rd16(b + 10);
    h->hot_y       = (int16_t)rd16(b + 12);
    h->uid         = rd16(b + 14);
    if (h->header_size < 0x14) { jg_error_set(e, "sprite: header_size %u < 0x14", h->header_size); return JG_ERR; }
    return JG_OK;
}

static jg_status decode_scatter(const jg_blob *res, const jg_sprite_hdr *h,
                                uint8_t *dst, size_t dst_cap, size_t want,
                                jg_error *e) {
    size_t p = h->header_size, out = 0;
    bool terminated = false;
    while (p + 2 <= res->size) {
        uint16_t word = rd16(res->data + p);
        uint16_t tag = word & 0xE000;
        uint16_t len = word & 0x1FFF;
        p += 2;
        if (tag == 0xE000) { terminated = true; break; }
        if (p + len > res->size) { jg_error_set(e, "sprite: descriptor past end"); return JG_ERR; }
        const uint8_t *chunk = res->data + p;
        p += len;

        size_t produced = 0;
        if (tag == 0x0000) {                       /* plain copy */
            if (out + len > dst_cap) { jg_error_set(e, "sprite: output overflow"); return JG_ERR; }
            for (uint16_t k = 0; k < len; k++) dst[out + k] = chunk[k];
            produced = len;
        } else if (tag == 0x2000) {                /* byte-run codec */
            if (jg_runs_decode(chunk, len, dst + out, dst_cap - out, &produced, e) != JG_OK) return JG_ERR;
        } else if (tag == 0x4000 || tag == 0x6000 || tag == 0x8000) {
            if (len < 2) { jg_error_set(e, "sprite: LZW descriptor too short"); return JG_ERR; }
            uint16_t n = rd16(chunk);
            if (n != len - 2) { jg_error_set(e, "sprite: LZW sub-record len %u != %u", n, len - 2); return JG_ERR; }
            int width = (tag == 0x8000) ? 12 : 11;
            if (jg_lzw_decode(chunk + 2, n, width, dst + out, dst_cap - out, &produced, e) != JG_OK) return JG_ERR;
        } else {
            jg_error_set(e, "sprite: unsupported scatter tag %#06x", tag);
            return JG_ERR;
        }
        out += produced;
    }
    if (!terminated) { jg_error_set(e, "sprite: scatter list has no terminator"); return JG_ERR; }
    if (out != want) { jg_error_set(e, "sprite: decoded %zu bytes, wanted %zu", out, want); return JG_ERR; }
    return JG_OK;
}

static jg_status decode_rle(const jg_blob *res, const jg_sprite_hdr *h,
                            uint8_t *dst, size_t dst_cap, size_t want,
                            jg_error *e) {
    /* Offset table: `count` u16 entries, stored reversed. Entry j is the start
       offset (relative to table start) of row j, so the first count-1 rows are
       bounded by the table and the last row is terminated by its own 0x00. */
    if (h->count < 1) { jg_error_set(e, "sprite: RLE count 0"); return JG_ERR; }
    size_t rows = (size_t)h->count;
    if (want > dst_cap) { jg_error_set(e, "sprite: output overflow"); return JG_ERR; }
    size_t table = h->header_size;
    size_t tbl_bytes = (size_t)h->count * 2;
    if (table + tbl_bytes > res->size) { jg_error_set(e, "sprite: RLE table past end"); return JG_ERR; }

    for (size_t j = 0; j < rows; j++) {
        uint16_t start = rd16(res->data + table + (h->count - 1 - j) * 2);
        size_t row_off = table + start;
        size_t row_len;
        if (j + 1 < rows) {
            uint16_t end = rd16(res->data + table + (h->count - 2 - j) * 2);
            if (end < start || table + end > res->size) {
                jg_error_set(e, "sprite: RLE row bounds");
                return JG_ERR;
            }
            row_len = (size_t)(end - start);
        } else {
            /* Last row: no table end. jg_rle_decode_row stops at the row's
               0x00, so hand it whatever is left. */
            if (row_off > res->size) { jg_error_set(e, "sprite: RLE row past end"); return JG_ERR; }
            row_len = res->size - row_off;
        }
        if ((j + 1) * h->stride > want) { jg_error_set(e, "sprite: RLE overruns output"); return JG_ERR; }
        uint8_t *row_dst = dst + j * h->stride;
        if (jg_rle_decode_row(res->data + row_off, row_len,
                              h->width, row_dst, e) != JG_OK) return JG_ERR;
        /* zero the stride pad beyond width */
        for (size_t k = h->width; k < h->stride; k++) row_dst[k] = 0;
    }
    return JG_OK;
}

/* Both scatter-list backgrounds and RLE sprites are stored bottom-up
   (Windows DIB order). jg_sprite_decode normalises both to top-down display
   order by reversing the row order. */
static void flip_vertical(uint8_t *dst, size_t stride, size_t rows) {
    if (rows < 2) return;
    uint8_t *tmp = malloc(stride);
    if (!tmp) return;
    for (size_t i = 0, j = rows - 1; i < j; i++, j--) {
        uint8_t *a = dst + i * stride;
        uint8_t *b = dst + j * stride;
        memcpy(tmp, a, stride);
        memcpy(a, b, stride);
        memcpy(b, tmp, stride);
    }
    free(tmp);
}

jg_status jg_sprite_decode(const jg_blob *res, uint8_t *dst, size_t dst_cap,
                          jg_sprite_hdr *h_out, jg_error *e) {
    if (jg_sprite_parse_header(res, h_out, e) != JG_OK) return JG_ERR;
    if (h_out->flags == 0x0000) {
        size_t want = (size_t)h_out->stride * h_out->count;
        jg_status s = decode_scatter(res, h_out, dst, dst_cap, want, e);
        if (s == JG_OK) flip_vertical(dst, h_out->stride, h_out->count);
        return s;
    }
    if (h_out->flags == 0x8000) {
        size_t rows = h_out->count;
        size_t rle_want = (size_t)h_out->stride * rows;
        jg_status s = decode_rle(res, h_out, dst, dst_cap, rle_want, e);
        if (s == JG_OK) flip_vertical(dst, h_out->stride, rows);
        return s;
    }
    jg_error_set(e, "sprite: unknown flags %#06x", h_out->flags);
    return JG_ERR;
}

uint16_t jg_sprite_rows(const jg_sprite_hdr *h) {
    return h->count;
}

void jg_sprite_box(const jg_sprite_hdr *h, int32_t x, int32_t y,
                   bool flip_x, bool flip_y, int16_t rect[4]) {
    int32_t ox = flip_x ? -(int32_t)h->hot_x : (int32_t)h->hot_x;
    int32_t oy = flip_y ? -(int32_t)h->hot_y : (int32_t)h->hot_y;
    int32_t left = x + ox - ((int32_t)h->width - 1) / 2;
    int32_t top  = y + oy - ((int32_t)h->count - 1) / 2;
    rect[0] = (int16_t)left;
    rect[1] = (int16_t)top;
    rect[2] = (int16_t)(left + (int32_t)h->width);
    rect[3] = (int16_t)(top + (int32_t)h->count);
}

int16_t jg_sprite_path_step(int16_t c0, int16_t c1, int16_t c2,
                            uint16_t frame, uint16_t max) {
    if (max == 0) return c0;
    uint32_t t = ((uint32_t)frame * 1024u + (uint32_t)max / 2u) / max;
    uint32_t s = 1024u - t;
    int64_t sum = (int64_t)(t * t) * (int64_t)(c2 - c0) +
                  (int64_t)(t * s) * ((int64_t)(c1 - c0) * 4 - (int64_t)(c2 - c0));
    return (int16_t)((int32_t)(sum >> 20) + c0);
}
