#include "jungle/lzw.h"
#include "test_util.h"
#include <string.h>

int main(void) {
    /* fill run: c=3, byte=0x41 -> "AAA"; literal: c=202 -> 2 bytes "BC" */
    const uint8_t in[] = { 3, 0x41, 202, 0x42, 0x43 };
    uint8_t out[16];
    size_t olen = 0;
    jg_error e;
    CHECK(jg_runs_decode(in, sizeof in, out, sizeof out, &olen, &e) == JG_OK);
    CHECK(olen == 5);
    CHECK(memcmp(out, "AAABC", 5) == 0);

    /* c==0, v=-2 -> literal run of 2; then c==0, v=+4 -> fill 4 of 0x5A */
    const uint8_t in2[] = { 0, 0xFE, 0xFF, 0x58, 0x59, 0, 0x04, 0x00, 0x5A };
    /* v=-2 is 0xFFFE little-endian; v=+4 is 0x0004 */
    size_t olen2 = 0;
    CHECK(jg_runs_decode(in2, sizeof in2, out, sizeof out, &olen2, &e) == JG_OK);
    CHECK(olen2 == 6);
    CHECK(memcmp(out, "XY", 2) == 0);
    CHECK(out[2] == 0x5A && out[5] == 0x5A);

    /* overflow refusal */
    const uint8_t big[] = { 200, 0x2A };  /* fill 200 bytes */
    uint8_t small[8];
    size_t o3 = 0;
    CHECK(jg_runs_decode(big, sizeof big, small, sizeof small, &o3, &e) == JG_ERR);

    /* truncated: fill opcode with no data byte */
    const uint8_t trunc[] = { 5 };
    size_t o4 = 0;
    CHECK(jg_runs_decode(trunc, sizeof trunc, out, sizeof out, &o4, &e) == JG_ERR);
    return 0;
}
