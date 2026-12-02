#include "jungle/sprite.h"
#include "jungle/lzw.h"
#include "lzw_encode.h"
#include "test_util.h"
#include <string.h>

/* Build a 20-byte header + a single 0x6000 LZW scatter descriptor whose
   payload decodes to width*count bytes, then a 0xE000 terminator. */
int main(void) {
    const uint16_t w = 4, stride = 4, count = 3;   /* 12 bytes expected */
    uint8_t raw[12];
    for (int i = 0; i < 12; i++) raw[i] = (uint8_t)(10 + i);   /* valid pixels */

    uint8_t body[256];
    size_t blen = jg_lzw_encode(raw, sizeof raw, 11, body, sizeof body);
    CHECK(blen > 0);

    uint8_t res[512];
    memset(res, 0, sizeof res);
    /* header: header_size=0x14, width, stride, count, flags=0, hot=0, uid, zero */
    res[0] = 0x14; res[1] = 0x00;
    res[2] = (uint8_t)w;      res[3] = 0;
    res[4] = (uint8_t)stride; res[5] = 0;
    res[6] = (uint8_t)count;  res[7] = 0;
    res[8] = 0x00; res[9] = 0x00;                 /* flags = 0x0000 */
    res[14] = 0x21; res[15] = 0x43;               /* uid = 0x4321 */
    size_t p = 0x14;
    /* descriptor: tag 0x6000 | len, len = blen + 2 (the {u16 n} sub-record) */
    uint16_t len = (uint16_t)(blen + 2);
    uint16_t word = (uint16_t)(0x6000 | len);
    res[p++] = (uint8_t)word;      res[p++] = (uint8_t)(word >> 8);
    res[p++] = (uint8_t)blen;      res[p++] = (uint8_t)(blen >> 8);   /* n */
    memcpy(res + p, body, blen); p += blen;
    res[p++] = 0x00; res[p++] = 0xE0;             /* 0xE000 terminator */

    jg_blob b = { res, p };
    jg_sprite_hdr h;
    uint8_t out[64];
    jg_error e;
    CHECK(jg_sprite_decode(&b, out, sizeof out, &h, &e) == JG_OK);
    CHECK(h.width == w && h.count == count && h.flags == 0x0000);
    CHECK(h.uid == 0x4321);
    /* scatter backgrounds are stored bottom-up; jg_sprite_decode flips them
       to top-down, so the 3 rows (4 px each) arrive reversed. */
    {
        uint8_t expect[12] = { 18,19,20,21, 14,15,16,17, 10,11,12,13 };
        CHECK(memcmp(out, expect, 12) == 0);
    }

    /* strict size: corrupt count so expected != produced -> error */
    res[6] = 0x04;                                 /* now expects 16 bytes */
    CHECK(jg_sprite_decode(&b, out, sizeof out, &h, &e) == JG_ERR);
    res[6] = (uint8_t)count;

    /* no terminator: truncate before 0xE000 -> error */
    jg_blob b2 = { res, p - 2 };
    CHECK(jg_sprite_decode(&b2, out, sizeof out, &h, &e) == JG_ERR);

    /* type-5 path interpolation (FUN_1000_1754): endpoints + midpoint */
    CHECK(jg_sprite_path_step(0, 0, 100, 0, 10) == 0);    /* frame 0 -> start */
    CHECK(jg_sprite_path_step(0, 0, 100, 10, 10) == 100);  /* frame max -> end */
    CHECK(jg_sprite_path_step(0, 50, 100, 5, 10) == 50);   /* symmetric midpoint */
    /* monotone from start toward end with control at the midpoint */
    int16_t prev = jg_sprite_path_step(0, 50, 100, 1, 10);
    for (uint16_t f = 2; f <= 10; f++) {
        int16_t cur = jg_sprite_path_step(0, 50, 100, f, 10);
        CHECK(cur >= prev);
        prev = cur;
    }
    return 0;
}
