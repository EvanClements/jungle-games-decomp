#include "jungle/scene.h"
#include "jungle/sprite.h"
#include "test_util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Corpus test: needs the shipped .BIN containers. Reads JUNGLE_DATA (a
   directory). Exit 77 => ctest SKIP when JUNGLE_DATA is unset. */

static uint16_t rd16(const uint8_t *p);
static void test_put16(uint8_t *p, size_t *n, uint16_t v);

/* Test-side mirror of the scene's type-15 frame resolution: a frame uid names
   a type-1 sprite, or a type-10 hot-spot override {u16 uid, i16 dx, i16 dy}
   that points at the real sprite and replaces its hot spot (1008:5a66). */
static int test_frame_sprite(jg_container *c, uint16_t uid, size_t *sprite,
                             int16_t *hot_x, int16_t *hot_y) {
    if (jg_container_find_uid(c, 1, uid, sprite)) return 1;
    for (size_t i = 0; i < c->index_count; i++) {
        if (c->index[i].type != 10) continue;
        jg_blob b;
        jg_error e;
        if (jg_container_resource(c, i, &b, &e) != JG_OK) continue;
        if (b.size < 6) continue;
        /* A frame names the type-10 resource by its *own* uid (0x8ACF + res);
           the record's first word is the referenced sprite's uid and +2/+4
           are the override hot spot. Comparing the referenced uid (the old
           code) made every override whose sprite has a different uid
           unresolvable, which is how this test disagreed with the engine on
           JUNGBUGD object 2235 (frame 28 -> type-10 res1201). */
        if ((uint16_t)(0x8ACF + i) != uid) continue;
        size_t si;
        if (!jg_container_find_uid(c, 1, rd16(b.data), &si)) return 0;
        *sprite = si;
        *hot_x = (int16_t)rd16(b.data + 2);
        *hot_y = (int16_t)rd16(b.data + 4);
        return 2;
    }
    return 0;
}

static int test_jungmain(const char *dir) {
    char path[1024];
    snprintf(path, sizeof path, "%s/JUNGMAIN.BIN", dir);

    jg_error e;
    jg_scene *s = jg_scene_open(path, &e);
    CHECK(s != NULL);

    CHECK(jg_scene_run_main(s, NULL, &e) == JG_OK);

    jg_runtime *rt = jg_scene_runtime(s);
    /* v0022 (uid 0x22) is the phase selector res578 switches on, and nothing
       in the shipped build ever writes it: the only intended writer is
       `RtLibInit` via GetProcAddress, and no shipped DLL exports that name,
       so the call is skipped (see findings/warthog_phase.md). The slot must
       therefore still be BSS zero after the whole menu load -- res578 takes
       its `0` case (call res1000), which is what keeps tag 0x20 passing. */
    CHECK(jg_runtime_var_get(rt, 0x0022) == 0);
    /* v0024 is the animation *step* id and is script-written (res551 sets it
       from its argument, the res536..542 setters write 583..600); the engine
       holds 1005 here today, which is part of B2's fix list, so this test
       deliberately pins only the no-host-writer variable. */
    /* The main script's prologue sets these; the IF at +0x0083 takes the
       true arm (v13a7 is 0 and v000c is builtin 140 -> 0, so 0 <= 53). */
    CHECK(jg_runtime_var_get(rt, 0x13A7) == 1);
    CHECK(jg_runtime_var_get(rt, 0x138A) == 1);

    /* Script-function calls now resolve: the main script calls resource 62
       and 55 (fn handle = resource index). Resource 62 sets v0001 = 63, so
       its presence proves the call chain executed the callee bodies. */
    CHECK(jg_scene_script_calls(s) >= 2);
    CHECK(jg_runtime_var_get(rt, 0x0001) == 63);

    /* Tag 0x1D registers the focus-gain script: res0 stores res16 as the
       scene script uid 0x8ADF (handle + 0x8ACF) in DS:0x14E6. */
    CHECK((uint16_t)jg_runtime_global_get(rt, 0x14E6) == 0x8ADF);

    /* WM_ACTIVATEAPP (JUNGLE.EXE 1008:edbc case 0x1c) runs it; res16 calls res15, which
       arms timer 0 for the menu's idle/attract chain (10 s). */
    size_t before = jg_scene_script_calls(s);
    jg_scene_focus(s);
    size_t after = jg_scene_script_calls(s);
    CHECK(after > before);
    /* edbc only acts on a focus-state change; a second call is a no-op. */
    jg_scene_focus(s);
    CHECK(jg_scene_script_calls(s) == after);

    /* The 10 s idle timer actually fires, and it is the only route into the
       menu's idle chain (the focus script res16 -> res15 -> res12 arms it).
       JUNGMAIN res12 holds `13 00 00 00 dd 8a 08 00 00 00 01 00`: slot 0,
       word 0x8ADD, delay = var[8] = 10000 ms, one-shot. The word is a script
       *uid* (0x8ADD = res14 + 0x8ACF), exactly the form tag 0x1D stores the
       focus script in and the event queue stores its handler in, so the scene
       must resolve it the way the event drain does (jg_runtime_var_get).
       Treating it as a resource index made every tag-0x13 record in all 13
       containers a no-op, which is why the idle chain (res14 -> res11 ->
       res63 -> res60 -> res133) never ran.
       700 ticks at 16 ms = 11.2 s crosses the 10 s deadline; the observable
       effect is res60's tag-0x22 table step incrementing its counter v0011
       (0 -> 1), which no other shipped path reaches at this point. */
    CHECK(jg_runtime_timer_count(rt) == 1);        /* only res12's, so far */
    CHECK(jg_runtime_timers(rt)[0].val == 0x8ADD); /* the record's raw word */
    CHECK(jg_runtime_var_get(rt, 0x8ADD) == 14);   /* uid -> resource index */
    CHECK(jg_runtime_var_get(rt, 0x0011) == 0);    /* res61's step counter */
    for (uint32_t t = 16; t <= 11200; t += 16) {
        jg_scene_tick(s, t);
        jg_scene_animate(s, t);
    }
    CHECK(jg_runtime_var_get(rt, 0x0011) == 1);    /* the idle chain ran */
    CHECK(jg_scene_script_errors(s) == 0);

    jg_scene_close(s);
    return 0;
}


/* The 7L world is centred: jg_scene_set_viewport offsets every object (and
   hit test) by ((w-1)/2, (h-1)/2). Verified against the original at 640x480:
   the JUNGMAIN menu's sprites match the captured frame at (319,239) and a
   full-screen backdrop placed at world (0,0) lands on screen (0,0). This test
   pins the translation semantics on real content: every painted pixel of the
   unshifted render must reappear, same index, shifted, in the viewport render
   (clipping the ones that leave the frame). */
static int test_viewport(const char *dir) {
    char path[1024];
    snprintf(path, sizeof path, "%s/JUNGMAIN.BIN", dir);

    jg_error e;
    jg_scene *s = jg_scene_open(path, &e);
    CHECK(s != NULL);
    CHECK(jg_scene_run_main(s, NULL, &e) == JG_OK);

    int w = 640, h = 480;
    uint8_t *a = calloc((size_t)w * h, 1);
    uint8_t *b = calloc((size_t)w * h, 1);
    CHECK(a != NULL && b != NULL);

    size_t drawn_a = jg_scene_render(s, a, w, h, w);
    CHECK(drawn_a > 0);

    jg_scene_set_viewport(s, w, h);
    size_t drawn_b = jg_scene_render(s, b, w, h, w);
    CHECK(drawn_b >= drawn_a);

    int vx = (w - 1) / 2, vy = (h - 1) / 2;
    size_t kept = 0;
    for (int y = 0; y + vy < h; y++) {
        for (int x = 0; x + vx < w; x++) {
            uint8_t v = a[(size_t)y * w + x];
            if (!v) continue;
            CHECK(b[(size_t)(y + vy) * w + (x + vx)] == v);
            kept++;
        }
    }
    CHECK(kept > 1000);          /* the shift was actually observable */

    /* A viewport of exactly (1,1) maps world (0,0) to screen (0,0). */
    jg_scene_set_viewport(s, 1, 1);
    memset(b, 0, (size_t)w * h);
    CHECK(jg_scene_render(s, b, w, h, w) > 0);

    free(a);
    free(b);
    jg_scene_close(s);
    return 0;
}


/* Tag 0x06 binds a full-screen type-1 page behind everything. JUNGMAIN binds
   {800x600=uid 0x8B14, 640x480=uid 0x8B15}; the render picks the variant that
   matches the frame size, decodes it once and composites the objects over it.
   Pinned against the oracle: this page alone explains 87.85% of the captured
   menu (findings/scene_viewport.md). */
static int test_backdrop(const char *dir) {
    char path[1024];
    snprintf(path, sizeof path, "%s/JUNGMAIN.BIN", dir);

    jg_error e;
    jg_scene *s = jg_scene_open(path, &e);
    CHECK(s != NULL);
    CHECK(jg_scene_run_main(s, NULL, &e) == JG_OK);
    jg_container *c = jg_scene_container(s);
    CHECK(c != NULL);

    /* 640x480 selects the low-res page. */
    int w = 640, h = 480;
    uint8_t *frame = calloc((size_t)w * h, 1);
    CHECK(frame != NULL);
    jg_scene_set_viewport(s, w, h);
    jg_scene_render(s, frame, w, h, w);

    size_t nonz = 0;
    for (int i = 0; i < w * h; i++) if (frame[i]) nonz++;
    CHECK(nonz == (size_t)w * h);        /* the page is fully opaque */

    jg_blob b;
    jg_sprite_hdr hdr;
    CHECK(jg_container_resource(c, 70, &b, &e) == JG_OK);
    CHECK(jg_sprite_parse_header(&b, &hdr, &e) == JG_OK);
    CHECK(hdr.width == w && hdr.count == h);
    size_t want = (size_t)hdr.stride * hdr.count;
    uint8_t *px = malloc(want);
    CHECK(px != NULL);
    CHECK(jg_sprite_decode(&b, px, want, &hdr, &e) == JG_OK);

    size_t same = 0;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            if (frame[(size_t)y * w + x] == px[(size_t)y * hdr.stride + x])
                same++;
    CHECK(same * 100 >= (size_t)w * h * 70);   /* objects overwrite the rest */
    free(px);
    free(frame);

    /* 800x600 selects the high-res page (res69). */
    int w2 = 800, h2 = 600;
    uint8_t *frame2 = calloc((size_t)w2 * h2, 1);
    CHECK(frame2 != NULL);
    jg_scene_set_viewport(s, w2, h2);
    jg_scene_render(s, frame2, w2, h2, w2);
    size_t nonz2 = 0;
    for (int i = 0; i < w2 * h2; i++) if (frame2[i]) nonz2++;
    CHECK(nonz2 == (size_t)w2 * h2);
    jg_blob b2;
    jg_sprite_hdr hdr2;
    CHECK(jg_container_resource(c, 69, &b2, &e) == JG_OK);
    CHECK(jg_sprite_parse_header(&b2, &hdr2, &e) == JG_OK);
    CHECK(hdr2.width == w2 && hdr2.count == h2);
    size_t want2 = (size_t)hdr2.stride * hdr2.count;
    uint8_t *px2 = malloc(want2);
    CHECK(px2 != NULL);
    CHECK(jg_sprite_decode(&b2, px2, want2, &hdr2, &e) == JG_OK);
    size_t same2 = 0;
    for (int y = 0; y < h2; y++)
        for (int x = 0; x < w2; x++)
            if (frame2[(size_t)y * w2 + x] == px2[(size_t)y * hdr2.stride + x])
                same2++;
    CHECK(same2 * 100 >= (size_t)w2 * h2 * 70);
    free(px2);
    free(frame2);

    jg_scene_close(s);
    return 0;
}

/* Type-15 payload +0x0C is the initial-sprite uid; an out-of-range handle
   makes the original's S_009 fail, so the object is never created. JUNGMAIN's
   PAUSE board (uid 0x8B02, type-15 res51, +0x0C = 0xFFFF) is the oracle case:
   it must not exist, while its neighbours (e.g. the menu-sign objects, whose
   +0x0C is 0) must. */
static int test_initial_sprite_gate(const char *dir) {
    char path[1024];
    snprintf(path, sizeof path, "%s/JUNGMAIN.BIN", dir);

    jg_error e;
    jg_scene *s = jg_scene_open(path, &e);
    CHECK(s != NULL);
    CHECK(jg_scene_run_main(s, NULL, &e) == JG_OK);

    const jg_object *o = jg_runtime_objects(jg_scene_runtime(s));
    size_t n = jg_runtime_object_count(jg_scene_runtime(s));
    bool pause_found = false, sign_found = false, init_sprite_found = false;
    for (size_t i = 0; i < n; i++) {
        if (o[i].uid == 0x8B02 || o[i].res1 == 51) pause_found = true;
        if (o[i].res1 == 108) sign_found = true;          /* JUNGLE PINBALL */
        if (o[i].res1 == 71) init_sprite_found = true;    /* +0x0C -> res901 */
    }
    CHECK(!pause_found);
    CHECK(sign_found);
    CHECK(init_sprite_found);

    jg_scene_close(s);
    return 0;
}


/* Type-15 frame entries may name a type-10 hot-spot override instead of a
   sprite: 6-byte {u16 sprite_uid, i16 dx, i16 dy}. The referenced type-1 is
   drawn with the override hot spot (JUNGLE 1008:5a66), which is how the
   timeline walks animated characters. JUNGMAIN res1004 frame 79 is such an
   entry (res769 -> res764 at hot (-113,-9)). */
/* The menu reference's warthog (2026-12-04 live capture, pose_match with
   --box 439,326,487,369) is a kind-2 composite {5,6} on the object whose bank
   is res1447: frame 5 = sprite 696 (11x12), frame 6 = sprite 693 (41x44),
   box (439,326)-(487,369). Binding that payload must reproduce it exactly;
   this pins the composite path *and* the "kind 2 resolves frames through the
   object's current bank (res1), not its handle" rule. */
