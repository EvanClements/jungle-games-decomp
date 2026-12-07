/* Expand a KWAJ-compressed file, for the oracle's driver sets.
 *
 * Windows for Workgroups 3.11 ships its display drivers compressed with the
 * "KWAJ" container (magic at offset 0, LZH payload), not with the older SZDD
 * ("SZ") form that MS-DOS EXPAND handles, and 7-Zip cannot open it. The
 * oracle needs the expanded files:
 *
 *     SVGA256.DR_  -> SVGA256.DRV     (disk 1)
 *     VDDSVGA.38_  -> VDDSVGA.386     (disk 2)
 *     VGADIB.3G_   -> VGADIB.3GR      (disk 2)
 *     VGALOGO.LG_  -> VGALOGO.LGO     (disk 2)
 *     VGALOGO.RL_  -> VGALOGO.RLE     (disk 2)
 *
 * This is the smallest reproducible way to do it on a Linux host: libmspack's
 * KWAJ decompressor with a 15-line main. It is a one-time preparation step for
 * ~/.cache/jungle-oracle; the expanded driver never enters the repository
 * (Microsoft content), only this recipe and the measurements do.
 *
 *     gcc -O2 -o /tmp/kwaj_expand tools/kwaj_expand.c -lmspack
 *     /tmp/kwaj_expand SVGA256.DR_ SVGA256.DRV
 *
 * Debian/Arch package: libmspack / libmspack-dev (headers: <mspack.h>).
 */
#include <mspack.h>
#include <stdio.h>

int main(int argc, char **argv)
{
    if (argc != 3) {
        fprintf(stderr, "usage: %s compressed expanded\n", argv[0]);
        return 2;
    }
    struct mskwaj_decompressor *d = mspack_create_kwaj_decompressor(NULL);
    if (!d) {
        fprintf(stderr, "libmspack: cannot create a KWAJ decompressor\n");
        return 1;
    }
    int r = d->decompress(d, argv[1], argv[2]);
    mspack_destroy_kwaj_decompressor(d);
    if (r != MSPACK_ERR_OK) {
        /* 2 = no such file, 3 = bad signature, 7 = data format, ... */
        fprintf(stderr, "%s: libmspack error %d\n", argv[1], r);
        return 1;
    }
    return 0;
}
