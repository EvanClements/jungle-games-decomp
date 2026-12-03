#include "jungle/scene.h"
#include "jungle/palette.h"
#include "jungle/platform.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void audio_cb(void *ctx, const int16_t *pcm, size_t bytes) {
    (void)ctx;
    plat_audio_play(pcm, bytes);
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

    /* The scene draws its own background object (a scatter sprite bound via
       tag 0x3B), so the player composites onto a transparent frame rather
       than a separately-decoded backdrop. VGA 640x480 is the game's native
       mode. */
    int w = 640, h = 480, pitch = w;
    uint8_t *frame = calloc((size_t)w * h, 1);
    if (!frame) { jg_scene_close(s); return 1; }

    jg_lut lut;
    jg_palette_build(&lut, jg_scene_container(s)->palette.data,
                     jg_scene_container(s)->palette.size);

    if (!plat_init(w, h, "Timon & Pumbaa's Jungle Games")) {
        fprintf(stderr, "error: platform init failed\n");
        free(frame);
        jg_scene_close(s);
        return 1;
    }
    jg_scene_set_viewport(s, w, h);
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
            if (ev.kind == JG_EVENT_MOUSE)
                jg_scene_set_mouse(s, ev.x, ev.y);
        }
        if (quit) break;
        jg_scene_tick(s, plat_ticks_ms());
        jg_scene_animate(s, plat_ticks_ms());
        memset(frame, 0, (size_t)w * h);
        jg_scene_render(s, frame, w, h, pitch);
        plat_present(frame, pitch, &lut);
    }

    plat_quit();
    free(frame);
    jg_scene_close(s);
    return 0;
}