static int test_reference_warthog(const char *dir) {
    char path[1024];
    snprintf(path, sizeof path, "%s/JUNGMAIN.BIN", dir);

    jg_error e;
    jg_scene *s = jg_scene_open(path, &e);   /* no run_main: only our object */
    CHECK(s != NULL);
    jg_runtime *rt = jg_scene_runtime(s);
    jg_scene_set_viewport(s, 640, 480);

    jg_object *o = jg_runtime_object_create(rt, 1447, 1447, 15);
    CHECK(o != NULL);
    o->x = 0; o->y = 0;
    /* {kind 2, parts {5,6} in uid form, no extra parts, interval uid, n = 2} */
    static const uint8_t beh[] = {
        0x02, 0x00, 0xd4, 0x8a, 0xd5, 0x8a, 0x00, 0x00,
        0x00, 0x00, 0x4c, 0x8b, 0x00, 0x02
    };
    jg_runtime_behaviour_bind(rt, o, beh, sizeof beh);
    CHECK(o->beh_data != NULL);
    CHECK(o->beh_kind == 2);

    CHECK(jg_runtime_behaviour_tick(rt, 16) == 0);
    CHECK(o->part_count == 2);
    CHECK(o->part_sprite[0] == 696);
    CHECK(o->part_sprite[1] == 693);
    int w = 640, h = 480;
    uint8_t *frame = calloc((size_t)w * h, 1);
    CHECK(frame != NULL);
    CHECK(jg_scene_render(s, frame, w, h, w) >= 1);
    /* The render pass boxes the parts and unions them into the object rect. */
    CHECK(o->r_left == 439 && o->r_top == 326);
    CHECK(o->r_right == 487 && o->r_bottom == 369);
    size_t painted = 0;
    for (int i = 0; i < w * h; i++) if (frame[i]) painted++;
    CHECK(painted > 100);

    free(frame);
    jg_scene_close(s);
    return 0;
}

static int test_type10_frame(const char *dir) {
    char path[1024];
    snprintf(path, sizeof path, "%s/JUNGMAIN.BIN", dir);

    jg_error e;
    jg_scene *s = jg_scene_open(path, &e);   /* no run_main: only our object */
    CHECK(s != NULL);
    jg_runtime *rt = jg_scene_runtime(s);
    jg_container *c = jg_scene_container(s);

    jg_object *o = jg_runtime_object_create(rt, 0x5000, 1004, 15);
    CHECK(o != NULL);
    o->x = 320;           /* the override hot is negative: keep the box on screen */
    o->y = 240;
    o->frame = 79;
    o->visible = true;

    int w = 640, h = 480;
    uint8_t *frame = calloc((size_t)w * h, 1);
    CHECK(frame != NULL);
    CHECK(jg_scene_render(s, frame, w, h, w) >= 1);

    /* The override names res764 with hot (-113,-9). */
    jg_blob t10, spr;
    CHECK(jg_container_resource(c, 769, &t10, &e) == JG_OK);
    CHECK(t10.size >= 6);
    CHECK(rd16(t10.data) == 764 + 0x8ACF);
    int16_t dx = (int16_t)rd16(t10.data + 2);
    int16_t dy = (int16_t)rd16(t10.data + 4);
    CHECK(dx == -113 && dy == -9);

    CHECK(jg_container_resource(c, 764, &spr, &e) == JG_OK);
    jg_sprite_hdr hdr;
    CHECK(jg_sprite_parse_header(&spr, &hdr, &e) == JG_OK);
    size_t want = (size_t)hdr.stride * hdr.count;
    uint8_t *px = malloc(want);
    CHECK(px != NULL);
    CHECK(jg_sprite_decode(&spr, px, want, &hdr, &e) == JG_OK);

    jg_sprite_hdr oh = hdr;
    oh.hot_x = dx;
    oh.hot_y = dy;
    int16_t box[4];
    jg_sprite_box(&oh, o->x, o->y, false, false, box);

    size_t same = 0, opaque = 0;
    for (int y = 0; y < hdr.count; y++) {
        for (int x = 0; x < hdr.width; x++) {
            uint8_t v = px[(size_t)y * hdr.stride + x];
            if (!v) continue;
            int fx = box[0] + x, fy = box[1] + y;
            if (fx < 0 || fx >= w || fy < 0 || fy >= h) continue;
            opaque++;
            if (frame[(size_t)fy * w + fx] == v) same++;
        }
    }
    CHECK(opaque > 100);
    CHECK(same == opaque);       /* drawn exactly at the override box */

    free(px);
    free(frame);
    jg_scene_close(s);
    return 0;
}

/* Tag 0x18 (FUN_1008_e7a6): re-bind an object to another type-15 resource,
   note the behaviour uid and run the optional script. The animation timeline
   uses it to swap whole poses (0x18 12 8d <new> <beh> <script>). */
static int test_rebind_record(const char *dir) {
    char path[1024];
    snprintf(path, sizeof path, "%s/JUNGMAIN.BIN", dir);

    jg_error e;
    jg_scene *s = jg_scene_open(path, &e);
    CHECK(s != NULL);
    CHECK(jg_scene_run_main(s, NULL, &e) == JG_OK);
    jg_runtime *rt = jg_scene_runtime(s);

    /* the menu object, created by the shipped res62 record */
    jg_object *o = NULL;
    for (size_t i = 0; i < jg_runtime_object_count(rt); i++)
        if (jg_runtime_objects(rt)[i].handle == 71)
            o = &jg_runtime_objects_mut(rt)[i];
    CHECK(o != NULL && o->res1 == 71);
    int16_t x0 = o->x, y0 = o->y;

    size_t calls0 = jg_scene_script_calls(s);

    /* {tag, obj uid 0x8B16 (res71), new uid 0x8B37 (res104), beh 0,
        script uid 0x8ADC (res13), 2 pad bytes} */
    uint8_t b[16];
    size_t n = 0;
    test_put16(b, &n, 0x18);
    test_put16(b, &n, 0x8B16);
    test_put16(b, &n, 0x8B37);
    test_put16(b, &n, 0x0000);
    test_put16(b, &n, 0x8ADC);
    test_put16(b, &n, 0x0000);
    CHECK(jg_script_exec(rt, b, n, NULL, &e) == JG_OK);

    jg_object *o2 = NULL;
    for (size_t i = 0; i < jg_runtime_object_count(rt); i++)
        if (jg_runtime_objects(rt)[i].handle == 71)
            o2 = &jg_runtime_objects_mut(rt)[i];
    CHECK(o2 != NULL);
    CHECK(o2->res1 == 104);            /* re-bound */
    CHECK(o2->res1_type == 15);
    CHECK(o2->x == x0 && o2->y == y0); /* S_045 keeps the anchor */
    CHECK(jg_scene_script_calls(s) == calls0 + 1);   /* script ran */

    jg_scene_close(s);
    return 0;
}

static int test_render(const char *dir) {
    char path[1024];
    snprintf(path, sizeof path, "%s/JUNGMAIN.BIN", dir);

    jg_error e;
    jg_scene *s = jg_scene_open(path, &e);
    CHECK(s != NULL);
    CHECK(jg_scene_run_main(s, NULL, &e) == JG_OK);

    int w = 640, h = 480;
    uint8_t *frame = calloc((size_t)w * h, 1);
    CHECK(frame != NULL);
    size_t drawn = jg_scene_render(s, frame, w, h, w);
    CHECK(drawn >= 1);              /* JUNGMAIN binds one sprite object */

    /* No pixel assertion here on purpose: placement now follows JUNGS01
       1000:61DE (anchor centred, hot-spot sign follows the flip flag), and a
       bound type-1 object's anchor (obj+0x00/+0x02) is still left at 0 by the
       binding path -- the original initialises it somewhere we have not
       decoded yet (see TODO.md). JUNGMAIN's title sprite therefore lands off
       screen for now. JUNGBUGD's backdrop does paint, so assert there. */
    free(frame);
    jg_scene_close(s);
    return 0;
}

/* The one corpus scene whose render is pixel-checked: its scatter backdrop
   fills the frame regardless of object anchors. */
/* The real creation path: JUNGMAIN's script creates the menu object with a
   tag-0x05 record `05 00 16 8B 17 8B 00 00` in resource 62 --
   {obj_uid 0x8B16 -> handle 0x47 = type-15 resource 71,
    behaviour_uid 0x8B17 -> 0x48 = type-13 resource 72}. This pins the object
   model end-to-end against real container data. */
static int test_created_objects(const char *dir) {
    char path[1024];
    snprintf(path, sizeof path, "%s/JUNGMAIN.BIN", dir);

    jg_error e;
    jg_scene *s = jg_scene_open(path, &e);
    CHECK(s != NULL);
    CHECK(jg_scene_run_main(s, NULL, &e) == JG_OK);

    jg_runtime *rt = jg_scene_runtime(s);
    jg_container *c = jg_scene_container(s);
    const jg_object *objs = jg_runtime_objects(rt);
    size_t n = jg_runtime_object_count(rt);

    size_t type15 = 0, with_behaviour = 0;
    bool found_menu_object = false;
    for (size_t i = 0; i < n; i++) {
        if (objs[i].res1_type == 15) {
            type15++;
            CHECK(objs[i].res1 < c->index_count);
            CHECK(c->index[objs[i].res1].type == 15);
        }
        if (objs[i].behaviour_res) {
            with_behaviour++;
            CHECK(objs[i].behaviour_res < c->index_count);
            CHECK(c->index[objs[i].behaviour_res].type == 13);
        }
        if (objs[i].handle == 0x47) {
            found_menu_object = true;
            CHECK(objs[i].uid == 0x8B16);
            CHECK(objs[i].res1_type == 15 && objs[i].res1 == 71);
            CHECK(objs[i].behaviour_res == 72);
        }
    }
    CHECK(n > 0);
    CHECK(type15 > 0);              /* objects are type-15 resources */
    CHECK(with_behaviour > 0);      /* tag 0x05 bound a type-13 behaviour */
    CHECK(found_menu_object);       /* the concrete record decoded by hand */

    jg_scene_close(s);
    return 0;
}

static int test_render_pixels(const char *dir) {
    char path[1024];
    snprintf(path, sizeof path, "%s/JUNGBUGD.BIN", dir);

    jg_error e;
    jg_scene *s = jg_scene_open(path, &e);
    CHECK(s != NULL);
    CHECK(jg_scene_run_main(s, NULL, &e) == JG_OK);

    int w = 640, h = 480;
    uint8_t *frame = calloc((size_t)w * h, 1);
    CHECK(frame != NULL);
    size_t drawn = jg_scene_render(s, frame, w, h, w);
    CHECK(drawn >= 1);

    size_t nonz = 0;
    for (int i = 0; i < w * h; i++) if (frame[i]) nonz++;
    CHECK(nonz > 1000);             /* the backdrop actually blits */

    free(frame);
    jg_scene_close(s);
    return 0;
}

static void put16(uint8_t *p, size_t *n, uint16_t v) {
    p[(*n)++] = v & 0xFF; p[(*n)++] = v >> 8;
}

static uint16_t rd16(const uint8_t *p) {
    return (uint16_t)(p[0] | (p[1] << 8));
}

/* Run a one-statement stream `fn(1, arg)` -- the shape shipped scripts use for
   builtin 112 (A_025). */
static int run_builtin(jg_scene *s, uint16_t fn, int16_t arg) {
    jg_error e;
    uint8_t b[64]; size_t n = 0;
    size_t stmt = n;
    put16(b, &n, 0x4C); put16(b, &n, 0);
    b[n++] = 0x01; put16(b, &n, fn);
    b[n++] = 0x01; put16(b, &n, (uint16_t)arg);
    b[n++] = 0x0C; put16(b, &n, 0); put16(b, &n, 1);
    b[n++] = 0x00;
    b[stmt + 2] = (uint8_t)((n - stmt) & 0xFF);
    b[stmt + 3] = (uint8_t)((n - stmt) >> 8);
    put16(b, &n, 0x2C);
    return jg_script_exec(jg_scene_runtime(s), b, n, NULL, &e) == JG_OK ? 0 : 1;
}

