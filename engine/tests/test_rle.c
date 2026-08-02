#include "jungle/rle.h"
#include "test_util.h"
#include <string.h>

int main(void) {
    uint8_t row[32];
    jg_error e;

    /* run of 4 x 0x11, then literal "AB" via 0x80..0xFE form (0xFD -> 2). */
    const uint8_t a[] = { 0x04, 0x11, 0xFD, 0x41, 0x42, 0x00 };
    CHECK(jg_rle_decode_row(a, sizeof a, 8, row, &e) == JG_OK);
    CHECK(memcmp(row, "\x11\x11\x11\x11" "AB", 6) == 0);
    CHECK(row[6] == 0 && row[7] == 0);      /* zero pad to width */

    /* 0xFF NN literal form: NN=3 bytes including a transparent pixel 0. */
    const uint8_t b[] = { 0xFF, 0x03, 0x09, 0x00, 0x0A, 0x00 };
    CHECK(jg_rle_decode_row(b, sizeof b, 5, row, &e) == JG_OK);
    CHECK(row[0] == 0x09 && row[1] == 0x00 && row[2] == 0x0A);
    CHECK(row[3] == 0 && row[4] == 0);

    /* end-of-row byte stops decoding immediately. */
    const uint8_t c[] = { 0x00, 0x99 };     /* 0x99 must be ignored */
    CHECK(jg_rle_decode_row(c, sizeof c, 3, row, &e) == JG_OK);
    CHECK(row[0] == 0 && row[1] == 0 && row[2] == 0);

    /* overflow: a run wider than width must fail. */
    const uint8_t d[] = { 0x10, 0x22 };     /* 16 copies into width 4 */
    CHECK(jg_rle_decode_row(d, sizeof d, 4, row, &e) == JG_ERR);

    /* truncated: run opcode with no data byte. */
    const uint8_t t[] = { 0x03 };
    CHECK(jg_rle_decode_row(t, sizeof t, 4, row, &e) == JG_ERR);
    return 0;
}
