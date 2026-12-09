/* jg_dump_frame — render one scene to a raw indexed frame for the
   side-by-side oracle harness (tools/compare_frames.py).

   Usage:
     jg_dump_frame <scene.BIN> [--out FILE] [--ticks N] [--tick-ms MS]
                   [--assets DIR] [--mouse X,Y] [--click X,Y[:TICK]]...
                   [--follow] [--w W] [--h H] [--objects]
                   [--per-object] [--origin X,Y] [--only N] [--no-viewport]

   Writes W*H palette indices (one byte per pixel, row-major, pitch = W).
   Diagnostics go to stderr; the frame goes to --out or stdout. --objects
   prints the rendered object table (anchor, sprite box, visibility) to
   stderr after the render, for layout work against the oracle. --origin
   shifts every object anchor before rendering (world-origin experiments);
   --only N renders one object alone. The centred 7L world origin is applied
   from --w/--h by default (as the player does); --no-viewport disables it.
   --assets DIR reads type-1 sprites from the manifest + PNGs that
   `tools/assets7l.py export` wrote into DIR (jungle/assets.h); the frame must
   come out byte-identical, which is what tests/assets_gate.py checks.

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
        "       [--assets DIR] [--mouse X,Y] [--click X,Y[:TICK]]... [--follow]\n"
        "       [--w W] [--h H] [--objects]\n"
        "       [--per-object] [--origin X,Y] [--only N] [--no-viewport]\n"
        "       [--residency]   report the sprite-residency ledger\n"
        "       [--script N]...   run script N after the main stream + focus\n"
       "       [--refuse-create N]  model the device's one refused load of\n"
       "                          type-15 resource N (create_gate.md 7; 109 =\n"
       "                          the BUGD card paper)\n",
        argv0);
}

static void dump_objects(jg_scene *s) {
    jg_runtime *rt = jg_scene_runtime(s);
    const jg_object *o = jg_runtime_objects(rt);
    size_t n = jg_runtime_object_count(rt);
    fprintf(stderr,
            "# obj uid    handle res type  x     y    vis hid  grp beh  parts"
            "  frame box(l,t,r,b)\n");
    for (size_t i = 0; i < n; i++) {
        char parts[32] = "-";
        if (o[i].part_count) {
            size_t k = 0;
            for (uint8_t p = 0; p < o[i].part_count && k + 8 < sizeof parts; p++)
                k += (size_t)snprintf(parts + k, sizeof parts - k, "%s%u",
                                      p ? "," : "", o[i].part_sprite[p]);
        }
        fprintf(stderr,
                "%3zu %04x %6x %4x %4d %5d %5d %3d %3d %5u %4x %-6s %5u"
                " (%d,%d,%d,%d)\n",
                i, o[i].uid, o[i].handle, o[i].res1, o[i].res1_type,
                o[i].x, o[i].y, o[i].visible, o[i].hidden, o[i].group,
                o[i].behaviour_res, parts, o[i].frame,
                o[i].r_left, o[i].r_top, o[i].r_right, o[i].r_bottom);
    }
}

/* The sprite-residency ledger (jungle/residency.h): what the scene is holding
   and the high-water mark, i.e. the arena the original's WINMALLOC would have
   had to find room in. Stage 1 is measurement only (budget 0 = unlimited), so
   this line is the input to calibrating that budget, not a gate. */
static void dump_residency(jg_scene *s) {
    const jg_residency *r = jg_scene_residency(s);
    if (!r) return;
    fprintf(stderr,
            "residency: live=%zu px=%llu raw=%llu peak_px=%llu peak_raw=%llu"
            " loads=%llu hits=%llu releases=%llu evictions=%llu refused=%llu"
            " budget=%llu\n",
            jg_residency_live(r),
            (unsigned long long)r->live_px, (unsigned long long)r->live_raw,
            (unsigned long long)r->peak_px, (unsigned long long)r->peak_raw,
            (unsigned long long)r->loads, (unsigned long long)r->hits,
            (unsigned long long)r->releases, (unsigned long long)r->evictions,
            (unsigned long long)r->refused, (unsigned long long)r->budget);
}