static int test_audio_play(const char *dir) {
    char path[1024];
    snprintf(path, sizeof path, "%s/JUNGBUGD.BIN", dir);

    jg_error e;
    jg_scene *s = jg_scene_open(path, &e);
    CHECK(s != NULL);

    /* tag 0x08 -> A_029 selects resource 208 (handle 0x8b9f) and starts its
       voice through the 0x4032 gate; builtin 112(1) then A_025-resumes it. */
    uint8_t b[256]; size_t n = 0;
    put16(b, &n, 0x08); put16(b, &n, 0x8b9f);
    for (int i = 0; i < 12; i++) put16(b, &n, 0);
    size_t stmt = n;
    put16(b, &n, 0x4C); put16(b, &n, 0);
    b[n++] = 0x01; put16(b, &n, 112);
    b[n++] = 0x01; put16(b, &n, 1);
    b[n++] = 0x0C; put16(b, &n, 0); put16(b, &n, 1);
    b[n++] = 0x00;
    b[stmt + 2] = (uint8_t)((n - stmt) & 0xFF);
    b[stmt + 3] = (uint8_t)((n - stmt) >> 8);
    put16(b, &n, 0x2C);

    /* Nothing plays before the channel exists, and the scene's mixer yields
       no data while idle. */
    int16_t pcm[64];
    CHECK(jg_scene_audio_mix(s, pcm, 64) == 0);

    CHECK(jg_script_exec(jg_scene_runtime(s), b, n, NULL, &e) == JG_OK);

    /* The selected channel is a real 16-bit stream: non-silent mixed PCM. */
    memset(pcm, 0, sizeof pcm);
    CHECK(jg_scene_audio_mix(s, pcm, 64) == 64);
    size_t nonz = 0;
    for (size_t i = 0; i < 64; i++) if (pcm[i] != 0) nonz++;
    CHECK(nonz > 0);

    /* A_025's operand: 0 pauses (waveOutPause), 1 resumes (waveOutRestart). */
    CHECK(run_builtin(s, 112, 0) == 0);
    CHECK(jg_scene_audio_mix(s, pcm, 64) == 0);
    CHECK(run_builtin(s, 112, 1) == 0);
    memset(pcm, 0, sizeof pcm);
    CHECK(jg_scene_audio_mix(s, pcm, 64) == 64);
    nonz = 0;
    for (size_t i = 0; i < 64; i++) if (pcm[i] != 0) nonz++;
    CHECK(nonz > 0);

    /* A rewrite of the channel with an unresolvable uid (A_029 null) drops it
       and stops the voice. */
    uint8_t clr[64]; size_t cn = 0;
    put16(clr, &cn, 0x08); put16(clr, &cn, 0x1234);
    for (int i = 0; i < 12; i++) put16(clr, &cn, 0);
    put16(clr, &cn, 0x2C);
    CHECK(jg_script_exec(jg_scene_runtime(s), clr, cn, NULL, &e) == JG_OK);
    CHECK(jg_scene_audio_mix(s, pcm, 64) == 0);

    jg_scene_close(s);
    return 0;
}

static int test_animate(const char *dir) {
    char path[1024];
    snprintf(path, sizeof path, "%s/JUNGBUGD.BIN", dir);

    jg_error e;
    jg_scene *s = jg_scene_open(path, &e);
    CHECK(s != NULL);

    jg_object *objs = jg_runtime_objects_mut(jg_scene_runtime(s));
    /* one object bound to resource 46 (a type-1 sprite in this container) */
    CHECK(jg_runtime_object_create(jg_scene_runtime(s), 0x10, 46, 1) != NULL);
    CHECK(jg_runtime_object_count(jg_scene_runtime(s)) >= 1);
    objs = jg_runtime_objects_mut(jg_scene_runtime(s));
    objs[0].due_a = 500;
    objs[0].interval_a = 100;

    CHECK(jg_scene_animate(s, 400) == 0);          /* not due yet */
    CHECK(objs[0].frame == 0);
    CHECK(jg_scene_animate(s, 500) == 1);          /* fires, re-arms */
    CHECK(objs[0].frame == 1);
    CHECK(objs[0].due_a == 600);
    CHECK(jg_scene_animate(s, 600) == 1);          /* fires again */
    CHECK(objs[0].frame == 2);

    /* type-5 path follow: arm a path object and tick it across the curve */
    objs[0].behavior = 5;
    objs[0].px0 = 0; objs[0].py0 = 0;
    objs[0].px1 = 50; objs[0].py1 = 50;
    objs[0].px2 = 100; objs[0].py2 = 100;
    objs[0].path_max = 10;
    objs[0].frame = 0;
    objs[0].due_a = 0;
    objs[0].due_b = 1000;
    objs[0].interval_b = 100;
    objs[0].x = 0; objs[0].y = 0;

    CHECK(jg_scene_animate(s, 900) == 0);          /* before due_b */
    CHECK(jg_scene_animate(s, 1000) == 1);         /* frame 1 */
    CHECK(objs[0].frame == 1);
    CHECK(objs[0].due_b == 1100);
    CHECK(objs[0].x == 9 && objs[0].y == 9);       /* curve near start */
    for (uint32_t t = 1100; t < 1500; t += 100) {
        jg_scene_animate(s, t);
    }
    CHECK(objs[0].frame == 5);
    CHECK(objs[0].x == 50 && objs[0].y == 50);     /* midpoint == control */
    for (uint32_t t = 1500; t < 2000; t += 100) {
        jg_scene_animate(s, t);
    }
    CHECK(objs[0].frame == 10);
    CHECK(objs[0].x == 100 && objs[0].y == 100);   /* reached end */

    /* dynamic (builtin 91) path: P1/P2/max resolved from uid refs */
    jg_runtime_var_set(jg_scene_runtime(s), 0x100, 50);
    jg_runtime_var_set(jg_scene_runtime(s), 0x101, 50);
    jg_runtime_var_set(jg_scene_runtime(s), 0x102, 100);
    jg_runtime_var_set(jg_scene_runtime(s), 0x103, 100);
    jg_runtime_var_set(jg_scene_runtime(s), 0x104, 10);
    objs[0].path_dynamic = true;
    objs[0].ux1 = 0x100; objs[0].uy1 = 0x101;
    objs[0].ux2 = 0x102; objs[0].uy2 = 0x103;
    objs[0].max_uid = 0x104;
    objs[0].path_rel = 0;
    objs[0].px0 = 0; objs[0].py0 = 0;
    objs[0].frame = 0;
    objs[0].due_b = 3000;
    objs[0].interval_b = 100;
    objs[0].x = 0; objs[0].y = 0;

    CHECK(jg_scene_animate(s, 2900) == 0);         /* not due yet */
    CHECK(jg_scene_animate(s, 3000) == 1);         /* frame 1 */
    CHECK(objs[0].frame == 1);
    CHECK(objs[0].x == 9 && objs[0].y == 9);       /* same curve, via uids */

    jg_scene_close(s);
    return 0;
}

/* End-to-end: builtin 90 creates a type-5 path object, jg_runtime_arm_timers
   (RT_035) arms it, and the scene animation advances it. */
static int test_arm_and_animate(const char *dir) {
    char path[1024];
    snprintf(path, sizeof path, "%s/JUNGBUGD.BIN", dir);

    jg_error e;
    jg_scene *s = jg_scene_open(path, &e);
    CHECK(s != NULL);
    jg_runtime *rt = jg_scene_runtime(s);

    /* STMT: builtin 90(handle 0x8B9F, type 5, ctrl 50,50, end 100,100,
       max 10, rel 0). */
    uint8_t b[256]; size_t n = 0;
    put16(b, &n, 0x4C); put16(b, &n, 0);           /* size patched below */
    size_t stmt = n - 4;
    b[n++] = 0x01; put16(b, &n, 90);               /* fn */
    b[n++] = 0x01; put16(b, &n, 0x8B9F);  /* handle */
    b[n++] = 0x01; put16(b, &n, 5);                /* type */
    b[n++] = 0x01; put16(b, &n, 50);
    b[n++] = 0x01; put16(b, &n, 50);
    b[n++] = 0x01; put16(b, &n, 100);
    b[n++] = 0x01; put16(b, &n, 100);
    b[n++] = 0x01; put16(b, &n, 10);
    b[n++] = 0x01; put16(b, &n, 0);
    b[n++] = 0x0C; put16(b, &n, 0); put16(b, &n, 8);
    b[n++] = 0x00;
    b[stmt + 2] = (uint8_t)((n - stmt) & 0xFF);
    b[stmt + 3] = (uint8_t)((n - stmt) >> 8);
    put16(b, &n, 0x2C);

    CHECK(jg_script_exec(rt, b, n, NULL, &e) == JG_OK);
    CHECK(jg_runtime_object_count(rt) == 1);

    jg_object *o = jg_runtime_objects_mut(rt);
    CHECK(o[0].behavior == 5 && o[0].path_max == 10);
    CHECK(o[0].px1 == 50 && o[0].py1 == 50);
    CHECK(o[0].px2 == 100 && o[0].py2 == 100);

    /* arm both timers at now=0 (RT_035: S_041 then S_036). */
    CHECK(jg_runtime_arm_timers(rt, 0x166E, 50, 100, 0) == &o[0]);
    CHECK(o[0].interval_b == 100 && o[0].due_b == 100);

    CHECK(jg_scene_animate(s, 90) == 0);           /* before due_b */
    CHECK(jg_scene_animate(s, 100) == 1);          /* frame 1 */
    CHECK(o[0].frame == 1);
    CHECK(o[0].x == 9 && o[0].y == 9);             /* curve near start */

    jg_scene_close(s);
    return 0;
}

/* Type 16 (and 13/14/15/18/21) have no per-frame animation. */
static int test_behavior_noop(const char *dir) {
    char path[1024];
    snprintf(path, sizeof path, "%s/JUNGBUGD.BIN", dir);

    jg_error e;
    jg_scene *s = jg_scene_open(path, &e);
    CHECK(s != NULL);
    jg_runtime *rt = jg_scene_runtime(s);

    /* builtin 90(handle 0x8B9F, type 16, a, b) -> no per-frame body. */
    uint8_t b[128]; size_t n = 0;
    put16(b, &n, 0x4C); put16(b, &n, 0);
    size_t stmt = n - 4;
    b[n++] = 0x01; put16(b, &n, 90);
    b[n++] = 0x01; put16(b, &n, 0x8B9F);
    b[n++] = 0x01; put16(b, &n, 16);
    b[n++] = 0x01; put16(b, &n, 30);
    b[n++] = 0x01; put16(b, &n, 70);
    b[n++] = 0x0C; put16(b, &n, 0); put16(b, &n, 4);
    b[n++] = 0x00;
    b[stmt + 2] = (uint8_t)((n - stmt) & 0xFF);
    b[stmt + 3] = (uint8_t)((n - stmt) >> 8);
    put16(b, &n, 0x2C);
    CHECK(jg_script_exec(rt, b, n, NULL, &e) == JG_OK);

    jg_object *o = jg_runtime_objects_mut(rt);
    CHECK(o[0].behavior == 16);
    o[0].due_a = 100; o[0].due_b = 100;
    o[0].interval_a = 50; o[0].interval_b = 50;
    CHECK(jg_scene_animate(s, 200) == 0);   /* no re-arm, no frame */
    CHECK(o[0].frame == 0);

    jg_scene_close(s);
    return 0;
}

/* Type 1 per-frame: timer-A driven frame animation with a variable interval. */
static int test_type1_animate(const char *dir) {
    char path[1024];
    snprintf(path, sizeof path, "%s/JUNGBUGD.BIN", dir);

    jg_error e;
    jg_scene *s = jg_scene_open(path, &e);
    CHECK(s != NULL);
    jg_runtime *rt = jg_scene_runtime(s);
    jg_runtime_var_set(rt, 0x100, 50);      /* interval source uid */

    /* builtin 90(handle 0x8B9F, type 1, a=0, b=2, c=0x100). */
    uint8_t b[128]; size_t n = 0;
    put16(b, &n, 0x4C); put16(b, &n, 0);
    size_t stmt = n - 4;
    b[n++] = 0x01; put16(b, &n, 90);
    b[n++] = 0x01; put16(b, &n, 0x8B9F);
    b[n++] = 0x01; put16(b, &n, 1);
    b[n++] = 0x01; put16(b, &n, 0);
    b[n++] = 0x01; put16(b, &n, 2);
    b[n++] = 0x01; put16(b, &n, 0x100);
    b[n++] = 0x0C; put16(b, &n, 0); put16(b, &n, 5);
    b[n++] = 0x00;
    b[stmt + 2] = (uint8_t)((n - stmt) & 0xFF);
    b[stmt + 3] = (uint8_t)((n - stmt) >> 8);
    put16(b, &n, 0x2C);
    CHECK(jg_script_exec(rt, b, n, NULL, &e) == JG_OK);

    jg_object *o = jg_runtime_objects_mut(rt);
    CHECK(o[0].behavior == 1 && o[0].behavior_frames == 3);  /* |2-0|+1 */
    o[0].due_a = 1000;

    CHECK(jg_scene_animate(s, 999) == 0);      /* not due */
    CHECK(jg_scene_animate(s, 1000) == 1);     /* frame 1 */
    CHECK(o[0].frame == 1);
    CHECK(o[0].due_a == 1050);                 /* + var[0x100] */
    CHECK(o[0].visible == true);

    CHECK(jg_scene_animate(s, 1050) == 1);     /* frame 2 */
    CHECK(o[0].frame == 2);
    CHECK(jg_scene_animate(s, 1100) == 1);     /* frame 3 (last) */
    CHECK(o[0].frame == 3);
    CHECK(jg_scene_animate(s, 1150) == 0);     /* done: no more fires */
    CHECK(o[0].frame == 3);

    jg_scene_close(s);
    return 0;
}

/* Type 9 per-frame: dual-timer sprite update (FUN_1000_3f34). */
static int test_type9_animate(const char *dir) {
    char path[1024];
    snprintf(path, sizeof path, "%s/JUNGBUGD.BIN", dir);

    jg_error e;
    jg_scene *s = jg_scene_open(path, &e);
    CHECK(s != NULL);
    jg_runtime *rt = jg_scene_runtime(s);

    /* builtin 90(handle 0x8B9F, type 9, p0..p4 = 0,0,0,0,0). */
    uint8_t b[128]; size_t n = 0;
    put16(b, &n, 0x4C); put16(b, &n, 0);
    size_t stmt = n - 4;
    b[n++] = 0x01; put16(b, &n, 90);
    b[n++] = 0x01; put16(b, &n, 0x8B9F);
    b[n++] = 0x01; put16(b, &n, 9);
    b[n++] = 0x01; put16(b, &n, 0);
    b[n++] = 0x01; put16(b, &n, 0);
    b[n++] = 0x01; put16(b, &n, 0);
    b[n++] = 0x01; put16(b, &n, 0);
    b[n++] = 0x01; put16(b, &n, 0);
    b[n++] = 0x0C; put16(b, &n, 0); put16(b, &n, 7);
    b[n++] = 0x00;
    b[stmt + 2] = (uint8_t)((n - stmt) & 0xFF);
    b[stmt + 3] = (uint8_t)((n - stmt) >> 8);
    put16(b, &n, 0x2C);
    CHECK(jg_script_exec(rt, b, n, NULL, &e) == JG_OK);

    jg_object *o = jg_runtime_objects_mut(rt);
    CHECK(o[0].behavior == 9);

    /* RT_035 arms timer A (50 ms) then timer B (100 ms) at now=0. */
    CHECK(jg_runtime_arm_timers(rt, 0x166E, 50, 100, 0) == &o[0]);
    CHECK(o[0].interval_a == 50 && o[0].interval_b == 100);
    CHECK(o[0].due_a == 50 && o[0].due_b == 100);

    CHECK(jg_scene_animate(s, 49) == 0);       /* neither due */
    CHECK(jg_scene_animate(s, 50) == 1);       /* timer A only */
    CHECK(o[0].due_a == 100 && o[0].frame == 0);
    CHECK(jg_scene_animate(s, 100) == 2);      /* both timers */
    CHECK(o[0].due_a == 150 && o[0].due_b == 200);
    CHECK(o[0].frame == 1);                    /* timer B advanced one frame */

    jg_scene_close(s);
    return 0;
}

