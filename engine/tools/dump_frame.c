/* jg_dump_frame — render one scene to a raw indexed frame for the
   side-by-side oracle harness (tools/compare_frames.py).

   Usage:
     jg_dump_frame <scene.BIN> [--out FILE] [--ticks N] [--tick-ms MS]
                   [--mouse X,Y] [--w W] [--h H]

   Writes W*H palette indices (one byte per pixel, row-major, pitch = W).
   Diagnostics go to stderr; the frame goes to --out or stdout.

   The tick loop mirrors engine/src/main.c: tick + animate at increasing
   timestamps, then a full render. No SDL, so the harness runs headless. */

#include "jungle/scene.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int parse_int(const char *s, long *out) {
    char *end = NULL;
    long v = strtol(s, &end, 0);
    if (!end || *end || end == s) return 0;
    *out = v;
    return 1;
}

/* "X,Y" -> two ints. Avoids sscanf, which MSVC flags as unsafe (C4996). */
static int parse_pair(const char *s, int *a, int *b) {
    char *end = NULL;
    long x = strtol(s, &end, 0);
    if (!end || end == s || *end != ',') return 0;
    const char *rest = end + 1;
    long y = strtol(rest, &end, 0);
    if (!end || *end || end == rest) return 0;
    *a = (int)x;
    *b = (int)y;
    return 1;
}

static void usage(const char *argv0) {
    fprintf(stderr,
        "usage: %s <scene.BIN> [--out FILE] [--ticks N] [--tick-ms MS]\n"
        "       [--mouse X,Y] [--w W] [--h H]\n", argv0);
}

int main(int argc, char **argv) {
    const char *path = NULL;
    const char *out = NULL;
    long ticks = 0, tick_ms = 16, w = 640, h = 480;
    int mouse_set = 0, mouse_x = 0, mouse_y = 0;

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        const char *val = NULL;
        if (!strncmp(a, "--", 2)) {
            const char *eq = strchr(a, '=');
            if (eq) val = eq + 1;
        }
        if (!strcmp(a, "--help") || !strcmp(a, "-h")) { usage(argv[0]); return 0; }
        else if (a[0] != '-') { path = a; continue; }
        else if (!strncmp(a, "--out", 5)) {
            if (val) out = val;
            else if (i + 1 < argc) out = argv[++i];
            else { usage(argv[0]); return 2; }
        } else if (!strncmp(a, "--tick-ms", 9)) {
            const char *v = val ? val : (i + 1 < argc ? argv[++i] : NULL);
            if (!v || !parse_int(v, &tick_ms)) { usage(argv[0]); return 2; }
        } else if (!strncmp(a, "--ticks", 7)) {
            const char *v = val ? val : (i + 1 < argc ? argv[++i] : NULL);
            if (!v || !parse_int(v, &ticks)) { usage(argv[0]); return 2; }
        } else if (!strncmp(a, "--mouse", 7)) {
            const char *v = val ? val : (i + 1 < argc ? argv[++i] : NULL);
            if (!v || !parse_pair(v, &mouse_x, &mouse_y)) {
                usage(argv[0]); return 2;
            }
            mouse_set = 1;
        } else if (!strncmp(a, "--w", 3)) {
            const char *v = val ? val : (i + 1 < argc ? argv[++i] : NULL);
            if (!v || !parse_int(v, &w)) { usage(argv[0]); return 2; }
        } else if (!strncmp(a, "--h", 3)) {
            const char *v = val ? val : (i + 1 < argc ? argv[++i] : NULL);
            if (!v || !parse_int(v, &h)) { usage(argv[0]); return 2; }
        } else {
            usage(argv[0]);
            return 2;
        }
    }
    if (!path) { usage(argv[0]); return 2; }
    if (w <= 0 || h <= 0 || w > 8192 || h > 8192) {
        fprintf(stderr, "error: bad frame size %ldx%ld\n", w, h);
        return 2;
    }

    jg_error e;
    jg_scene *s = jg_scene_open(path, &e);
    if (!s) { fprintf(stderr, "error: %s\n", e.msg); return 1; }
    if (jg_scene_run_main(s, NULL, &e) != JG_OK) {
        fprintf(stderr, "error: %s\n", e.msg);
        jg_scene_close(s);
        return 1;
    }

    if (mouse_set) jg_scene_set_mouse(s, (int16_t)mouse_x, (int16_t)mouse_y);

    for (long i = 0; i < ticks; i++) {
        uint32_t now = (uint32_t)((i + 1) * tick_ms);
        jg_scene_tick(s, now);
        jg_scene_animate(s, now);
    }

    size_t n = (size_t)w * (size_t)h;
    uint8_t *frame = calloc(n, 1);
    if (!frame) { jg_scene_close(s); return 1; }

    size_t drawn = jg_scene_render(s, frame, (int)w, (int)h, (int)w);

    size_t nonblack = 0;
    for (size_t i = 0; i < n; i++) if (frame[i]) nonblack++;

    fprintf(stderr,
            "objects=%zu drawn=%zu ticks=%ld nonblack=%zu/%zu (%.2f%%)\n",
            jg_runtime_object_count(jg_scene_runtime(s)), drawn, ticks,
            nonblack, n, 100.0 * (double)nonblack / (double)n);

    FILE *f = out ? fopen(out, "wb") : stdout;
    if (!f) { fprintf(stderr, "error: cannot open %s\n", out); free(frame); jg_scene_close(s); return 1; }
    if (fwrite(frame, 1, n, f) != n) {
        fprintf(stderr, "error: short write\n");
        if (out) fclose(f);
        free(frame); jg_scene_close(s);
        return 1;
    }
    if (out && fclose(f) != 0) {
        fprintf(stderr, "error: close failed\n");
        free(frame); jg_scene_close(s);
        return 1;
    }

    free(frame);
    jg_scene_close(s);
    return 0;
}
