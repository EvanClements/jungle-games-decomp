#include "jungle/stream.h"
#include "test_util.h"
#include <stdio.h>
#include <string.h>

/* Build a record: tag (u16 LE) then payload bytes. */
static size_t put16(uint8_t *p, uint16_t v) { p[0] = v & 0xFF; p[1] = v >> 8; return 2; }

static int test_record_size(void) {
    uint8_t b[64];
    uint16_t tag = 0, sz = 0;
    jg_error e;

    /* Fixed table: tag 0x05 -> 8 bytes. */
    memset(b, 0, sizeof b); put16(b, 0x05);
    CHECK(jg_record_size(b, sizeof b, 0, &tag, &sz, &e) == JG_OK);
    CHECK(tag == 0x05 && sz == 8);

    /* Fixed table: tag 0x2C (END) -> 2. */
    memset(b, 0, sizeof b); put16(b, 0x2C);
    CHECK(jg_record_size(b, sizeof b, 0, &tag, &sz, &e) == JG_OK && sz == 2);

    /* Variable: tag 0x01 -> (b[5] + 3) * 2. b[5] = 4 -> 14. */
    memset(b, 0, sizeof b); put16(b, 0x01); b[5] = 4;
    CHECK(jg_record_size(b, sizeof b, 0, &tag, &sz, &e) == JG_OK && sz == 14);

    /* Variable: tag 0x4C -> u16 @ +2. */
    memset(b, 0, sizeof b); put16(b, 0x4C); put16(b + 2, 12);
    CHECK(jg_record_size(b, sizeof b, 0, &tag, &sz, &e) == JG_OK && sz == 12);

    /* Variable: tag 0x4D -> u16 @ +4. */
    memset(b, 0, sizeof b); put16(b, 0x4D); put16(b + 4, 20);
    CHECK(jg_record_size(b, sizeof b, 0, &tag, &sz, &e) == JG_OK && sz == 20);

    /* Variable: tag 0x4E -> u16 @ +6. */
    memset(b, 0, sizeof b); put16(b, 0x4E); put16(b + 6, 30);
    CHECK(jg_record_size(b, sizeof b, 0, &tag, &sz, &e) == JG_OK && sz == 30);

    /* Variable: tag 0x59 -> u16 @ +2. */
    memset(b, 0, sizeof b); put16(b, 0x59); put16(b + 2, 10);
    CHECK(jg_record_size(b, sizeof b, 0, &tag, &sz, &e) == JG_OK && sz == 10);

    /* Variable: tag 0x26 (if-compare) -> total u16 @ +2. */
    memset(b, 0, sizeof b); put16(b, 0x26); put16(b + 2, 10);
    CHECK(jg_record_size(b, sizeof b, 0, &tag, &sz, &e) == JG_OK && sz == 10);

    /* Variable: tag 0x2B (switch) -> total u16 @ +6. */
    memset(b, 0, sizeof b); put16(b, 0x2B); put16(b + 6, 40);
    CHECK(jg_record_size(b, sizeof b, 0, &tag, &sz, &e) == JG_OK && sz == 40);

    /* Unknown tag (not in the table) -> JG_ERR. */
    memset(b, 0, sizeof b); put16(b, 0x7000);
    CHECK(jg_record_size(b, sizeof b, 0, &tag, &sz, &e) == JG_ERR);

    /* Out of bounds (pos past end) -> JG_ERR. */
    CHECK(jg_record_size(b, 1, 0, &tag, &sz, &e) == JG_ERR);

    /* Variable: tag 0x4F (if-variant) -> u16 @ +4. */
    memset(b, 0, sizeof b); put16(b, 0x4F); put16(b + 4, 16);
    CHECK(jg_record_size(b, sizeof b, 0, &tag, &sz, &e) == JG_OK && sz == 16);

    /* Declared size larger than the buffer -> JG_ERR (overrun path). */
    memset(b, 0, sizeof b); put16(b, 0x4C); put16(b + 2, 9999);
    CHECK(jg_record_size(b, sizeof b, 0, &tag, &sz, &e) == JG_ERR);

    return 0;
}

int main(void) {
    if (test_record_size()) return 1;
    printf("stream: record_size ok\n");
    return 0;
}