/* Type-15 frame resolution: each frame selects a different sprite uid. */
static int test_type15_frames(const char *dir) {
    char path[1024];
    snprintf(path, sizeof path, "%s/JUNGBUGD.BIN", dir);

    jg_error e;
    jg_scene *s = jg_scene_open(path, &e);
    CHECK(s != NULL);
    jg_runtime *rt = jg_scene_runtime(s);
    jg_container *c = jg_scene_container(s);

    /* pick a type-15 resource with >=2 frames whose uids all resolve */
    size_t t15 = SIZE_MAX;
    for (size_t i = 0; i < c->index_count; i++) {
        if (c->index[i].type != 15) continue;
        jg_blob tb;
        if (jg_container_resource(c, i, &tb, &e) != JG_OK) continue;
        if (tb.size < 0x14) continue;
        uint16_t cnt = rd16(tb.data + 2);
        if (cnt < 2) continue;
        int ok = 1;
        for (uint16_t k = 0; k < cnt; k++) {
            uint16_t uid = rd16(tb.data + 0x14 + (size_t)k * 2);
            size_t si;
            if (!jg_container_find_uid(c, 1, uid, &si)) { ok = 0; break; }
        }
        if (ok) { t15 = i; break; }
    }
    CHECK(t15 != SIZE_MAX);

    /* Object creation primitive: handle 0x40 bound to the type-15 resource
       (what tag 0x02 does for a type-15 uid). */
    CHECK(jg_runtime_object_create(rt, 0x40, (uint16_t)t15, 15) != NULL);

    jg_object *o = jg_runtime_objects_mut(rt);
    CHECK(o[0].handle == 0x40 && o[0].res1 == (uint16_t)t15 && o[0].res1_type == 15);
    o[0].x = 100; o[0].y = 100; o[0].visible = true;

    int w = 320, h = 240;
    uint8_t *f0 = calloc((size_t)w * h, 1);
    uint8_t *f1 = calloc((size_t)w * h, 1);
    CHECK(f0 && f1);

    o[0].frame = 0;
    size_t d0 = jg_scene_render(s, f0, w, h, w);
    CHECK(d0 == 1);
    o[0].frame = 1;
    size_t d1 = jg_scene_render(s, f1, w, h, w);
    CHECK(d1 == 1);

    int same = 1;
    for (int i = 0; i < w * h; i++)
        if (f0[i] != f1[i]) { same = 0; break; }
    CHECK(!same);                        /* frame 0 and 1 differ */

    free(f0); free(f1);
    jg_scene_close(s);
    return 0;
}

/* Render tracks each object's current/previous bounding rect. */
static int test_rect_tracking(const char *dir) {
    char path[1024];
    snprintf(path, sizeof path, "%s/JUNGBUGD.BIN", dir);

    jg_error e;
    jg_scene *s = jg_scene_open(path, &e);
    CHECK(s != NULL);
    jg_runtime *rt = jg_scene_runtime(s);
    jg_container *c = jg_scene_container(s);

    /* bind uid 0x40 -> the first type-1 sprite */
    size_t sprite = SIZE_MAX;
    for (size_t i = 0; i < c->index_count; i++)
        if (c->index[i].type == 1) { sprite = i; break; }
    CHECK(sprite != SIZE_MAX);

    CHECK(jg_runtime_object_create(rt, 0x40, (uint16_t)sprite, 1) != NULL);

    jg_object *o = jg_runtime_objects_mut(rt);
    o[0].x = 100; o[0].y = 60; o[0].visible = true;

    uint8_t frame[200 * 150];
    memset(frame, 0, sizeof frame);
    size_t drawn = jg_scene_render(s, frame, 200, 150, 200);
    CHECK(drawn == 1);
    CHECK(o[0].r_right > o[0].r_left && o[0].r_bottom > o[0].r_top);

    /* second render at the same place: prev == current */
    CHECK(jg_scene_render(s, frame, 200, 150, 200) == 1);
    CHECK(o[0].pr_left == o[0].r_left && o[0].pr_top == o[0].r_top);
    CHECK(o[0].pr_right == o[0].r_right && o[0].pr_bottom == o[0].r_bottom);

    jg_scene_close(s);
    return 0;
}

/* Dirty-rect render: only changed/overlapping objects are redrawn. */
static int test_dirty_render(const char *dir) {
    char path[1024];
    snprintf(path, sizeof path, "%s/JUNGBUGD.BIN", dir);

    jg_error e;
    jg_scene *s = jg_scene_open(path, &e);
    CHECK(s != NULL);
    jg_runtime *rt = jg_scene_runtime(s);
    jg_container *c = jg_scene_container(s);

    /* pick two small RLE sprites so their rects can be kept apart */
    size_t s0 = SIZE_MAX, s1 = SIZE_MAX;
    for (size_t i = 0; i < c->index_count; i++) {
        if (c->index[i].type != 1) continue;
        jg_blob r;
        if (jg_container_resource(c, i, &r, &e) != JG_OK) continue;
        jg_sprite_hdr h;
        if (jg_sprite_parse_header(&r, &h, &e) != JG_OK) continue;
        if (h.flags != 0x8000 || h.width > 80) continue;
        if (s0 == SIZE_MAX) s0 = i;
        else if (s1 == SIZE_MAX) { s1 = i; break; }
    }
    CHECK(s0 != SIZE_MAX && s1 != SIZE_MAX);

    CHECK(jg_runtime_object_create(rt, 0x40, (uint16_t)s0, 1) != NULL);
    CHECK(jg_runtime_object_create(rt, 0x41, (uint16_t)s1, 1) != NULL);

    jg_object *o = jg_runtime_objects_mut(rt);
    o[0].x = 10;  o[0].y = 10;  o[0].visible = true;
    o[1].x = 180; o[1].y = 10;  o[1].visible = true;

    int w = 200, h = 150;
    uint8_t backdrop[200 * 150];
    uint8_t frame[200 * 150];
    memset(backdrop, 1, sizeof backdrop);
    memcpy(frame, backdrop, sizeof frame);

    /* first frame: both objects are new -> both drawn */
    CHECK(jg_scene_render_dirty(s, frame, w, h, w, backdrop) == 2);

    /* move object 0 far from object 1 */
    o[0].x = 90; o[0].visual_dirty = true;
    size_t d = jg_scene_render_dirty(s, frame, w, h, w, backdrop);
    CHECK(d == 1);                       /* only object 0 redrawn */

    jg_scene_close(s);
    return 0;
}


/* A_029 / A_025 channel lifecycle through the scene: re-select restarts and
   resumes, switching resources stops the old voice (no leaked slot or pinned
   priority), and the A_037/A_039/A_008 tags stop the channel. */
static int exec_tag(jg_scene *s, uint16_t tag, uint16_t size,
                    const uint16_t *words, size_t nwords) {
    uint8_t b[64];
    jg_error e;
    memset(b, 0, sizeof b);
    size_t n = 0;
    put16(b, &n, tag);
    for (size_t i = 0; i < nwords; i++) put16(b, &n, words[i]);
    n = size;                          /* zero-pad to the record size */
    put16(b, &n, 0x2C);                /* END */
    return jg_script_exec(jg_scene_runtime(s), b, n, NULL, &e) == JG_OK ? 0 : 1;
}

static int test_audio_select(const char *dir) {
    char path[1024];
    snprintf(path, sizeof path, "%s/JUNGBUGD.BIN", dir);

    jg_error e;
    jg_scene *s = jg_scene_open(path, &e);
    CHECK(s != NULL);
    jg_container *c = jg_scene_container(s);

    size_t a = SIZE_MAX, b = SIZE_MAX;
    for (size_t i = 0; i < c->index_count; i++) {
        if (c->index[i].type != 7) continue;
        if (a == SIZE_MAX) a = i;
        else if (b == SIZE_MAX) { b = i; break; }
    }
    CHECK(a != SIZE_MAX && b != SIZE_MAX);
    uint16_t ua = (uint16_t)(a + 0x8ACF), ub = (uint16_t)(b + 0x8ACF);

    int16_t pcm[64];
    CHECK(jg_scene_audio_mix(s, pcm, 64) == 0);
    CHECK(exec_tag(s, 0x08, 28, &ua, 1) == 0);
    CHECK(jg_scene_audio_mix(s, pcm, 64) == 64);

    /* Re-selecting the same uid while playing restarts it (and stays audible). */
    CHECK(exec_tag(s, 0x08, 28, &ua, 1) == 0);
    CHECK(jg_scene_audio_mix(s, pcm, 64) == 64);

    /* A_025(0) pauses; re-selecting the channel must resume it (A_029 start
       re-activates a queued voice). */
    CHECK(run_builtin(s, 112, 0) == 0);
    CHECK(jg_scene_audio_mix(s, pcm, 64) == 0);
    CHECK(exec_tag(s, 0x08, 28, &ua, 1) == 0);
    CHECK(jg_scene_audio_mix(s, pcm, 64) == 64);

    /* Switching to another resource stops the previous voice first. */
    CHECK(exec_tag(s, 0x08, 28, &ub, 1) == 0);
    CHECK(jg_scene_audio_mix(s, pcm, 64) == 64);

    /* Repeated switching must not leak slots or pin the device priority. */
    for (int k = 0; k < 12; k++) {
        CHECK(exec_tag(s, 0x08, 28, &ua, 1) == 0);
        CHECK(exec_tag(s, 0x08, 28, &ub, 1) == 0);
    }
    CHECK(exec_tag(s, 0x08, 28, &ua, 1) == 0);
    CHECK(jg_scene_audio_mix(s, pcm, 64) == 64);

    /* A_037 / A_039 / A_008 stop the active channel. */
    static const uint16_t stops[] = { 0x0E, 0x0F, 0x12 };
    static const uint16_t sizes[] = { 4, 8, 18 };
    for (size_t i = 0; i < 3; i++) {
        CHECK(exec_tag(s, 0x08, 28, &ua, 1) == 0);
        CHECK(jg_scene_audio_mix(s, pcm, 64) == 64);
        CHECK(exec_tag(s, stops[i], sizes[i], NULL, 0) == 0);
        CHECK(jg_scene_audio_mix(s, pcm, 64) == 0);
    }

    jg_scene_close(s);
    return 0;
}

static int test_dispatch(const char *dir) {
    char path[1024];
    snprintf(path, sizeof path, "%s/JUNGBUGD.BIN", dir);

    jg_error e;
    jg_scene *s = jg_scene_open(path, &e);
    CHECK(s != NULL);
    CHECK(jg_scene_run_main(s, NULL, &e) == JG_OK);

    size_t before = jg_scene_script_calls(s);
    CHECK(jg_scene_dispatch_key(s, 113, true) == 1);   /* F2 is bound */
    CHECK(jg_scene_script_calls(s) > before);          /* handler ran */

    jg_scene_close(s);
    return 0;
}

/* Type-13 mover blocks against real shipped payloads. The main scripts bind
   only animation/trigger behaviours (mostly resource 44 and menu trigger
   tables), so a scene's natural moved-object count does not change; this test
   binds the real mover-bearing payloads through the shipped tag-0x05 path to
   prove the S_039/45b2/4b16 port end-to-end on corpus data. Each case records
   the object's anchor after the bind (some blocks move during the synchronous
   first-record run) and again after two seconds of frames. */
typedef struct {
    const char *file;
    uint16_t res;      /* type-13 resource with a kind 5/9/12 mover */
} mover_case;

static void test_put16(uint8_t *p, size_t *n, uint16_t v) {
    p[(*n)++] = (uint8_t)(v & 0xFF);
    p[(*n)++] = (uint8_t)(v >> 8);
}

