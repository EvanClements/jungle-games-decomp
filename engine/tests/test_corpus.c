#include "jungle/container.h"
#include "jungle/sprite.h"
#include "test_util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Decode every flags==0x0000 sprite in one container and check the size gate.
   Reads JUNGLE_DATA (a directory) and tries JUNGMAIN.BIN inside it.
   Exit 77 => ctest SKIP when JUNGLE_DATA is unset. */
int main(void) {
    const char *dir = getenv("JUNGLE_DATA");
    if (!dir || !dir[0]) { fprintf(stderr, "JUNGLE_DATA unset; skipping\n"); return 77; }

    char path[1024];
    snprintf(path, sizeof path, "%s/JUNGMAIN.BIN", dir);

    jg_container c;
    jg_error e;
    if (jg_container_open(path, &c, &e) != JG_OK) {
        fprintf(stderr, "open %s failed: %s\n", path, e.msg);
        return 1;
    }

    static uint8_t out[1024 * 1024];   /* 800*600 fits */
    int decoded = 0;
    for (size_t i = 0; i < c.index_count; i++) {
        if (c.index[i].type != 1) continue;
        jg_blob res;
        if (jg_container_resource(&c, i, &res, &e) != JG_OK) continue;
        jg_sprite_hdr h;
        if (jg_sprite_parse_header(&res, &h, &e) != JG_OK) continue;
        if (h.flags != 0x0000) continue;
        if (jg_sprite_decode(&res, out, sizeof out, &h, &e) != JG_OK) {
            fprintf(stderr, "res %zu decode failed: %s\n", i, e.msg);
            jg_container_close(&c);
            return 1;
        }
        decoded++;
    }
    jg_container_close(&c);
    CHECK(decoded >= 1);              /* JUNGMAIN has two scatter backgrounds */
    printf("decoded %d scatter backgrounds\n", decoded);
    return 0;
}