/* Render each object on its own into a scratch frame: which objects actually
   contribute pixels, and where. Answers "is the missing menu content an
   object that never resolves to a sprite, or one that paints the wrong
   thing?". Restores the visibility flags afterwards.

   The backdrop is part of every render (tag 0x06), so a per-object count has
   to be taken against a backdrop-only frame: counting non-black pixels
   reported the whole 640x480 for every object, which made the diagnostic
   useless (fixed 2026-12-04). */
static void dump_per_object(jg_scene *s, int w, int h) {
    jg_runtime *rt = jg_scene_runtime(s);
    jg_object *o = jg_runtime_objects_mut(rt);
    size_t n = jg_runtime_object_count(rt);
    size_t npx = (size_t)w * (size_t)h;
    uint8_t *buf = calloc(npx, 1);
    uint8_t *base = calloc(npx, 1);
    bool *vis = calloc(n, sizeof *vis);
    if (!buf || !base || (!vis && n)) {
        free(buf); free(base); free(vis);
        return;
    }
    for (size_t i = 0; i < n; i++) vis[i] = o[i].visible;

    /* Backdrop-only reference frame. */
    for (size_t i = 0; i < n; i++) o[i].visible = false;
    (void)jg_scene_render(s, base, w, h, w);

    fprintf(stderr, "# per-object paint: obj pixels box(l,t,r,b) res uid"
                    "  (pixels = differing from the backdrop-only frame)\n");
    for (size_t i = 0; i < n; i++) {
        for (size_t j = 0; j < n; j++) o[j].visible = (j == i);
        memset(buf, 0, npx);
        (void)jg_scene_render(s, buf, w, h, w);
        size_t px = 0;
        int l = w, t = h, r = -1, b = -1;
        for (size_t k = 0; k < npx; k++) {
            if (buf[k] == base[k]) continue;
            px++;
            {
                int x = (int)(k % (size_t)w), y = (int)(k / (size_t)w);
                if (x < l) l = x;
                if (x > r) r = x;
                if (y < t) t = y;
                if (y > b) b = y;
            }
        }
        if (!px) { l = t = r = b = 0; }
        fprintf(stderr, "%3zu %6zu (%d,%d,%d,%d) res %u uid %04x\n",
                i, px, l, t, r, b, o[i].res1, o[i].uid);
    }
    for (size_t i = 0; i < n; i++) o[i].visible = vis[i];
    /* Re-run the full render so the object table and rects reflect reality. */
    memset(buf, 0, npx);
    (void)jg_scene_render(s, buf, w, h, w);
    free(base);
    free(vis);
    free(buf);
}

