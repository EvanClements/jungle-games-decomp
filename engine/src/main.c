#include "jungle/scene.h"
#include "jungle/palette.h"
#include "jungle/platform.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Audio: the scene's mixer produces 22050 Hz mono 16-bit PCM and the platform
   sink only plays it. Keep about 100 ms queued so a slow frame cannot starve
   the device, in bounded chunks so one iteration never mixes a huge block. */
#define AUDIO_TARGET_BYTES ((size_t)JG_MIX_RATE / 10 * sizeof(int16_t))
#define AUDIO_CHUNK_FRAMES 1024

static void audio_pump(jg_scene *s) {
    size_t queued = plat_audio_queued();
    if (queued >= AUDIO_TARGET_BYTES) return;
    size_t frames = (AUDIO_TARGET_BYTES - queued) / sizeof(int16_t);
    if (frames > AUDIO_CHUNK_FRAMES) frames = AUDIO_CHUNK_FRAMES;
    int16_t buf[AUDIO_CHUNK_FRAMES];
    size_t got = jg_scene_audio_mix(s, buf, frames);
    if (got) plat_audio_play(buf, got * sizeof(int16_t));
}

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: %s <scene.BIN>\n", argv[0]);
        return 2;
    }

    jg_error e;
    jg_scene *s = jg_scene_open(argv[1], &e);
    if (!s) { fprintf(stderr, "error: %s\n", e.msg); return 1; }
    /* JUNGLE_ASSETS=DIR plays from the converted asset set (jungle/assets.h)
       instead of the container's sprites, the same selection jg_dump_frame
       exposes as --assets. */
    jg_assets *assets = NULL;
    const char *assets_dir = getenv("JUNGLE_ASSETS");
    if (assets_dir && *assets_dir) {
        assets = jg_assets_open(assets_dir, &e);
        if (!assets) {
            fprintf(stderr, "error: %s\n", e.msg);
            jg_scene_close(s);
            return 1;
        }
        jg_scene_attach_assets(s, assets, &e);
    }
    /* The viewport must be known before the main script: tag-0x04 region
       rects arrive in world coordinates and are shifted at registration. */
    jg_scene_set_viewport(s, 640, 480);
    if (jg_scene_run_main(s, NULL, &e) != JG_OK) {
        fprintf(stderr, "error: %s\n", e.msg);
        jg_scene_close(s);
        return 1;
    }
    jg_scene_focus(s);   /* WM_ACTIVATEAPP: starts the registered idle script */

    /* The scene draws its own background object (a scatter sprite bound via
       tag 0x3B), so the player composites onto a transparent frame rather
       than a separately-decoded backdrop. VGA 640x480 is the game's native
       mode. */
    int w = 640, h = 480, pitch = w;
    uint8_t *frame = calloc((size_t)w * h, 1);
    if (!frame) { jg_scene_close(s); return 1; }

    /* The palette to render with: the manifest's copy when converted assets are
       attached (jungle/scene.h), else the container's slot 6. */
    jg_lut lut;
    const jg_blob *pal = jg_scene_palette(s);
    jg_palette_build(&lut, pal->data, pal->size);

    if (!plat_init(w, h, "Timon & Pumbaa's Jungle Games")) {
        fprintf(stderr, "error: platform init failed\n");
        free(frame);
        jg_scene_close(s);
        return 1;
    }
    bool audio_on = plat_audio_init();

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
            if (ev.kind == JG_EVENT_MOUSE_BUTTON) {
                /* Buttons also feed the GetKeyState keys 1/2/4 the original
                   uses (WM_*BUTTON* -> FUN_1008_2b04 only for the click). */
                jg_runtime_set_key(jg_scene_runtime(s),
                                   (uint16_t)ev.button, ev.pressed);
                jg_scene_mouse_button(s, ev.x, ev.y, ev.button, ev.pressed);
            }
        }
        if (quit) break;
        if (audio_on) audio_pump(s);
        jg_scene_tick(s, plat_ticks_ms());
        jg_scene_animate(s, plat_ticks_ms());
        /* The scripts' scene request (tag 0x4E -> res32(index)): the menu's
           exit names the minigame container. The swap closes this scene and
           opens the next one, so refresh the palette LUT afterwards -- each
           container carries its own palette. Assets are per container, so the
           converted set no longer applies after a switch. */
        if (jg_scene_pending_scene(s)) {
            jg_error se;
            memset(&se, 0, sizeof se);
            jg_scene *next = jg_scene_follow_link(s, NULL, &se);
            if (next) {
                s = next;
                const jg_blob *pal = jg_scene_palette(s);
                jg_palette_build(&lut, pal->data, pal->size);
            } else {
                fprintf(stderr, "scene switch failed: %s\n", se.msg);
            }
        }
        memset(frame, 0, (size_t)w * h);
        jg_scene_render(s, frame, w, h, pitch);
        plat_present(frame, pitch, &lut);
    }

    plat_quit();
    free(frame);
    jg_scene_close(s);
    jg_assets_close(assets);
    return 0;
}