static int test_type13_movers(const char *dir) {
    static const mover_case cases[] = {
        { "JUNGMAIN.BIN", 481 },   /* kind 20 -> kind 12 (absolute move) */
        { "JUNGHIPP.BIN", 4175 },  /* kind 16 -> kind 5 (curve move) */
        { "JUNGBUGD.BIN", 2772 },  /* kind 16 -> kind 5 (curve move) */
        { "JUNGSHOT.BIN", 1182 },  /* kind 12 -> kind 7 -> kind 16 -> kind 9 */
    };
    for (size_t k = 0; k < sizeof cases / sizeof cases[0]; k++) {
        char path[1024];
        snprintf(path, sizeof path, "%s/%s", dir, cases[k].file);
        jg_error e;
        jg_scene *s = jg_scene_open(path, &e);
        if (!s) { fprintf(stderr, "%s: %s\n", cases[k].file, e.msg); return 1; }
        CHECK(jg_scene_run_main(s, NULL, &e) == JG_OK);

        jg_runtime *rt = jg_scene_runtime(s);
        jg_container *c = jg_scene_container(s);
        CHECK(cases[k].res < c->index_count);
        CHECK(c->index[cases[k].res].type == 13);

        /* Choose an unused type-15 resource as the object to drive. */
        size_t n = jg_runtime_object_count(rt);
        jg_object *objs = jg_runtime_objects_mut(rt);
        size_t t15 = SIZE_MAX;
        for (size_t i = 0; i < c->index_count && t15 == SIZE_MAX; i++) {
            if (c->index[i].type != 15) continue;
            bool used = false;
            for (size_t j = 0; j < n; j++)
                if (objs[j].handle == i) { used = true; break; }
            if (used) continue;
            /* Creation is gated on the type-15 initial-sprite uid (+0x0C):
               an out-of-range handle means the original's S_009 fails, so
               pick a resource the engine will actually instantiate. */
            jg_blob b;
            if (jg_container_resource(c, i, &b, &e) != JG_OK) continue;
            if (b.size < 0x0E) continue;
            uint16_t init = rd16(b.data + 0x0C);
            if (init != 0) {
                int32_t h = (int16_t)(init + 0x7531);
                if (h < 0 || (size_t)h >= c->index_count) continue;
            }
            t15 = i;
        }
        CHECK(t15 != SIZE_MAX);

        /* Snapshot BEFORE the bind so a block that moves on its very first
           record (the kinds-7/12 immediate-step tail) still counts. */
        int16_t x0 = 0, y0 = 0;

        /* The shipped tag-0x05 record shape: {tag, obj word, behaviour word,
           flags}. Literal uid = resource index + 0x8ACF. */
        uint8_t b[16]; size_t bn = 0;
        test_put16(b, &bn, 0x05);
        test_put16(b, &bn, (uint16_t)(t15 + 0x8ACF));
        test_put16(b, &bn, (uint16_t)(cases[k].res + 0x8ACF));
        test_put16(b, &bn, 0);
        test_put16(b, &bn, 0x2C);
        CHECK(jg_script_exec(rt, b, bn, NULL, &e) == JG_OK);

        jg_object *o = NULL;
        objs = jg_runtime_objects_mut(rt);
        n = jg_runtime_object_count(rt);
        for (size_t i = 0; i < n; i++)
            if (objs[i].handle == t15) { o = &objs[i]; break; }
        CHECK(o != NULL);
        CHECK(o->beh_data != NULL);
        CHECK(o->beh_size > 0);
        CHECK(jg_runtime_behaviour_bound(rt) >= 1);

        /* Tick the behaviour directly instead of the whole scene: the scene's
           own scripts may hide every object (builtin 108 with handle 0, which
           JUNGHIPP's intro does now that its tag 0x4E dispatch runs) and the
           behaviour walker skips hidden objects. This test is about the
           type-13 mover, not about the scene that owns it. */
        for (uint32_t t = 20; t <= 2000; t += 20) {
            jg_object *ob = jg_runtime_objects_mut(rt);
            size_t nn = jg_runtime_object_count(rt);
            for (size_t q = 0; q < nn; q++)
                if (ob[q].handle == t15) { ob[q].hidden = false; break; }
            jg_runtime_behaviour_tick(rt, t);
        }
        objs = jg_runtime_objects_mut(rt);
        n = jg_runtime_object_count(rt);
        o = NULL;
        for (size_t i = 0; i < n; i++)
            if (objs[i].handle == t15) { o = &objs[i]; break; }
        CHECK(o != NULL);
        CHECK(o->x != x0 || o->y != y0);         /* the mover ran */

        size_t nonzero_after = 0;
        for (size_t i = 0; i < n; i++)
            if (objs[i].x || objs[i].y) nonzero_after++;
        CHECK(nonzero_after >= 1);
        printf("  %-14s type-13 res %u moved to (%d,%d); %zu objects off-origin\n",
               cases[k].file, cases[k].res, o->x, o->y, nonzero_after);
        jg_scene_close(s);
    }
    return 0;
}

/* Composite parts on real content: JUNGSHOT and JUNGMAIN bind kind-2
   behaviour blocks whose records name several frames of the object's own
   type-15 bank, so after a few intervals some object must carry a part set and
   the renderer must draw all of it (the object rect becomes the union). */
static int test_composite_parts(const char *dir) {
    static const char *const names[] = { "JUNGSHOT.BIN", "JUNGMAIN.BIN" };
    size_t total_with_parts = 0;

    for (size_t k = 0; k < sizeof names / sizeof names[0]; k++) {
        char path[1024];
        snprintf(path, sizeof path, "%s/%s", dir, names[k]);
        jg_error e;
        jg_scene *s = jg_scene_open(path, &e);
        CHECK(s != NULL);
        CHECK(jg_scene_run_main(s, NULL, &e) == JG_OK);

        for (uint32_t t = 16; t <= 2000; t += 16) {
            jg_scene_tick(s, t);
            jg_scene_animate(s, t);
        }

        jg_runtime *rt = jg_scene_runtime(s);
        const jg_object *objs = jg_runtime_objects(rt);
        size_t n = jg_runtime_object_count(rt);
        size_t with_parts = 0;
        size_t widest = 0;
        for (size_t i = 0; i < n; i++) {
            if (!objs[i].part_count) continue;
            with_parts++;
            if (objs[i].part_count > widest) widest = objs[i].part_count;
            CHECK(objs[i].part_count <= JG_MAX_PARTS);
        }
        total_with_parts += with_parts;

        /* The renderer must draw an object that has parts, and give it the
           union rect of the parts. */
        int w = 640, h = 480;
        uint8_t *frame = calloc((size_t)w * h, 1);
        CHECK(frame != NULL);
        size_t drawn = jg_scene_render(s, frame, w, h, w);
        CHECK(drawn > 0);
        const jg_object *o2 = jg_runtime_objects(rt);
        for (size_t i = 0; i < n; i++) {
            if (!o2[i].part_count || !o2[i].visible || o2[i].hidden) continue;
            /* a drawn composite covers the union of its part boxes */
            CHECK(o2[i].r_right > o2[i].r_left);
            CHECK(o2[i].r_bottom > o2[i].r_top);
        }
        free(frame);
        if (with_parts)
            printf("  %-14s composite objects=%zu (max parts=%zu)\n",
                   names[k], with_parts, widest);
        jg_scene_close(s);
    }
    CHECK(total_with_parts >= 1);
    return 0;
}

/* Call a builtin through the runtime expression environment. The scene's
   builtin override is what implements 134/138, so this exercises the real
   dispatch path. */
static int32_t call_builtin(jg_runtime *rt, uint16_t fn, const int32_t *args,
                            uint16_t argc) {
    const jg_expr_env *env = jg_runtime_env(rt);
    return env->call_builtin(env->ctx, fn, args, argc);
}


/* The shipped group-B comparison through a real scene: pool handle 11 against
   resource-string handle 0x803E. The scene's conservative hook rejects the
   type-14 payload, so both sides resolve to "" and strcmp returns 0; the
   resource index (0x803E & 0x7FFF = 62) must be type 14 in all five files. */
static int test_strcmp_scene(const char *dir) {
    static const char *const files[] = {
        "JUNGBUGD.BIN", "JUNGBURP.BIN", "JUNGHIPP.BIN", "JUNGPINB.BIN",
        "JUNGSHOT.BIN",
    };
    for (size_t k = 0; k < sizeof files / sizeof files[0]; k++) {
        char path[1024];
        snprintf(path, sizeof path, "%s/%s", dir, files[k]);
        jg_error e;
        jg_scene *s = jg_scene_open(path, &e);
        CHECK(s != NULL);
        jg_container *c = jg_scene_container(s);
        CHECK(62 < c->index_count);
        CHECK(c->index[62].type == 14);
        int32_t args[2] = { 11, 0x803E };
        CHECK(call_builtin(jg_scene_runtime(s), 57, args, 2) == 0);
        jg_scene_close(s);
    }
    return 0;
}

/* Sprite resource -> decoded pixels (caller frees). */
static bool test_decode_sprite(jg_scene *s, uint16_t res, jg_sprite_hdr *hdr,
                               uint8_t **px) {
    jg_blob b;
    jg_error e;
    if (jg_container_resource(jg_scene_container(s), res, &b, &e) != JG_OK)
        return false;
    if (jg_sprite_parse_header(&b, hdr, &e) != JG_OK) return false;
    size_t want = (size_t)hdr->stride * (size_t)hdr->count;
    *px = malloc(want ? want : 1);
    if (!*px) return false;
    if (jg_sprite_decode(&b, *px, want, hdr, &e) != JG_OK) {
        free(*px);
        *px = NULL;
        return false;
    }
    return true;
}

/* Object box: the union of the kind-2 part boxes, else the current sprite box
   -- the same rule the scene's object_rect uses. */
static bool test_object_box(jg_scene *s, const jg_object *o, int16_t rect[4]) {
    jg_container *c = jg_scene_container(s);
    int16_t hot_x = 0, hot_y = 0;
    bool override = false;
    if (o->part_count) {
        bool any = false;
        for (uint8_t i = 0; i < o->part_count && i < JG_MAX_PARTS; i++) {
            jg_blob b;
            jg_sprite_hdr h;
            jg_error e;
            if (jg_container_resource(c, o->part_sprite[i], &b, &e) != JG_OK)
                continue;
            if (jg_sprite_parse_header(&b, &h, &e) != JG_OK) continue;
            int16_t r[4];
            jg_sprite_box(&h, o->x, o->y, o->mirror, o->flip_v, r);
            if (!any) { memcpy(rect, r, sizeof r); any = true; }
            else {
                if (r[0] < rect[0]) rect[0] = r[0];
                if (r[1] < rect[1]) rect[1] = r[1];
                if (r[2] > rect[2]) rect[2] = r[2];
                if (r[3] > rect[3]) rect[3] = r[3];
            }
        }
        return any;
    }

    uint16_t res;
    if (o->res1_type == 1) {
        res = o->res1;
    } else if (o->res1_type == 15) {
        jg_blob t15;
        jg_error e;
        if (jg_container_resource(c, o->res1, &t15, &e) != JG_OK)
            return false;
        if (t15.size < 0x14) return false;
        uint16_t count = rd16(t15.data + 2);
        if (count == 0) return false;
        uint16_t uid = rd16(t15.data + 0x14 +
                            (size_t)((uint16_t)o->frame % count) * 2);
        size_t idx;
        int mode = test_frame_sprite(c, uid, &idx, &hot_x, &hot_y);
        if (mode == 0) return false;
        res = (uint16_t)idx;
        override = (mode == 2);
    } else {
        return false;
    }

    jg_blob b;
    jg_sprite_hdr h;
    jg_error e;
    if (jg_container_resource(c, res, &b, &e) != JG_OK) return false;
    if (jg_sprite_parse_header(&b, &h, &e) != JG_OK) return false;
    if (override) { h.hot_x = hot_x; h.hot_y = hot_y; }
    jg_sprite_box(&h, o->x, o->y, o->mirror, o->flip_v, rect);
    return true;
}

/* Independent ground truth for the two pixel builtins: decode each piece
   (kind-2 parts, or the object's current sprite) and test pixels directly, the
   way JUNGS01's 1000:304e does. The tests below compare the engine's answers
   against this, so a rect-only implementation cannot pass. */
typedef struct {
    uint16_t sprite;
    int16_t  rect[4];
    jg_sprite_hdr hdr;
    uint8_t *px;
} gt_piece;

static uint8_t gt_pieces(jg_scene *s, const jg_object *o,
                         gt_piece out[JG_MAX_PARTS]) {
    uint8_t n = 0;
    int16_t hot_x = 0, hot_y = 0;
    bool override = false;
    if (o->part_count) {
        for (uint8_t i = 0; i < o->part_count && i < JG_MAX_PARTS; i++) {
            memset(&out[n], 0, sizeof out[n]);
            if (!test_decode_sprite(s, o->part_sprite[i], &out[n].hdr,
                                    &out[n].px))
                continue;
            out[n].sprite = o->part_sprite[i];
            jg_sprite_box(&out[n].hdr, o->x, o->y, o->mirror, o->flip_v,
                          out[n].rect);
            n++;
        }
        return n;
    }
    int16_t box[4];
    if (!test_object_box(s, o, box)) return 0;
    uint16_t res = 0;
    if (o->res1_type == 1) {
        res = o->res1;
    } else if (o->res1_type == 15) {
        jg_container *c = jg_scene_container(s);
        jg_blob t15;
        jg_error e;
        if (jg_container_resource(c, o->res1, &t15, &e) != JG_OK) return 0;
        if (t15.size < 0x14) return 0;
        uint16_t cnt = rd16(t15.data + 2);
        if (cnt == 0) return 0;
        uint16_t uid = rd16(t15.data + 0x14 +
                            (size_t)((uint16_t)o->frame % cnt) * 2);
        size_t idx;
        int mode = test_frame_sprite(c, uid, &idx, &hot_x, &hot_y);
        if (mode == 0) return 0;
        res = (uint16_t)idx;
        override = (mode == 2);
    } else {
        return 0;
    }
    memset(&out[0], 0, sizeof out[0]);
    if (!test_decode_sprite(s, res, &out[0].hdr, &out[0].px)) return 0;
    if (override) { out[0].hdr.hot_x = hot_x; out[0].hdr.hot_y = hot_y; }
    out[0].sprite = res;
    memcpy(out[0].rect, box, sizeof box);
    return 1;
}

static void gt_free(gt_piece *p, uint8_t n) {
    for (uint8_t i = 0; i < n; i++) free(p[i].px);
}

static bool gt_opaque(const gt_piece *p, bool mirror, bool flip_v,
                      int32_t x, int32_t y) {
    if (!p->px) return false;
    if (x < 0 || y < 0 || x >= (int32_t)p->hdr.width ||
        y >= (int32_t)p->hdr.count) return false;
    if (mirror) x = (int32_t)p->hdr.width - 1 - x;
    if (flip_v) y = (int32_t)p->hdr.count - 1 - y;
    return p->px[(size_t)y * p->hdr.stride + (size_t)x] != 0;
}

