#include "jungle/blit.h"
#include "test_util.h"
#include <string.h>

static int test_fill(void) {
    uint8_t d[4 * 4];
    memset(d, 0xAA, sizeof d);
    jg_blit_fill(d, 4, 4, 4, 1, 1, 2, 2, 7);
    CHECK(d[0] == 0xAA && d[3] == 0xAA);       /* corners untouched */
    CHECK(d[1 * 4 + 1] == 7);                  /* filled */
    CHECK(d[2 * 4 + 2] == 7);
    CHECK(d[3 * 4 + 3] == 0xAA);               /* outside */
    /* clipping: fill extends past the right/bottom edge */
    memset(d, 0, sizeof d);
    jg_blit_fill(d, 4, 4, 4, 3, 3, 5, 5, 1);
    CHECK(d[3 * 4 + 3] == 1);
    CHECK(d[3 * 4 + 2] == 0);
    return 0;
}

static int test_indexed(void) {
    uint8_t d[4 * 4];
    memset(d, 0, sizeof d);
    /* 2x2 source with a transparent (0) pixel */
    uint8_t s[2 * 2] = { 1, 2, 0, 4 };
    jg_blit_indexed(d, 4, 4, 4, 1, 1, s, 2, 2, 2, false);
    CHECK(d[1 * 4 + 1] == 1);
    CHECK(d[1 * 4 + 2] == 2);
    CHECK(d[2 * 4 + 1] == 0);                  /* transparent skipped */
    CHECK(d[2 * 4 + 2] == 4);

    /* mirror: horizontal flip */
    memset(d, 0, sizeof d);
    jg_blit_indexed(d, 4, 4, 4, 0, 0, s, 2, 2, 2, true);
    CHECK(d[0] == 2 && d[1] == 1);             /* row 0 flipped */
    CHECK(d[4] == 4 && d[5] == 0);             /* row 1 flipped, key skipped */
    return 0;
}

static int test_masked(void) {
    uint8_t d[1 * 3] = { 9, 0, 9 };
    uint8_t s[1 * 3] = { 1, 2, 3 };
    jg_blit_indexed_masked(d, 3, 1, 3, 0, 0, s, 3, 3, 1, false);
    CHECK(d[0] == 1);                          /* overwrote non-zero dst */
    CHECK(d[1] == 0);                          /* dst was 0 -> gated */
    CHECK(d[2] == 3);
    return 0;
}

int main(void) {
    if (test_fill()) return 1;
    if (test_indexed()) return 1;
    if (test_masked()) return 1;
    printf("blit: fill + indexed + masked ok\n");
    return 0;
}