int main(int argc, char **argv) {
    const char *path = NULL;
    const char *out = NULL;
    long ticks = 0, tick_ms = 16, w = 640, h = 480;
    int mouse_set = 0, mouse_x = 0, mouse_y = 0, show_objects = 0;
    long refuse_create = -1;
    int follow = 0;
    int per_object = 0, origin_set = 0, origin_x = 0, origin_y = 0;
    int show_residency = 0;
    int no_viewport = 0;
    long only = -1;
    const char *assets_dir = NULL;
    /* --click X,Y[:TICK]: a left button down+up at that screen point on that
       tick (default 0). Repeatable, so the menu's two-click activate can be
       reproduced. The engine has no scene transitions yet, so the click's
       observable effect is the script chain it runs (reported as
       script_calls) and the events it posts. */
    struct { int x, y; long tick; } clicks[8];
    int nclicks = 0;
    /* --script N: run that script function (container index) after focus,
       with no arguments. Diagnostic: the shipped scripts address each other
       through counters and computed handles, so this is the only way to see
       what one script does on its own (e.g. JUNGBUGD res113, the rules-card
       reveal behind res63's VK_F1 slot). Repeatable. */
    long scripts[8];
    int nscripts = 0;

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
        } else if (!strncmp(a, "--assets", 8)) {
            if (val) assets_dir = val;
            else if (i + 1 < argc) assets_dir = argv[++i];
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
        } else if (!strncmp(a, "--click", 7)) {
            const char *v = val ? val : (i + 1 < argc ? argv[++i] : NULL);
            if (!v) { usage(argv[0]); return 2; }
            char buf[64];
            if (strlen(v) >= sizeof buf) { usage(argv[0]); return 2; }
            strcpy(buf, v);
            long tick = 0;
            char *colon = strchr(buf, ':');
            if (colon) {
                char *end = NULL;
                *colon = 0;
                tick = strtol(colon + 1, &end, 0);
                if (!end || *end || tick < 0) { usage(argv[0]); return 2; }
            }
            if (nclicks >= (int)(sizeof clicks / sizeof clicks[0])) {
                usage(argv[0]); return 2;
            }
            if (!parse_pair(buf, &clicks[nclicks].x, &clicks[nclicks].y)) {
                usage(argv[0]); return 2;
            }
            clicks[nclicks].tick = tick;
            nclicks++;
        } else if (!strncmp(a, "--script", 8)) {
            const char *v = val ? val : (i + 1 < argc ? argv[++i] : NULL);
            if (!v || nscripts >= (int)(sizeof scripts / sizeof scripts[0]) ||
                !parse_int(v, &scripts[nscripts]) || scripts[nscripts] < 0 ||
                scripts[nscripts] > 0xFFFF) { usage(argv[0]); return 2; }
            nscripts++;
        } else if (!strcmp(a, "--follow")) {
            /* Perform the scripts' scene request during the run (the menu's
               exit names the minigame container), as the player does. */
            follow = 1;
        } else if (!strcmp(a, "--residency")) {
            show_residency = 1;
        } else if (!strncmp(a, "--refuse-create", 15)) {
            const char *v = val ? val : (i + 1 < argc ? argv[++i] : NULL);
            if (!v || !parse_int(v, &refuse_create) || refuse_create < 0 ||
                refuse_create > 0xFFFF) { usage(argv[0]); return 2; }
        } else if (!strcmp(a, "--objects")) {
            show_objects = 1;
        } else if (!strcmp(a, "--per-object")) {
            per_object = 1;
        } else if (!strcmp(a, "--no-viewport")) {
            no_viewport = 1;
        } else if (!strncmp(a, "--origin", 8)) {
            const char *v = val ? val : (i + 1 < argc ? argv[++i] : NULL);
            if (!v || !parse_pair(v, &origin_x, &origin_y)) {
                usage(argv[0]); return 2;
            }
            origin_set = 1;
        } else if (!strncmp(a, "--only", 6)) {
            const char *v = val ? val : (i + 1 < argc ? argv[++i] : NULL);
            if (!v || !parse_int(v, &only) || only < 0) {
                usage(argv[0]); return 2;
            }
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
    jg_assets *assets = NULL;
    if (assets_dir) {
        assets = jg_assets_open(assets_dir, &e);
        if (!assets) {
            fprintf(stderr, "error: %s\n", e.msg);
            jg_scene_close(s);
            return 1;
        }
        jg_scene_attach_assets(s, assets, &e);
    }
    /* Before the main script: tag-0x04 region rects are registered in world
       coordinates and are shifted into screen space at registration, so the
       viewport has to be known by then. */
    if (!no_viewport) jg_scene_set_viewport(s, (int)w, (int)h);
    /* Arm the device's one refused load *before* the main stream, so the
       load-time create in the scene's own script is the one that fails. */
    if (refuse_create >= 0) {
        jg_runtime_refuse_create_once(jg_scene_runtime(s), (uint16_t)refuse_create);
        fprintf(stderr, "--refuse-create %ld (once)\n", refuse_create);
    }
    if (jg_scene_run_main(s, NULL, &e) != JG_OK) {
        fprintf(stderr, "error: %s\n", e.msg);
        jg_scene_close(s);
        return 1;
    }
    jg_scene_focus(s);   /* WM_ACTIVATEAPP: starts the registered idle script */

    for (int k = 0; k < nscripts; k++) {
        fprintf(stderr, "--script %ld\n", scripts[k]);
        jg_scene_run_script(s, (uint16_t)scripts[k]);
    }

    if (mouse_set) jg_scene_set_mouse(s, (int16_t)mouse_x, (int16_t)mouse_y);

    if (origin_set) {
        jg_object *objs = jg_runtime_objects_mut(jg_scene_runtime(s));
        size_t nobj = jg_runtime_object_count(jg_scene_runtime(s));
        for (size_t i = 0; i < nobj; i++) {
            objs[i].x = (int16_t)(objs[i].x + origin_x);
            objs[i].y = (int16_t)(objs[i].y + origin_y);
        }
    }
    if (only >= 0) {
        jg_object *objs = jg_runtime_objects_mut(jg_scene_runtime(s));
        size_t nobj = jg_runtime_object_count(jg_scene_runtime(s));
        if ((size_t)only >= nobj) {
            fprintf(stderr, "error: --only %ld out of range (%zu objects)\n",
                    only, nobj);
            jg_scene_close(s);
            return 2;
        }
        for (size_t i = 0; i < nobj; i++) objs[i].visible = (i == (size_t)only);
    }

    for (long i = 0; i < ticks; i++) {
        uint32_t now = (uint32_t)((i + 1) * tick_ms);
        for (int k = 0; k < nclicks; k++) {
            if (clicks[k].tick != i) continue;
            size_t posted = jg_scene_mouse_button(s, (int16_t)clicks[k].x,
                                                  (int16_t)clicks[k].y,
                                                  JG_MOUSE_LEFT, true);
            jg_scene_mouse_button(s, (int16_t)clicks[k].x, (int16_t)clicks[k].y,
                                  JG_MOUSE_LEFT, false);
            fprintf(stderr, "click %d,%d at tick %ld: posted %zu event(s)\n",
                    clicks[k].x, clicks[k].y, i, posted);
        }
        jg_scene_tick(s, now);
        jg_scene_animate(s, now);
        if (follow && jg_scene_pending_scene(s)) {
            jg_error se;
            memset(&se, 0, sizeof se);
            const char *want = jg_scene_pending_scene(s);
            fprintf(stderr, "scene switch at tick %ld -> %s\n", i, want);
            /* No asset dir: a converted set belongs to ONE container, so the
               menu's manifest must not be attached to the minigame. */
            jg_scene *next = jg_scene_follow_link(s, NULL, &se);
            if (next) {
                s = next;
                jg_scene_set_viewport(s, (int)w, (int)h);
            } else {
                fprintf(stderr, "scene switch failed: %s\n", se.msg);
            }
        }
    }

    size_t n = (size_t)w * (size_t)h;
    uint8_t *frame = calloc(n, 1);
    if (!frame) { jg_scene_close(s); return 1; }

    size_t drawn = jg_scene_render(s, frame, (int)w, (int)h, (int)w);
    if (per_object) dump_per_object(s, (int)w, (int)h);
    if (show_objects || per_object) dump_objects(s);
    if (show_residency) dump_residency(s);

    size_t nonblack = 0;
    for (size_t i = 0; i < n; i++) if (frame[i]) nonblack++;

    if (jg_scene_link_count(s)) {
        fprintf(stderr, "scene link: %zu name(s)",
                jg_scene_link_count(s));
        for (size_t i = 0; i < jg_scene_link_count(s); i++)
            fprintf(stderr, " %s", jg_scene_link_name(s, i));
        const char *want = jg_scene_pending_scene(s);
        fprintf(stderr, " -> request %s\n", want ? want : "(none)");
    }
    fprintf(stderr,
            "objects=%zu drawn=%zu ticks=%ld nonblack=%zu/%zu (%.2f%%)"
            " script_calls=%zu script_errors=%zu\n",
            jg_runtime_object_count(jg_scene_runtime(s)), drawn, ticks,
            nonblack, n, 100.0 * (double)nonblack / (double)n,
            jg_scene_script_calls(s), jg_scene_script_errors(s));
    if (jg_scene_script_errors(s))
        fprintf(stderr, "error: %s\n", jg_scene_script_error(s));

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
    jg_assets_close(assets);
    return 0;
}