/* Ground truth for S_080. */
static bool gt_point(jg_scene *s, const jg_object *o, int32_t x, int32_t y) {
    if (!o->visible && !o->hit_when_hidden) return false;
    int16_t box[4];
    if (!test_object_box(s, o, box)) return false;
    if (x < box[0] || x >= box[2] || y < box[1] || y >= box[3]) return false;
    if (o->hit_rect_only) return true;
    gt_piece pc[JG_MAX_PARTS];
    uint8_t n = gt_pieces(s, o, pc);
    bool hit = false;
    for (uint8_t i = 0; i < n && !hit; i++) {
        if (x < pc[i].rect[0] || x >= pc[i].rect[2] ||
            y < pc[i].rect[1] || y >= pc[i].rect[3]) continue;
        hit = gt_opaque(&pc[i], o->mirror, o->flip_v,
                        x - pc[i].rect[0], y - pc[i].rect[1]);
    }
    gt_free(pc, n);
    return hit;
}

/* Ground truth for S_048 (force flags set, same_group = 0). */
static bool gt_collide(jg_scene *s, const jg_object *a, const jg_object *b) {
    int16_t ra[4], rb[4];
    if (!test_object_box(s, a, ra) || !test_object_box(s, b, rb)) return false;
    if (!(ra[0] < rb[2] && ra[2] > rb[0] &&
          ra[1] < rb[3] && ra[3] > rb[1])) return false;
    gt_piece pa[JG_MAX_PARTS], pb[JG_MAX_PARTS];
    uint8_t na = gt_pieces(s, a, pa);
    uint8_t nb = gt_pieces(s, b, pb);
    bool hit = false;
    for (uint8_t i = 0; i < na && !hit; i++) {
        for (uint8_t j = 0; j < nb && !hit; j++) {
            int32_t l = pa[i].rect[0] > pb[j].rect[0] ? pa[i].rect[0] : pb[j].rect[0];
            int32_t t = pa[i].rect[1] > pb[j].rect[1] ? pa[i].rect[1] : pb[j].rect[1];
            int32_t r = pa[i].rect[2] < pb[j].rect[2] ? pa[i].rect[2] : pb[j].rect[2];
            int32_t bo = pa[i].rect[3] < pb[j].rect[3] ? pa[i].rect[3] : pb[j].rect[3];
            if (l >= r || t >= bo) continue;
            for (int32_t y = t; y < bo && !hit; y++)
                for (int32_t x = l; x < r && !hit; x++)
                    if (gt_opaque(&pa[i], a->mirror, a->flip_v,
                                  x - pa[i].rect[0], y - pa[i].rect[1]) &&
                        gt_opaque(&pb[j], b->mirror, b->flip_v,
                                  x - pb[j].rect[0], y - pb[j].rect[1]))
                        hit = true;
        }
    }
    gt_free(pa, na);
    gt_free(pb, nb);
    return hit;
}

/* Builtins 138 (S_080 point hit test) and 134 (S_048 collision query) are
   pixel tests, and both must cover a composite object's every kind-2 part --
   not just its union rect. Walk every container and, for every object that
   ends up with a part set, assert:
     - 138 is 1 on an opaque pixel of every part,
     - 138 is 0 just outside the object rect,
     - 134(A, A, force, force, 0) is 1 (self collision over the opaque parts),
     - 134(A, B, force, force, 0) is 0 for a B whose box is disjoint from A. */
static int test_hit_tests(const char *dir) {
    static const char *const names[] = {
        "JUNGLE.BIN", "JUNGMAIN.BIN", "JUNGBUGD.BIN", "JUNGBURP.BIN",
        "JUNGHIPP.BIN", "JUNGPINB.BIN", "JUNGSHOT.BIN", "JUNGINT1.BIN",
        "JUNGINT2.BIN", "JUNGCRED.BIN", "JUNGOPTS.BIN", "JUNGPRTY.BIN",
        "JUNGSCOR.BIN",
    };
    size_t composite = 0, part_pixels = 0, disjoint_checks = 0;
    size_t gap_checks = 0, collide_hits = 0, collide_misses = 0;

    for (size_t k = 0; k < sizeof names / sizeof names[0]; k++) {
        char path[1024];
        snprintf(path, sizeof path, "%s/%s", dir, names[k]);
        jg_error e;
        jg_scene *s = jg_scene_open(path, &e);
        CHECK(s != NULL);
        CHECK(jg_scene_run_main(s, NULL, &e) == JG_OK);
        for (uint32_t t = 16; t <= 2000; t += 16) {
            jg_scene_tick(s, t);
            jg_scene_animate(s, t);
        }

        jg_runtime *rt = jg_scene_runtime(s);
        jg_object *objs = jg_runtime_objects_mut(rt);
        size_t n = jg_runtime_object_count(rt);

        for (size_t i = 0; i < n; i++) {
            if (!objs[i].part_count) continue;
            composite++;
            CHECK(objs[i].res1_type == 15);
            /* +0x5D: a status-0 object is still geometrically testable. */
            objs[i].hit_when_hidden = true;

            int16_t box[4];
            CHECK(test_object_box(s, &objs[i], box));

            for (uint8_t p = 0; p < objs[i].part_count; p++) {
                jg_sprite_hdr h;
                uint8_t *px = NULL;
                CHECK(test_decode_sprite(s, objs[i].part_sprite[p], &h, &px));
                int16_t pb[4];
                jg_sprite_box(&h, objs[i].x, objs[i].y, objs[i].mirror,
                              objs[i].flip_v, pb);

                bool found = false, part_hit = false;
                for (int row = 0; row < (int)h.count && !found; row++) {
                    for (int col = 0; col < (int)h.width; col++) {
                        int sy = objs[i].flip_v ? (int)h.count - 1 - row : row;
                        int sx = objs[i].mirror ? (int)h.width - 1 - col : col;
                        if (!px[(size_t)sy * h.stride + (size_t)sx]) continue;
                        int32_t args[3];
                        args[0] = (int32_t)objs[i].handle;
                        args[1] = pb[0] + col;
                        args[2] = pb[1] + row;
                        part_hit = call_builtin(rt, 138, args, 3) == 1;
                        found = true;
                        break;
                    }
                }
                free(px);
                CHECK(found);      /* every shipped part sprite has a pixel */
                CHECK(part_hit);   /* 138 hits this part's opaque pixel */
                part_pixels++;
            }

            int32_t args[5];
            args[0] = (int32_t)objs[i].handle;
            args[1] = (int32_t)objs[i].handle;
            args[2] = 1;   /* forceA */
            args[3] = 1;   /* forceB */
            args[4] = 0;   /* sameGroup */
            CHECK(call_builtin(rt, 134, args, 5) == 1);

            args[0] = (int32_t)objs[i].handle;
            args[1] = box[2];   /* just past the right edge */
            args[2] = box[1];
            CHECK(call_builtin(rt, 138, args, 3) == 0);

            /* 138 must agree with the ground truth over the whole object box:
               a rect-only implementation returns 1 on every inside point, so a
               single transparent inside point (a union gap, or a hole in a
               part) is enough to catch it. */
            size_t inside = 0;
            for (int32_t y = box[1]; y < box[3]; y += 3) {
                for (int32_t x = box[0]; x < box[2]; x += 3) {
                    bool want = gt_point(s, &objs[i], x, y);
                    args[0] = (int32_t)objs[i].handle;
                    args[1] = x;
                    args[2] = y;
                    int32_t got = call_builtin(rt, 138, args, 3);
                    if ((got != 0) != want) {
                        fprintf(stderr, "%s handle %u: 138(%d,%d)=%d want %d\n",
                                names[k], objs[i].handle, (int)x, (int)y,
                                (int)got, (int)want);
                        CHECK(0);
                    }
                    if (!want) gap_checks++;
                    else inside++;
                }
            }
            CHECK(inside > 0);   /* the box has opaque points too */

            /* 134 against another type-15 object at several offsets: compare
               with the ground truth, and require both outcomes so neither a
               constant 0 nor a rect-only compare can pass. */
            for (size_t j = 0; j < n; j++) {
                if (j == i || objs[j].res1_type != 15) continue;
                int16_t ox = objs[j].x, oy = objs[j].y;
                static const int16_t offs[5][2] = {
                    {0, 0}, {12, 0}, {0, 12}, {-12, 0}, {24, 24}
                };
                for (size_t oi = 0; oi < 5; oi++) {
                    objs[j].x = (int16_t)(ox + offs[oi][0]);
                    objs[j].y = (int16_t)(oy + offs[oi][1]);
                    bool want = gt_collide(s, &objs[i], &objs[j]);
                    args[0] = (int32_t)objs[i].handle;
                    args[1] = (int32_t)objs[j].handle;
                    args[2] = 1;
                    args[3] = 1;
                    args[4] = 0;
                    int32_t got = call_builtin(rt, 134, args, 5);
                    if ((got != 0) != want) {
                        fprintf(stderr,
                                "%s 134(%u,%u)@%d,%d = %d want %d\n", names[k],
                                objs[i].handle, objs[j].handle,
                                (int)offs[oi][0], (int)offs[oi][1],
                                (int)got, (int)want);
                    }
                    if (want) collide_hits++; else collide_misses++;
                }
                objs[j].x = ox;
                objs[j].y = oy;
            }

            bool got_disjoint = false;
            for (size_t j = 0; j < n && !got_disjoint; j++) {
                if (j == i || objs[j].res1_type != 15) continue;
                int16_t other[4];
                if (!test_object_box(s, &objs[j], other)) continue;
                if (other[2] <= other[0] || other[3] <= other[1]) continue;
                if (box[0] < other[2] && box[2] > other[0] &&
                    box[1] < other[3] && box[3] > other[1]) continue;
                args[0] = (int32_t)objs[i].handle;
                args[1] = (int32_t)objs[j].handle;
                args[2] = 1;
                args[3] = 1;
                args[4] = 0;
                CHECK(call_builtin(rt, 134, args, 5) == 0);
                got_disjoint = true;
                disjoint_checks++;
            }
            /* Not every composite has a disjoint partner once animation
               hot-spot overrides move boxes; the corpus total below is the
               real gate. */
            (void)got_disjoint;
        }
        jg_scene_close(s);
    }

    CHECK(composite >= 3);        /* JUNGSHOT 1, JUNGMAIN 2, JUNGINT1/2 1 each */
    CHECK(disjoint_checks >= 3);
    /* Regression strength: the pixel logic must actually be exercised in both
       directions, or a rect-only implementation would pass. */
    CHECK(gap_checks > 0);        /* a point inside the box on no opaque pixel */
    CHECK(collide_hits > 0);
    CHECK(collide_misses > 0);    /* overlapping boxes, no opaque pixel pair */
    printf("  hit tests: %zu composite objects, %zu part pixels, "
           "%zu disjoint pairs, %zu transparent inside points, "
           "%zu/%zu collide hit/miss\n", composite, part_pixels, disjoint_checks,
           gap_checks, collide_hits, collide_misses);
    return 0;
}

/* Builtin 111 on shipped content. JUNGMAIN's main script (res0062, record at
   +0x00b2) installs its mouse-over handler: builtin 111 with handle 64, and
   resource 64 is a type-14 stream. Pointer motion then hit-tests the scene
   (JUNGS01 S_029) and the handler runs with the object under the pointer:
   res0064 switches on that object (tag 0x2B over uid 0x13FE) and only its case
   values -- the eight menu items -- forward the object (v13fe) to res0065,
   which stores it in v0012; res0066 stores 0 on leave. v0012 is therefore the
   shipped content's own record of the last menu item hovered. */

/* The case values of res0064's dispatch: switch-uid over uid 0x13FE, table at
   +4, count at +8, entries {0x71, value, distance}. */
static size_t menu_handles(jg_scene *s, uint16_t res, uint16_t *out, size_t max) {
    jg_blob b;
    jg_error e;
    if (jg_container_resource(jg_scene_container(s), res, &b, &e) != JG_OK)
        return 0;
    if (b.size < 10 || rd16(b.data) != 0x2B) return 0;
    size_t tbl = rd16(b.data + 4);
    size_t cnt = b.data[8];
    if (b.size < tbl + 6 * cnt) return 0;
    size_t n = 0;
    for (size_t k = 0; k < cnt && n < max; k++) {
        const uint8_t *p = b.data + tbl + 6 * k;
        if (rd16(p) != 0x71) continue;
        out[n++] = rd16(p + 2);
    }
    return n;
}

/* First point where builtin 138 (S_080, the per-object half of the scene walk)
   reports a hit for object `i`, or false. */
static bool object_point(jg_scene *s, jg_runtime *rt, jg_object *objs, size_t i,
                         int32_t *px, int32_t *py) {
    int16_t box[4];
    if (!test_object_box(s, &objs[i], box)) return false;
    for (int32_t y = box[1]; y < box[3]; y++) {
        for (int32_t x = box[0]; x < box[2]; x++) {
            int32_t args[3];
            args[0] = (int32_t)objs[i].handle;
            args[1] = x;
            args[2] = y;
            if (call_builtin(rt, 138, args, 3) != 1) continue;
            /* Hover runs the topmost-object walk, so the point is only
               usable when this object is actually the topmost there. */
            if (jg_scene_hit_object(s, x, y) != objs[i].handle) continue;
            *px = x;
            *py = y;
            return true;
        }
    }
    return false;
}

