#include "jungle/palette.h"
#include "test_util.h"

int main(void) {
    /* three entries: red, green, blue (4th byte unused) */
    uint8_t pal[] = { 0xFF,0x00,0x00,0x00,  0x00,0xFF,0x00,0x00,  0x00,0x00,0xFF,0x00 };
    jg_lut lut;
    jg_palette_build(&lut, pal, sizeof pal);   /* 3 entries */

    CHECK(lut.argb[0] == 0x00000000u);          /* index 0 transparent */
    for (int v = 1; v <= 9; v++)
        CHECK(lut.argb[v] == 0x00000000u);      /* system range unused */

    CHECK(lut.argb[10] == 0xFFFF0000u);         /* entry 0 -> red, opaque */
    CHECK(lut.argb[11] == 0xFF00FF00u);         /* entry 1 -> green */
    CHECK(lut.argb[12] == 0xFF0000FFu);         /* entry 2 -> blue */

    CHECK(lut.argb[13] == 0x00000000u);         /* past palette -> transparent */
    CHECK(lut.argb[255] == 0x00000000u);        /* far out of range */
    return 0;
}
