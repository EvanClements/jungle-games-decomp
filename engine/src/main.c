#include "jungle/container.h"
#include "jungle/sprite.h"
#include "jungle/palette.h"
#include "jungle/platform.h"
#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: %s <container.BIN>\n", argv[0]);
        return 2;
    }
    jg_container c;
    jg_error e;
    if (jg_container_open(argv[1], &c, &e) != JG_OK) {
        fprintf(stderr, "error: %s\n", e.msg);
        return 1;
    }

    /* first type-1 resource with flags == 0x0000 */
    size_t chosen = (size_t)-1;
    jg_sprite_hdr h;
    for (size_t i = 0; i < c.index_count; i++) {
        if (c.index[i].type != 1) continue;
        jg_blob res;
        if (jg_container_resource(&c, i, &res, &e) != JG_OK) continue;
        if (jg_sprite_parse_header(&res, &h, &e) != JG_OK) continue;
        if (h.flags == 0x0000) { chosen = i; break; }
    }
    if (chosen == (size_t)-1) {
        fprintf(stderr, "error: no scatter (flags 0x0000) sprite in %s\n", argv[1]);
        jg_container_close(&c);
        return 1;
    }

    jg_blob res;
    jg_container_resource(&c, chosen, &res, &e);
    size_t want = (size_t)h.stride * h.count;
    uint8_t *pixels = malloc(want);
    if (!pixels || jg_sprite_decode(&res, pixels, want, &h, &e) != JG_OK) {
        fprintf(stderr, "error: %s\n", pixels ? e.msg : "out of memory");
        free(pixels); jg_container_close(&c);
        return 1;
    }

    jg_lut lut;
    jg_palette_build(&lut, c.palette.data, c.palette.size);

    if (!plat_init(h.width, h.count, "Jungle Games")) {
        fprintf(stderr, "error: platform init failed\n");
        free(pixels); jg_container_close(&c);
        return 1;
    }

    for (;;) {
        jg_event ev;
        bool quit = false;
        while (plat_poll(&ev)) if (ev.kind == JG_EVENT_QUIT) { quit = true; break; }
        if (quit) break;
        plat_present(pixels, h.stride, &lut);
    }

    plat_quit();
    free(pixels);
    jg_container_close(&c);
    return 0;
}