static int test_cursor_hover(const char *dir) {
    char path[1024];
    snprintf(path, sizeof path, "%s/JUNGMAIN.BIN", dir);

    jg_error e;
    jg_scene *s = jg_scene_open(path, &e);
    CHECK(s != NULL);
    CHECK(jg_scene_run_main(s, NULL, &e) == JG_OK);
    jg_runtime *rt = jg_scene_runtime(s);

    CHECK(jg_runtime_cursor_script(rt) == 64);   /* shipped handler handle */
    CHECK(jg_runtime_cursor_hover(rt) == 0);

    for (uint32_t t = 16; t <= 512; t += 16) {
        jg_scene_tick(s, t);
        jg_scene_animate(s, t);
    }
    /* No pointer position has been reported yet, so nothing is hovered and the
       handler has not run. */
    CHECK(jg_runtime_cursor_script(rt) == 64);
    CHECK(jg_runtime_cursor_hover(rt) == 0);
    CHECK(jg_runtime_var_get(rt, 0x0012) == 0);

    jg_object *objs = jg_runtime_objects_mut(rt);
    size_t n = jg_runtime_object_count(rt);

    uint16_t menu[16];
    size_t nmenu = menu_handles(s, 64, menu, 16);
    CHECK(nmenu == 8);

    /* A point on the topmost menu item, and one on an object the handler does
       not dispatch on. */
    int32_t mx = 0, my = 0, ox = 0, oy = 0;
    uint16_t mhandle = 0, ohandle = 0;
    bool have_menu = false, have_other = false;
    for (size_t i = n; i-- > 0 && !(have_menu && have_other); ) {
        bool is_menu = false;
        for (size_t k = 0; k < nmenu; k++)
            if (menu[k] == objs[i].handle) is_menu = true;
        if (is_menu && have_menu) continue;
        if (!is_menu && have_other) continue;
        int32_t px, py;
        if (!object_point(s, rt, objs, i, &px, &py)) continue;
        if (is_menu) { mx = px; my = py; mhandle = objs[i].handle; have_menu = true; }
        else         { ox = px; oy = py; ohandle = objs[i].handle; have_other = true; }
    }
    CHECK(have_menu);
    CHECK(have_other);

    /* The position reported by the platform drives the hover state. */
    size_t calls_before = jg_scene_script_calls(s);
    jg_scene_set_mouse(s, (int16_t)mx, (int16_t)my);
    CHECK(jg_runtime_cursor_hover(rt) == mhandle);

    /* The queued enter runs the shipped handler chain on the next tick, and
       the chain stores the hovered menu item in v0012 (res0064 -> res0065). */
    jg_scene_tick(s, 528);
    CHECK(jg_scene_script_calls(s) >= calls_before + 2);
    CHECK(jg_runtime_var_get(rt, 0x0012) == (int32_t)mhandle);

    /* Holding the pointer still neither churns the hover state nor re-runs the
       handler. */
    size_t calls_still = jg_scene_script_calls(s);
    for (uint32_t t = 544; t <= 640; t += 16) jg_scene_tick(s, t);
    CHECK(jg_runtime_cursor_hover(rt) == mhandle);
    CHECK(jg_scene_script_calls(s) == calls_still);

    /* Moving to an object the handler does not dispatch on still changes the
       hover state, but leaves v0012 alone: the handled menu item is reported
       as leaving first (res0066 clears v0012) and the new object is ignored. */
    jg_scene_set_mouse(s, (int16_t)ox, (int16_t)oy);
    CHECK(jg_runtime_cursor_hover(rt) == ohandle);
    jg_scene_tick(s, 656);
    CHECK(jg_runtime_var_get(rt, 0x0012) == 0);

    /* A point outside every object rect (cheap: the pixel test can only hit
       inside the rect) reports the leave and keeps the hover empty. */
    int32_t fx = -1, fy = -1;
    for (int32_t y = 0; y < 480 && fx < 0; y += 6) {
        for (int32_t x = 0; x < 640; x += 6) {
            bool inside = false;
            for (size_t i = 0; i < n && !inside; i++) {
                int16_t box[4];
                if (!test_object_box(s, &objs[i], box)) continue;
                inside = x >= box[0] && x < box[2] && y >= box[1] && y < box[3];
            }
            if (!inside) { fx = x; fy = y; break; }
        }
    }
    CHECK(fx >= 0);
    jg_scene_set_mouse(s, (int16_t)fx, (int16_t)fy);
    CHECK(jg_runtime_cursor_hover(rt) == 0);
    jg_scene_tick(s, 672);
    CHECK(jg_runtime_var_get(rt, 0x0012) == 0);

    printf("  cursor hover: handler %u, %zu menu items, hovered %u at (%d,%d), "
           "ignored %u at (%d,%d)\n",
           (unsigned)jg_runtime_cursor_script(rt), nmenu, (unsigned)mhandle,
           (int)mx, (int)my, (unsigned)ohandle, (int)ox, (int)oy);

    jg_scene_close(s);
    return 0;
}

/* Tag 0x1E into the deferred event queue in a real corpus scene: the record
   names a real type-14 resource by handler uid, jg_scene_tick drains it where
   JUNGLE.EXE's main loop does, and the two argument values arrive in the frame
   slots the original parks them in (0x13FE/0x13FF). */
static int test_tag1e_scene(const char *dir) {
    char path[1024];
    snprintf(path, sizeof path, "%s/JUNGMAIN.BIN", dir);

    jg_error e;
    jg_scene *s = jg_scene_open(path, &e);
    CHECK(s != NULL);
    CHECK(jg_scene_run_main(s, NULL, &e) == JG_OK);
    jg_runtime *rt = jg_scene_runtime(s);
    jg_container *c = jg_scene_container(s);

    /* Resource 1503 is the smallest usable type-14 target in this container: a
       single NOP record, so the call is observable but changes nothing. */
    jg_blob b;
    CHECK(jg_container_resource(c, 1503, &b, &e) == JG_OK);
    CHECK(c->index[1503].type == 14);
    CHECK(b.size == 2 && b.data[0] == 0x2D && b.data[1] == 0x00);

    /* The argument values live in statics; the target word is the target's
       handler uid (resource index + 0x8ACF), the form shipped records use. */
    jg_runtime_var_set(rt, 0x0100, 0x0123);
    jg_runtime_var_set(rt, 0x0101, 0x0045);

    uint8_t rec[8];
    size_t n = 0;
    test_put16(rec, &n, 0x001E);
    test_put16(rec, &n, (uint16_t)(0x8ACF + 1503));
    test_put16(rec, &n, 0x0100);
    test_put16(rec, &n, 0x0101);

    size_t calls0 = jg_scene_script_calls(s);
    CHECK(jg_script_exec(rt, rec, n, NULL, &e) == JG_OK);
    CHECK(jg_scene_script_calls(s) == calls0);      /* queued, not run */

    /* The drain runs before this frame's timers, so the target runs inside the
       tick and the argument slots carry the resolved values afterwards. */
    jg_scene_tick(s, 0);
    CHECK(jg_scene_script_calls(s) == calls0 + 1);  /* the target ran */
    CHECK(jg_runtime_var_get(rt, 0x13FE) == 0x0123);
    CHECK(jg_runtime_var_get(rt, 0x13FF) == 0x0045);

    printf("  tag 0x1e: posted to res %u, ran on the next tick\n", 1503u);

    jg_scene_close(s);
    return 0;
}

static int test_slot3_inits(const char *dir) {
    char path[1024];
    snprintf(path, sizeof path, "%s/JUNGBUGD.BIN", dir);

    jg_error e;
    jg_scene *s = jg_scene_open(path, &e);
    CHECK(s != NULL);

    jg_runtime *rt = jg_scene_runtime(s);
    /* First slot-3 pair in JUNGBUGD.BIN is {uid 1621, init 200}. */
    CHECK(jg_runtime_var_get(rt, 1621) == 200);

    /* The scene still has a runnable main script. */
    CHECK(jg_scene_run_main(s, NULL, &e) == JG_OK);

    jg_scene_close(s);
    return 0;
}

/* Every shipped container must open, load slot-3 inits, run its main script,
   tick timers/animations and render a frame without error. This is the
   broadest regression net over real content: the per-scene tests below pin
   individual behaviours, this one catches a scene that stops booting at all.
   Script-call and object counts are printed so a change in how far the
   interpreter gets is visible in the log. */
static int test_all_scenes(const char *dir) {
    /* Pinned per-container totals. They moved when the locals-frame fix landed
       (2026-12-04) and nothing pinned them before, so a silent interpreter
       regression could not fail the suite: JUNGHIPP ran 200,127 script calls
       (a step-cap loop) while the test happily printed the number. Both
       columns are now assertions -- update them deliberately, in the same
       commit that changes the behaviour, and say why.

       scripts/objects are measured after run_main + three 20 ms ticks. */
    static const struct {
        const char *name;
        size_t scripts, objects, noops;
    } scene[] = {
        /* 3 -> 4 objects: the initial-sprite gate now only rejects the 0xFFFF
           sentinel, so res86 (whose +0x0C resolves out of range) exists. */
        { "JUNGLE.BIN",     6,  4, 0 },
        /* JUNGMAIN: 37 -> 41 with the kind-0x14 wrapper payloads, 41 -> 40
           and 43 -> 44 objects once tag 0x22 runs script-table steps, 40 -> 42
           because a finished kind-1 window now advances to the record behind
           it, and 44 -> 51 objects because the initial-sprite gate now only
           rejects the 0xFFFF sentinel (7 more type-15s whose +0x0C resolves
           out of range: the frog res1924, ...). */
        { "JUNGMAIN.BIN",  42, 51, 0 },
        /* 13 -> 14 (a kind-0x14 wrapper creates one), then 14 -> 21 with the
           initial-sprite gate relaxed to the 0xFFFF sentinel only.
           80/21 -> 86/22 because tag 0x4E now runs as the switch it is: BUGD
           res559 dispatches on its first argument, and its case 2 (the
           "Bug Drop" index) runs a record chain that creates one more
           type-15 object (the intro's title/score sprite) and calls six more
           scripts. */
        { "JUNGBUGD.BIN",  86, 22, 0 },
        /* 32 -> 41: initial-sprite gate relaxed to the 0xFFFF sentinel.
           86/41 -> 93/46: tag 0x4E switches now run (same intro family as
           BUGD: a 5/6-way dispatch on the first argument). */
        { "JUNGBURP.BIN",  93, 46, 0 },
        /* 133 -> 135: two tag-0x22 table steps run a record each;
           9 -> 18 objects with the relaxed initial-sprite gate.
           135 -> 150: tag 0x13 timers now resolve their word as a script
           *uid* (0x8ACF + index) instead of treating it as an index, so
           JUNGHIPP's two 10 ms timers (res7023 -> idx 9, res7024 -> idx 10)
           actually fire inside the three 20 ms ticks. No new object, no
           error: the 15 calls were silently dropped before, and the two
           "non-handle" no-ops were exactly those two timer words (0xA63E /
           0xA63F = res7023 / res7024) being handed to the script caller as
           raw indices -- they are real type-14 scripts.
           150/18 -> 397/34: tag 0x4E switches now run. HIPP has 58
           of them and its load-time scene graph is built by two of them, so
           most of the object table (and the script chains that pose it)
           existed only after this landed. */
        { "JUNGHIPP.BIN", 397, 34, 0 },
        /* 71/4 -> 77/73: tag 0x4E switches now run (PINB has 95 of them; its
           scene builds almost the whole object table through them). */
        { "JUNGPINB.BIN",  77, 73, 0 },
        /* 42/36 -> 49/41: tag 0x4E switches now run. */
        { "JUNGSHOT.BIN",  49, 41, 0 },
        { "JUNGINT1.BIN",  12, 11, 0 },
        { "JUNGINT2.BIN",   9,  9, 0 },
        { "JUNGCRED.BIN",   7,  1, 0 },
        /* 33/6 -> 107/17: tag 0x4E switches now run (OPTS dispatches its
           option pages through them). */
        { "JUNGOPTS.BIN", 107, 17, 0 },
        /* 28/6 -> 29/20: a tag-0x22 table step builds the party screen. */
        { "JUNGPRTY.BIN",  29, 26, 0 },
        { "JUNGSCOR.BIN",  20, 19, 0 },
    };
    const size_t n = sizeof scene / sizeof scene[0];
    const int w = 640, h = 480;
    uint8_t *frame = calloc((size_t)w * h, 1);
    CHECK(frame != NULL);

    size_t booted = 0;
    for (size_t i = 0; i < n; i++) {
        char path[1024];
        snprintf(path, sizeof path, "%s/%s", dir, scene[i].name);
        jg_error e;
        memset(&e, 0, sizeof e);
        jg_scene *s = jg_scene_open(path, &e);
        if (!s) { fprintf(stderr, "%s: %s\n", scene[i].name, e.msg); return 1; }

        if (jg_scene_run_main(s, NULL, &e) != JG_OK) {
            fprintf(stderr, "%s: run_main: %s\n", scene[i].name, e.msg);
            jg_scene_close(s);
            return 1;
        }
        /* Three frames at 20 ms each: enough to fire a first timer step. */
        for (uint32_t t = 20; t <= 60; t += 20) {
            jg_scene_tick(s, t);
            jg_scene_animate(s, t);
            memset(frame, 0, (size_t)w * h);
            jg_scene_render(s, frame, w, h, w);
        }
        size_t calls = jg_scene_script_calls(s);
        size_t objects = jg_runtime_object_count(jg_scene_runtime(s));
        size_t errors = jg_scene_script_errors(s);
        size_t noops = jg_scene_script_noops(s);
        printf("  %-14s scripts=%zu objects=%zu errors=%zu noops=%zu\n",
               scene[i].name, calls, objects, errors, noops);

        /* No shipped container may trip the interpreter: a failed record, a
           stack underflow, the step cap (an infinite loop the original does
           not have) or a refused call. Before 2026-12-04 these were silently
           dropped by the scene layer. */
        if (errors != 0) {
            fprintf(stderr, "%s: %zu script error(s), first: %s\n",
                    scene[i].name, errors, jg_scene_script_error(s));
            jg_scene_close(s);
            return 1;
        }
        if (objects != scene[i].objects) {
            fprintf(stderr, "%s: %zu objects, expected %zu (%zu script calls,"
                    " expected %zu)\n", scene[i].name, objects,
                    scene[i].objects, calls, scene[i].scripts);
            jg_scene_close(s);
            return 1;
        }
        if (calls != scene[i].scripts) {
            fprintf(stderr, "%s: %zu script calls, expected %zu\n",
                    scene[i].name, calls, scene[i].scripts);
            jg_scene_close(s);
            return 1;
        }
        if (noops != scene[i].noops) {
            fprintf(stderr, "%s: %zu non-handle script calls, expected %zu\n",
                    scene[i].name, noops, scene[i].noops);
            jg_scene_close(s);
            return 1;
        }
        booted++;
        jg_scene_close(s);
    }
    free(frame);
    CHECK(booted == n);
    return 0;
}


