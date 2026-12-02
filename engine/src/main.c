#include "jungle/scene.h"
#include "jungle/sprite.h"
#include "jungle/palette.h"
#include "jungle/platform.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void audio_cb(void *ctx, const int16_t *pcm, size_t bytes) {
    (void)ctx;
    plat_audio_play(pcm, bytes);
}

/* Find the first flags==0x0000 (scatter) sprite: that is the scene backdrop. */
static int find_background(jg_scene *s, size_t *index_out, jg_sprite_hdr *h) {
    jg_container *c = jg_scene_container(s);
    jg_error e;
    for (size_t i = 0; i < c->index_count; i++) {
        if (c->index[i].type != 1) continue;
        jg_blob res;
        if (jg_container_resource(c, i, &res, &e) != JG_OK) continue;
        if (jg_sprite_parse_header(&res, h, &e) != JG_OK) continue;
        if (h->flags == 0x0000) { *index_out = i; return 1; }
    }
    return 0;
}

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: %s <scene.BIN>\n", argv[0]);
        return 2;
    }

    jg_error e;
    jg_scene *s = jg_scene_open(argv[1], &e);
    if (!s) { fprintf(stderr, "error: %s\n", e.msg); return 1; }
    if (jg_scene_run_main(s, NULL, &e) != JG_OK) {
        fprintf(stderr, "error: %s\n", e.msg);
        jg_scene_close(s);
        return 1;
    }

    int w = 640, h = 480, pitch = w;
    uint8_t *backdrop = NULL;
    uint8_t *frame = NULL;
    jg_sprite_hdr bg;

    /* Decode the scatter backdrop when the scene has one. */
    size_t bg_index;
    if (find_background(s, &bg_index, &bg)) {
        jg_blob res;
        jg_container_resource(jg_scene_container(s), bg_index, &res, &e);
        size_t want = (size_t)bg.stride * bg.count;
        backdrop = malloc(want);
        if (!backdrop || jg_sprite_decode(&res, backdrop, want, &bg, &e) != JG_OK) {
            fprintf(stderr, "error: %s\n", backdrop ? e.msg : "out of memory");
            free(backdrop);
            jg_scene_close(s);
            return 1;
        }
        w = bg.width;
        h = bg.count;
        pitch = bg.stride;
    }

    frame = malloc((size_t)pitch * h);
    if (!frame) { free(backdrop); jg_scene_close(s); return 1; }
    if (backdrop) memcpy(frame, backdrop, (size_t)pitch * h);
    else          memset(frame, 0, (size_t)pitch * h);

    jg_lut lut;
    jg_palette_build(&lut, jg_scene_container(s)->palette.data,
                     jg_scene_container(s)->palette.size);

    if (!plat_init(w, h, "Timon & Pumbaa's Jungle Games")) {
        fprintf(stderr, "error: platform init failed\n");
        free(frame);
        free(backdrop);
        jg_scene_close(s);
        return 1;
    }
    if (plat_audio_init())
        jg_scene_set_audio_play(s, audio_cb, NULL);

    for (;;) {
        jg_event ev;
        bool quit = false;
        while (plat_poll(&ev)) {
            if (ev.kind == JG_EVENT_QUIT) { quit = true; break; }
            if (ev.kind == JG_EVENT_KEY) {
                jg_runtime_set_key(jg_scene_runtime(s), ev.key, ev.pressed);
                jg_scene_dispatch_key(s, ev.key, ev.pressed);
            }
        }
        if (quit) break;
        jg_scene_tick(s, plat_ticks_ms());
        jg_scene_animate(s, plat_ticks_ms());
        /* Dirty-rect redraw: erase changed rects from the backdrop, then
           redraw only the affected objects. */
        if (backdrop)
            jg_scene_render_dirty(s, frame, w, h, pitch, backdrop);
        else
            jg_scene_render(s, frame, w, h, pitch);
        plat_present(frame, pitch, &lut);
    }

    plat_quit();
    free(frame);
    free(backdrop);
    jg_scene_close(s);
    return 0;
}