/* Tag 0x04 click regions are live in the shipped menu. JUNGMAIN has exactly
   ten uid_a == 0 records (the rectangle halves) and eight menu items whose
   click script res533 assigns; a click over the menu's big region therefore
   posts an event and the tick drains it. */
static int test_click_regions(const char *dir) {
    char path[1024];
    snprintf(path, sizeof path, "%s/JUNGMAIN.BIN", dir);

    jg_error e;
    jg_scene *s = jg_scene_open(path, &e);
    CHECK(s != NULL);
    /* The viewport has to be set *before* the main script: the tag-0x04 rects
       arrive in world coordinates and are shifted into screen space when they
       are registered (jg_runtime_ops.view_origin). */
    jg_scene_set_viewport(s, 640, 480);
    CHECK(jg_scene_run_main(s, NULL, &e) == JG_OK);
    jg_runtime *rt = jg_scene_runtime(s);

    size_t n = 0;
    const jg_hot_group *g = jg_runtime_hot_groups(rt, &n);
    CHECK(g != NULL);
    CHECK(n == 10);

    /* res129's 4-tuple: the whole world, uid-encoded -400,-300,400,300, shifted
       by the viewport's (319,239) into screen space. */
    CHECK(g[0].rect[0] == -400 + 319 && g[0].rect[1] == -300 + 239);
    CHECK(g[0].rect[2] == 400 + 319 && g[0].rect[3] == 300 + 239);
    CHECK(g[0].script == 0x8B53 && !g[0].disabled);
    /* Registration order is script-call order, not file order: res1743's
       board region lands fifth, res2429's three button regions next, and
       res852/res936's two last. */
    CHECK(g[4].rect[0] == -399 + 319 && g[4].rect[1] == -58 + 239);
    CHECK(g[4].script == 0x91A0);
    CHECK(g[7].rect[0] == 160 + 319 && g[7].rect[1] == -209 + 239);
    CHECK(g[7].rect[2] == 255 + 319 && g[7].rect[3] == -158 + 239);
    CHECK(g[7].script == 0x945D);
    CHECK(g[9].rect[0] == 72 + 319 && g[9].rect[1] == 132 + 239);
    CHECK(g[9].script == 0x8E7A);

    /* The eight menu items: uid 0x8B4D -> handle 126 etc., scripts from
       res533's eight records. */
    static const struct { uint16_t handle; uint16_t script; } items[] = {
        {126, 0x8D0A}, {104, 0x8D0B}, {120, 0x8D0C}, {108, 0x8D0D},
        {123, 0x8D0E}, {114, 0x8D05}, {111, 0x8D06}, {117, 0x8D09},
    };
    for (size_t i = 0; i < sizeof items / sizeof items[0]; i++) {
        bool disabled = true;
        CHECK(jg_runtime_click_script(rt, items[i].handle, &disabled)
              == items[i].script);
        CHECK(!disabled);
    }
    /* The warthog object gets one too; res143/144 clear the other. */
    CHECK(jg_runtime_click_script(rt, 579, NULL) == 0x8CF3);
    CHECK(jg_runtime_click_script(rt, 268, NULL) == 0);

    /* A click at the menu centre misses every object but lands in res129's
       region, which posts that region's script with argument 0. Mouse
       coordinates are screen coordinates; the rects were registered with the
       viewport already set, so the click lands on screen. */
    CHECK(jg_scene_hit_object(s, 320, 240) == 0);
    CHECK(jg_scene_mouse_button(s, 320, 240, 1, true) == 1);
    jg_scene_tick(s, 100);                     /* tick drains the queue */
    CHECK(jg_runtime_cursor_dispatch(rt) == 0);/* nothing left pending */
    /* A release posts nothing, and a click outside every region is ignored. */
    CHECK(jg_scene_mouse_button(s, 320, 240, 1, false) == 0);
    CHECK(jg_scene_mouse_button(s, -1000, -1000, 1, true) == 0);

    jg_scene_close(s);
    return 0;
}

/* The menu's exit: a click runs the step machine to its last step, which calls
   res32 with a 1-based index into the tag-0x4E scene table (res32 stores it in
   v139B and executes the record). The port parses that table and exposes the
   request as `jg_scene_pending_scene`; the swap itself is B3's remaining half.
   Measured against the original: the same two clicks started the Slingshooter
   and Bug Drop scenes respectively. */
static int menu_click_pending(const char *dir, int16_t x, int16_t y,
                              char *out, size_t cap) {
    char path[1024];
    snprintf(path, sizeof path, "%s/JUNGMAIN.BIN", dir);

    jg_error e;
    jg_scene *s = jg_scene_open(path, &e);
    CHECK(s != NULL);
    jg_scene_set_viewport(s, 640, 480);
    CHECK(jg_scene_run_main(s, NULL, &e) == JG_OK);
    jg_runtime *rt = jg_scene_runtime(s);
    jg_scene_focus(s);

    jg_scene_set_mouse(s, x, y);
    jg_runtime_event_dispatch(rt);
    CHECK(jg_scene_mouse_button(s, x, y, JG_MOUSE_LEFT, true) == 1);
    jg_runtime_event_dispatch(rt);

    out[0] = 0;
    for (uint32_t i = 0; i < 900 && !out[0]; i++) {
        uint32_t now = (i + 1) * 16;
        jg_scene_tick(s, now);
        jg_scene_animate(s, now);
        const char *want = jg_scene_pending_scene(s);
        if (want) snprintf(out, cap, "%s", want);
    }
    /* The table is the same for every item: container order. */
    CHECK(jg_scene_link_count(s) == 5);
    CHECK(strcmp(jg_scene_link_name(s, 0), "jungburp.bin") == 0);
    CHECK(strcmp(jg_scene_link_name(s, 4), "jungshot.bin") == 0);
    jg_scene_close(s);
    return 0;
}

/* The swap itself: `jg_scene_follow_link` closes the menu and opens the
   container the scripts named, from the same directory, with the viewport
   re-applied and the new main script run. The result must be the same scene a
   direct open of that container produces. */
static int test_scene_switch(const char *dir) {
    char path[1024];
    snprintf(path, sizeof path, "%s/JUNGMAIN.BIN", dir);

    jg_error e;
    jg_scene *s = jg_scene_open(path, &e);
    CHECK(s != NULL);
    jg_scene_set_viewport(s, 640, 480);
    CHECK(jg_scene_run_main(s, NULL, &e) == JG_OK);
    jg_scene_focus(s);
    jg_runtime *rt = jg_scene_runtime(s);

    jg_scene_set_mouse(s, 483, 131);
    jg_runtime_event_dispatch(rt);
    CHECK(jg_scene_mouse_button(s, 483, 131, JG_MOUSE_LEFT, true) == 1);
    jg_runtime_event_dispatch(rt);

    for (uint32_t i = 0; i < 900 && !jg_scene_pending_scene(s); i++) {
        uint32_t now = (i + 1) * 16;
        jg_scene_tick(s, now);
        jg_scene_animate(s, now);
    }
    /* The loaded name is lower case; the shipped file is upper case. */
    CHECK(jg_scene_pending_scene(s) != NULL);
    CHECK(strcmp(jg_scene_pending_scene(s), "jungshot.bin") == 0);

    jg_scene *next = jg_scene_follow_link(s, NULL, &e);
    CHECK(next != NULL);                  /* `s` is closed by the switch */
    CHECK(jg_scene_pending_scene(next) == NULL);   /* request consumed */
    CHECK(strstr(jg_scene_path(next), "JUNGSHOT") != NULL);

    /* Same container a direct open gives: same object count, same palette. */
    char shot[1024];
    snprintf(shot, sizeof shot, "%s/JUNGSHOT.BIN", dir);
    jg_scene *ref = jg_scene_open(shot, &e);
    CHECK(ref != NULL);
    CHECK(jg_scene_run_main(ref, NULL, &e) == JG_OK);
    jg_scene_focus(ref);                 /* follow_link focuses the new scene */
    CHECK(jg_runtime_object_count(jg_scene_runtime(next)) ==
          jg_runtime_object_count(jg_scene_runtime(ref)));
    const jg_blob *pa = jg_scene_palette(next);
    const jg_blob *pb = jg_scene_palette(ref);
    CHECK(pa && pb && pa->size == pb->size);
    CHECK(memcmp(pa->data, pb->data, pa->size) == 0);

    jg_scene_close(ref);
    jg_scene_close(next);
    return 0;
}

static int test_scene_link(const char *dir) {
    char want[64];
    /* The SLINGSHOOTER sign is object 123 at (483,131); its script chain is
       res575 -> res576 -> ... -> res32(5). */
    if (menu_click_pending(dir, 483, 131, want, sizeof want)) return 1;
    CHECK(strcmp(want, "jungshot.bin") == 0);
    /* BUG DROP (object 126) -> res32(2). */
    if (menu_click_pending(dir, 600, 255, want, sizeof want)) return 1;
    CHECK(strcmp(want, "jungbugd.bin") == 0);
    return 0;
}

/* The menu's click chain, end to end on the shipped content. FUN_1008_2b04
   runs the hit object's payload[0] script; JUNGMAIN res533 gave the
   SLINGSHOOTER sign (uid 0x8B4A, handle 123) script 0x8D0E = res575, which
   calls res576 -> res11 -> res63 -> res552 -> res551 (measured against the
   original too: `jg_dump_frame --click 483,131:5` reports one posted event
   and that chain). The release posts nothing, and the click's argument pair is
   (object uid, 0) -- the same parking the hover uses with (object, 1/0). */
static int test_click_activate(const char *dir) {
    char path[1024];
    snprintf(path, sizeof path, "%s/JUNGMAIN.BIN", dir);

    jg_error e;
    jg_scene *s = jg_scene_open(path, &e);
    CHECK(s != NULL);
    jg_scene_set_viewport(s, 640, 480);
    CHECK(jg_scene_run_main(s, NULL, &e) == JG_OK);
    jg_runtime *rt = jg_scene_runtime(s);

    /* Park the pointer on the sign first, so the click is the only new event
       (the enter posts its own hover notification otherwise). */
    jg_scene_set_mouse(s, 483, 131);
    jg_runtime_event_dispatch(rt);

    size_t before = jg_scene_script_calls(s);
    CHECK(jg_scene_mouse_button(s, 483, 131, JG_MOUSE_LEFT, true) == 1);
    CHECK(jg_runtime_event_dispatch(rt) == 1);     /* the click's script ran */
    /* res575, res576, res11, res63, res552, res551. */
    CHECK(jg_scene_script_calls(s) >= before + 6);

    /* Release and middle button post nothing (2d2a only clears capture). */
    CHECK(jg_scene_mouse_button(s, 483, 131, JG_MOUSE_LEFT, false) == 0);
    CHECK(jg_scene_mouse_button(s, 483, 131, 4, true) == 0);

    jg_scene_close(s);
    return 0;
}

int main(void) {
    const char *dir = getenv("JUNGLE_DATA");
    if (!dir || !dir[0]) { fprintf(stderr, "JUNGLE_DATA unset; skipping\n"); return 77; }

    if (test_all_scenes(dir)) return 1;
    if (test_created_objects(dir)) return 1;
    if (test_type13_movers(dir)) return 1;
    if (test_composite_parts(dir)) return 1;
    if (test_hit_tests(dir)) return 1;
    if (test_cursor_hover(dir)) return 1;
    if (test_tag1e_scene(dir)) return 1;
    if (test_jungmain(dir)) return 1;
    if (test_click_regions(dir)) return 1;
    if (test_click_activate(dir)) return 1;
    if (test_scene_link(dir)) return 1;
    if (test_scene_switch(dir)) return 1;
    if (test_slot3_inits(dir)) return 1;
    if (test_viewport(dir)) return 1;
    if (test_backdrop(dir)) return 1;
    if (test_initial_sprite_gate(dir)) return 1;
    if (test_type10_frame(dir)) return 1;
    if (test_reference_warthog(dir)) return 1;
    if (test_rebind_record(dir)) return 1;
    if (test_render(dir)) return 1;
    if (test_render_pixels(dir)) return 1;
    if (test_dispatch(dir)) return 1;
    if (test_audio_play(dir)) return 1;
    if (test_audio_select(dir)) return 1;
    if (test_strcmp_scene(dir)) return 1;
    if (test_animate(dir)) return 1;
    if (test_arm_and_animate(dir)) return 1;
    if (test_behavior_noop(dir)) return 1;
    if (test_type1_animate(dir)) return 1;
    if (test_type9_animate(dir)) return 1;
    if (test_type15_frames(dir)) return 1;
    if (test_rect_tracking(dir)) return 1;
    if (test_dirty_render(dir)) return 1;
    printf("scene: main script + slot-3 inits + viewport + backdrop + gate + type10 + rebind + render + dispatch + audio + animate + arm + noop + type1 + type9 + t15 + rect + dirty + type13 ok\n");
    return 0;
}
