#include "jungle/scene.h"
#include "jungle/residency.h"
#include "jungle/audio.h"
#include "jungle/blit.h"
#include "jungle/sprite.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_TIMERS_HINT 20   /* matches the engine's timer table size */

/* Round-robin slots for the resource-string cache (scene_string_get). */
#define JG_STR_CACHE 8u

/* Script nesting cap: JUNGLE.EXE FUN_1008_cfe2 refuses to run a type-14 stream
   nested more than 0x1E deep (DS:0x1514) and raises fatal error 0x6A. The
   engine stops descending instead, the same way it treats the event-queue
   overflow: the nested call returns without running. */
#define MAX_SCRIPT_DEPTH 30u

struct jg_scene {
    jg_container   container;
    jg_runtime     *runtime;
    size_t          script_calls;
    size_t          script_depth;   /* current script nesting (DS:0x1514) */
    /* Interpreter faults, split by whether the original would have faulted:

       - script_errors: a stream that started and then failed (malformed
         record, expression underflow, the 1,000,000-step cap). The original
         has no such failures on shipped content, so any of these is a port
         divergence.
       - depth_stops: the 0x1E-deep nesting cap. FUN_1008_cfe2 raises fatal
         error 0x6A there; the port stops descending instead, which is a
         divergence even though it keeps running.
       - script_noops: a call through a word that is not a type-14 handle.
         FUN_1008_cfe2 -> FUN_1008_669c(0xE, uid) returns 0 and the original
         silently does nothing, so these are faithful no-ops (shipped
         JUNGHIPP has two). Counted, not asserted.

       `first_script_error` keeps the first real fault for diagnosis. */
    size_t          script_errors;      /* failed jg_script_exec runs */
    size_t          depth_stops;        /* nesting cap (original: fatal 0x6A) */
    size_t          script_noops;       /* call to a non-type-14 handle */
    char            first_script_error[160];
    /* Audio: the channel global (A_029, tag 0x08) points at one type-7
       resource, whose A_011 voice is open in the mixer; A_025 (builtin 112)
       triggers it. `active_voice` is a jg_mixer handle, 0 when none is open. */
    jg_mixer        mixer;
    int32_t         active_audio;   /* type-7 resource index, or -1 */
    unsigned        active_voice;
    /* World->screen origin. The 7L world is centred: an object at anchor
       (0,0) draws at the centre of the playfield, and a full-screen backdrop
       (frame width W, hot spot 0) at anchor 0 lands exactly at screen (0,0).
       Both observed: JUNGMAIN's menu signs align pixel-exactly with the
       original at ((640-1)/2, (480-1)/2) and its 640x480 backdrop maps to
       0,0 under the same origin. See findings/scene_viewport.md. */
    int             vp_x, vp_y;
    /* Scene-link table (tag 0x4E, res32 in JUNGMAIN): the .BIN names this
       scene can switch to, in container order, and the 1-based index the
       scripts asked for (res32 stores its argument in v139B and then runs the
       record). See jg_scene_pending_scene(). */
    char            link_names[JG_SCENE_LINK_MAX][16];
    uint8_t         link_count;
    int16_t         link_request;
    /* The container this scene was opened from, so a scene request can be
       resolved against the same directory, and the viewport size, so a swap
       can re-apply it without the caller repeating itself. */
    char           *path;
    int             vp_w, vp_h;
    /* Tag 0x06 playfield backdrop: {mode, uid_800x600, uid_640x480}. The
       record loads a full-screen type-1 page behind everything; JUNGMAIN's
       640x480 page alone explains 87.85% of the captured menu's pixels. The
       decoded copy is cached; bd_res == SIZE_MAX means "none decoded". */
    /* Type-10 hot-spot overrides: 6-byte resources {u16 uid, i16 dx, i16 dy}
       whose uid references a type-1 sprite. A type-15 frame may name one, in
       which case the sprite is drawn with the override hot spot (1008:5a66).
       Built once at open: uid -> (sprite resource index, dx, dy). */
    struct { uint16_t uid, res; int16_t dx, dy; } *t10;
    size_t          t10_count;
    /* String cluster: the bit-15 "resource string" namespace cache. Two
       resource handles can be compared in one builtin call, so the resolved
       text outlives the call; 8 entries with round-robin reuse is far more
       than the shipped content needs (it uses at most one resource handle per
       strcmp). */
    char            res_str[JG_STR_CACHE][JG_STRING_SLOT_SIZE];
    unsigned        res_str_next;
    /* String-pool population switch, default OFF: see jg_scene_load_strings.
       Nowhere in the shipped containers does the pool's writer appear, so the
       hypothesis that slot 4 (the names table) fills slots 0..n-1 stays off
       until Ghidra answers Q4/Q7. */
    bool            strings_from_names;
    bool            focus_done;      /* WM_ACTIVATEAPP handled (edbc latch) */
    /* Converted assets (jungle/assets.h). When attached, type-1 sprite headers
       and pixels come from the manifest + paletted PNGs instead of the
       container's RLE. Everything else -- scripts, objects, audio -- still
       comes from the container, which is why this is a seam and not a
       replacement. NULL = the container is the only source (default). */
    jg_assets      *assets;
    /* The sprite-residency ledger (jungle/residency.h): one entry per loaded
       resource with the two sizes the original allocates, plus the arena.
       Stage 1 runs it with an unlimited arena, so it only measures; stage 2
       sets a budget and the load hook starts refusing, which is the only way
       the original's create fails (findings/create_gate.md). */
    jg_residency    residency;
    bool            bd_bound;
    uint16_t        bd_uid[2];
    uint8_t        *bd_px;
    jg_sprite_hdr   bd_hdr;
    size_t          bd_res;
};

static uint16_t rd16(const uint8_t *p) {
    return (uint16_t)(p[0] | (p[1] << 8));
}

/* Record the first interpreter fault of a scene, and every one after that
   when JG_TRACE_SCRIPTS is set. Silence here was how JUNGHIPP ran 200,000
   script calls into the step cap without a single test noticing. */
static void scene_note_error(jg_scene *s, uint16_t fn, const char *what,
                             const char *msg) {
    s->script_errors++;
    if (s->script_errors == 1)
        snprintf(s->first_script_error, sizeof s->first_script_error,
                 "fn=%u: %s%s%s", (unsigned)fn, what, msg && *msg ? ": " : "",
                 msg && *msg ? msg : "");
    if (getenv("JG_TRACE_SCRIPTS"))
        fprintf(stderr, "script error fn=%u: %s%s%s\n", (unsigned)fn, what,
                msg && *msg ? ": " : "", msg && *msg ? msg : "");
}

/* Script-function call: the fn handle is the 0-based resource index in the
   container's index table. Type-14 resources are script sub-streams. */
static void scene_call_script(void *ctx, uint16_t fn, const int32_t *args,
                              uint16_t argc) {
    jg_scene *s = ctx;
    (void)args; (void)argc;
    if (fn >= s->container.index_count || s->container.index[fn].type != 14) {
        /* FUN_1008_cfe2 -> FUN_1008_669c(0xE, uid) returns 0 for a word that
           is not a type-14 handle, and the original then runs nothing. */
        s->script_noops++;
        if (getenv("JG_TRACE_SCRIPTS"))
            fprintf(stderr, "script no-op fn=%u: not a type-14 handle\n",
                    (unsigned)fn);
        return;
    }
    if (s->script_depth >= MAX_SCRIPT_DEPTH) {
        /* The original raises fatal error 0x6A here (FUN_1008_cfe2); the port
           stops descending, so a scene that hits this is looping. */
        s->depth_stops++;
        if (getenv("JG_TRACE_SCRIPTS"))
            fprintf(stderr, "script refused fn=%u: nesting cap %u\n",
                    (unsigned)fn, (unsigned)MAX_SCRIPT_DEPTH);
        return;
    }

    jg_blob b;
    jg_error e;
    memset(&e, 0, sizeof e);
    if (jg_container_resource(&s->container, fn, &b, &e) != JG_OK) {
        scene_note_error(s, fn, "resource load failed", e.msg);
        return;
    }
    s->script_calls++;
    /* JG_TRACE_SCRIPTS=1: log every script call (debug aid for tracing the
       shipped event/timer chains, e.g. the menu animation scheduler). */
    if (getenv("JG_TRACE_SCRIPTS")) {
        fprintf(stderr, "script call fn=%u depth=%zu argc=%u", fn,
                s->script_depth, (unsigned)argc);
        for (uint16_t k = 0; k < argc && k < 3; k++)
            fprintf(stderr, " arg%u=%d", (unsigned)k, (int)args[k]);
        fputc('\n', stderr);
    }
    s->script_depth++;
    if (jg_script_exec(s->runtime, b.data, b.size, NULL, &e) != JG_OK)
        scene_note_error(s, fn, "exec failed", e.msg);   /* sets DS:0x40AE */
    s->script_depth--;
}

/* A_011: construct the streaming voice for one type-7 resource. JUNGA01's
   fcn.00002D16 turns the resource's 28-byte header into the channel fields the
   mixer gates and decodes on (chan+0x72 priority, chan+0x7B gate override,
   chan+0x7F coded, chan+0x80 the coded->decoded shift); jg_audio_source is
   that constructor, and jg_mixer_open is A_011's channel allocation. The
   priority gate belongs to the start path (JUNGA01 0x4032, reached through
   A_029 / tag 0x08), i.e. jg_mixer_start. */
static unsigned scene_audio_voice(jg_scene *s, size_t res_index) {
    jg_blob res;
    jg_audio_hdr h;
    jg_audio_src src;
    jg_error e;
    /* Converted assets, when they carry this sound: the WAV is already PCM, so
       the source is the uncoded path over the set's cached buffer (which
       outlives the voice, as the payload view does on the container path). */
    if (s->assets && jg_assets_has_sound(s->assets, res_index))
        return jg_assets_sound(s->assets, res_index, &src, &h, &e) == JG_OK
                   ? jg_mixer_open(&s->mixer, &src) : 0;
    if (jg_container_resource(&s->container, res_index, &res, &e) != JG_OK)
        return 0;
    if (jg_audio_source(&res, &src, &h, &e) != JG_OK) return 0;
    return jg_mixer_open(&s->mixer, &src);
}

void jg_scene_audio_stop(jg_scene *s) {
    if (s->active_voice) jg_mixer_stop(&s->mixer, s->active_voice);
    s->active_voice = 0;
    s->active_audio = -1;
}

void jg_scene_audio_rewind(jg_scene *s) {
    if (s->active_voice) jg_mixer_rewind(&s->mixer, s->active_voice);
}

size_t jg_scene_audio_mix(jg_scene *s, int16_t *dst, size_t frames) {
    return jg_mixer_mix(&s->mixer, dst, frames);
}

/* A_029 (tag 0x08): point the channel global at `res_index` and take the
   0x4032 start path for its voice. Selecting a different resource stops the
   previous voice first (A_029 runs the teardown path when the channel is
   replaced) -- otherwise a paused/silent old voice would pin a mixer slot
   and the device priority forever. Re-selecting the same resource rewinds
   the decoder state (the rewind of chan+0x5C) and starts it, which also
   re-activates a paused voice. A voice the gate refuses is freed: nothing is
   queued, so nothing can be resumed later. */
static void scene_audio_select(jg_scene *s, size_t res_index) {
    if (s->active_voice && (size_t)s->active_audio == res_index) {
        jg_scene_audio_rewind(s);
        jg_mixer_start(&s->mixer, s->active_voice);
        return;
    }
    jg_scene_audio_stop(s);
    s->active_audio = (int32_t)res_index;
    s->active_voice = scene_audio_voice(s, res_index);
    if (s->active_voice && !jg_mixer_start(&s->mixer, s->active_voice)) {
        jg_mixer_stop(&s->mixer, s->active_voice);
        s->active_voice = 0;
        s->active_audio = -1;
    }
}

/* Enrich bound objects with the container type of their res1 resource, and
   track the active audio channel (tag 0x08 -> A_029). */
static void scene_effect(void *ctx, uint16_t tag, const uint8_t *rec,
                         uint16_t len) {
    jg_scene *s = ctx;
    /* JG_TRACE_TAGS=1: log every side-effect record that reaches the scene,
       with its tag, length and first operand (debug aid for finding which
       shipped record requests a host action the port does not model yet). */
    if (getenv("JG_TRACE_TAGS"))
        fprintf(stderr, "effect tag=%#04x len=%u op1=%#06x\n", tag,
                (unsigned)len, len >= 4 ? rd16(rec + 2) : 0);
    if (tag == 0x06 && len >= 8) {
        /* Playfield backdrop (JUNGLE.EXE 1008:c724 case 6 -> 05a6 -> 032c ->
           0416). Record: {tag, mode, uid_800x600, uid_640x480, ...}; mode 0
           loads one of the uids into the playfield surface, the other modes
           are offscreen-surface ops / clear. Which variant the original picks
           depends on display-profile flags we have not decoded, so the render
           path chooses by frame size instead (see backdrop_prepare). */
        if (rd16(rec + 2) == 0) {
            s->bd_uid[0] = rd16(rec + 4);
            s->bd_uid[1] = rd16(rec + 6);
            s->bd_bound = true;
        }
        return;
    }
    if (tag == 0x08 && len >= 4) {
        /* word[1] is a uid that resolves (via the handle convention) to a
           type-7 resource index; a null/unresolvable uid drops the channel
           (A_029), which leaves nothing playing. */
        int32_t val = jg_runtime_var_get(s->runtime, rd16(rec + 2));
        if (val >= 0 && (size_t)val < s->container.index_count &&
            s->container.index[val].type == 7) {
            scene_audio_select(s, (size_t)val);
        } else {
            jg_scene_audio_stop(s);
            s->active_audio = -1;
        }
        return;
    }
    if (tag == 0x0E || tag == 0x0F) {
        /* A_037 / A_039: channel teardown on the active channel. */
        jg_scene_audio_stop(s);
        return;
    }
    if (tag == 0x1D || tag == 0x23 || tag == 0x40) {
        /* Registered scene scripts (JUNGLE.EXE 1008:c724 cases 0x1d/0x23/0x40
           store the operand raw, no uid translation). 0x14E6 is the
           focus-gain script run by FUN_1008_edbc(1) on WM_ACTIVATEAPP; the
           menu registers res16 here, which arms the idle/animation timer. */
        if (len >= 4) {
            uint16_t slot = (tag == 0x1D) ? 0x14E6
                          : (tag == 0x23) ? 0x14E8 : 0x14E2;
            jg_runtime_global_set(s->runtime, slot, rd16(rec + 2));
        }
        return;
    }
    if (tag == 0x12) {
        /* A_008: stop/reset the audio context. */
        jg_mixer_stop_all(&s->mixer);
        s->active_voice = 0;
        s->active_audio = -1;
        return;
    }
    if (tag == 0x4E && len >= 0x10) {
        /* Scene linkage (PROJECT.md, tag 0x4E). Header
           {tag, 0, lenA@+4, lenB@+6, count@+8, 4 bytes}, then `count` 22-byte
           entries whose second field is a 14-byte "jungXXXX.bin" name, then a
           (lenB - lenA)/6-entry 0x71 ref table; lenB is the record size.
           res32 runs this right after storing its argument in v139B, so v139B
           is the 1-based index the scripts chose -- measured: clicking BUG
           DROP reaches res32(2) (jungbugd) and the SLINGSHOOTER sign res32(5)
           (jungshot). The *other* shipped 0x4E records (JUNGHIPP res66 and
           friends) share the header shape but carry code, not names, so a
           table is only accepted when every entry validates as a name; junk
           must not clobber the real table or leak bytes into the printed
           name. */
        uint16_t count = rd16(rec + 8);
        if (count > 0 && count <= JG_SCENE_LINK_MAX && len >= 14 + 22u * count) {
            char tmp[JG_SCENE_LINK_MAX][16];
            size_t valid = 0;
            for (; valid < count; valid++) {
                const uint8_t *name = rec + 14 + 2 + valid * 22;
                memset(tmp[valid], 0, sizeof tmp[valid]);
                memcpy(tmp[valid], name, 14);
                tmp[valid][15] = 0;
                size_t k = 0;
                while (k < 13 && tmp[valid][k]) k++;
                int ok = k >= 5 && k <= 13 &&
                         strcmp(tmp[valid] + k - 4, ".bin") == 0;
                for (size_t j = 0; ok && j < k; j++)
                    if (tmp[valid][j] < 0x20 || tmp[valid][j] > 0x7E) ok = 0;
                if (!ok) break;
            }
            if (valid == count) {
                memcpy(s->link_names, tmp, sizeof tmp);
                s->link_count = (uint8_t)valid;
                /* v139B is a script global (uid-indexed store), not an
                   address. */
                s->link_request =
                    (int16_t)jg_runtime_var_get(s->runtime, 0x139B);
            }
        }
        return;
    }
    if ((tag != 0x3B && tag != 0x3C) || len < 10) return;
    uint16_t uid  = rd16(rec + 2);
    uint16_t res1 = rd16(rec + 4) & 0x7FFF;
    int16_t type = (res1 < s->container.index_count)
                 ? (int16_t)s->container.index[res1].type : -1;
    jg_object *objs = jg_runtime_objects_mut(s->runtime);
    for (size_t i = 0; i < jg_runtime_object_count(s->runtime); i++) {
        if (objs[i].uid == uid) { objs[i].res1_type = type; return; }
    }
}

/* RESGETTYPE for builtins 95/101/102: map a uid through the variable store
   (set by tag 0x3B bind) to its container resource type. */
static int16_t scene_res_type(void *ctx, uint16_t uid) {
    jg_scene *s = ctx;
    int32_t res = jg_runtime_var_get(s->runtime, uid);
    if (res < 0 || (size_t)res >= s->container.index_count) return -1;
    return (int16_t)s->container.index[res].type;
}

/* A media uid (type 1 sprite or type 7 sound) to its resource index. The
   converted asset set carries the uid in its manifest, and a script pack has no
   media headers at all, so the set is consulted first; the shipped container is
   the fallback (it reads the uid out of the sprite/sound header). */
static bool scene_find_media_uid(const jg_scene *s, uint16_t type, uint16_t uid,
                                 size_t *res) {
    if (s->assets && jg_assets_find_uid(s->assets, type, uid, res)) return true;
    return jg_container_find_uid(&s->container, type, uid, res);
}

/* Resolve a type-15 frame entry's uid to a drawable type-1 sprite. A frame may
   name a type-10 hot-spot override instead of a sprite; then the referenced
   type-1 is drawn with the override hot spot. Returns false when the entry is
   not drawable (audio/behaviour timeline entries are skipped by the caller). */
static int frame_sprite_resolve(const jg_scene *s, uint16_t uid, size_t *sprite,
                                int16_t *hot_x, int16_t *hot_y) {
    if (scene_find_media_uid(s, 1, uid, sprite)) return 1;
    for (size_t i = 0; i < s->t10_count; i++) {
        if (s->t10[i].uid != uid) continue;
        jg_blob b;
        jg_error e;
        if (jg_container_resource(&s->container, s->t10[i].res, &b, &e) != JG_OK)
            return 0;
        if (b.size < 6) return 0;
        size_t si;
        if (!scene_find_media_uid(s, 1, rd16(b.data), &si)) return 0;
        *sprite = si;
        *hot_x = (int16_t)rd16(b.data + 2);
        *hot_y = (int16_t)rd16(b.data + 4);
        return 2;                     /* hot-spot override */
    }
    /* 1008:5fdc resolves EVERY frame word through the script variables first
       (`word < 0x159F -> DS:0x151E + 2*word`) and only then asks RESGETTYPE,
       so a frame held in a variable is a normal case, not a missing frame.
       The value stored there is a HANDLE (a container index), which is also
       what a literal word decodes to (`word + 0x7531` mod 0x10000 = the
       index), so the two paths agree by construction. The literal-uid scans
       above cannot match a word below 0x159F -- sprite header uids start at
       0x8ACF -- so adding this can only find frames the port used to drop. */
    uint16_t handle = uid;
    if (uid < 0x159F) handle = (uint16_t)jg_runtime_var_get(s->runtime, uid);
    if ((size_t)handle < s->container.index_count) {
        uint16_t type = s->container.index[handle].type;
        if (type == 1) { *sprite = handle; return 1; }
        if (type == 10) {             /* 1008:5a66 override by handle */
            jg_blob b;
            jg_error e;
            if (jg_container_resource(&s->container, handle, &b, &e) != JG_OK ||
                b.size < 6)
                return 0;
            uint16_t ref = rd16(b.data);
            size_t si;
            if (!scene_find_media_uid(s, 1, ref, &si)) {
                uint16_t rh = ref;
                if (ref < 0x159F) rh = (uint16_t)jg_runtime_var_get(s->runtime, ref);
                if ((size_t)rh >= s->container.index_count ||
                    s->container.index[rh].type != 1)
                    return 0;
                si = rh;
            }
            *sprite = si;
            *hot_x = (int16_t)rd16(b.data + 2);
            *hot_y = (int16_t)rd16(b.data + 4);
            return 2;
        }
    }
    return 0;
}

static bool scene_sprite_header(const jg_scene *s, size_t index,
                                jg_sprite_hdr *hdr);

/* The two allocations RESLOADRESOURCE (JUNGR01 1000:10e6) makes for a type-1
   sprite: the container bytes it reads first (`raw`, freed once the row
   decoder has run) and the expanded bitmap (`stride * rows`) that stays
   resident. A sprite the arena cannot hold would fail the way WINMALLOC
   returning 0 does; stage 1 only measures (`jungle/residency.h`). */
static bool scene_sprite_bytes(const jg_scene *s, size_t index,
                               uint32_t *raw, uint32_t *px) {
    jg_sprite_hdr h;
    if (!scene_sprite_header(s, index, &h)) return false;
    *px = (uint32_t)h.stride * (uint32_t)jg_sprite_rows(&h);
    *raw = 0;
    /* With a converted asset set the pixels come from a PNG, so the shipped
       RLE size is not what the port would read; the expanded size is the same
       and is what stays resident. */
    if (!(s->assets && jg_assets_has_sprite(s->assets, index)) &&
        index < s->container.index_count)
        *raw = s->container.index[index].size;
    return true;
}

/* The app's load hook, ctx+0x14 = FUN_1008_69e4(0, uid): load the frame's
   sprite (or take another reference) and say whether it fits. A uid that does
   not name a drawable sprite is not an error here -- the original's hook
   returns 0 for it too, and the port has always treated those frames as
   "nothing to draw" rather than failing the create (findings/bugdrop_intro_
   timeline.md section 11.2). */
static bool scene_sprite_acquire(void *ctx, uint16_t uid) {
    jg_scene *s = ctx;
    size_t index;
    int16_t hx, hy;
    if (frame_sprite_resolve(s, uid, &index, &hx, &hy) == 0) return true;
    uint32_t raw = 0, px = 0;
    if (!scene_sprite_bytes(s, index, &raw, &px)) return true;
    /* JG_TRACE_RESIDENCY=1: every load with the running totals, which is what
       turns "the arena must be smaller than this" into a number. */
    static int trace = -1;
    if (trace < 0) trace = getenv("JG_TRACE_RESIDENCY") != NULL;
    uint64_t before = s->residency.live_px;
    bool ok = jg_residency_acquire(&s->residency, (uint16_t)index, raw, px, NULL);
    if (trace && jg_residency_refs(&s->residency, (uint16_t)index) == 1)
        fprintf(stderr, "res: +res%u uid=%04x px=%u live=%llu -> %llu%s\n",
                (unsigned)index, uid, px, (unsigned long long)before,
                (unsigned long long)s->residency.live_px, ok ? "" : " REFUSED");
    return ok;
}

/* FUN_1008_69e4(1, uid): drop the reference the object's cache held. `evicted`
   says the cache overflowed (1000:6054) rather than the object went away. */
static void scene_sprite_release(void *ctx, uint16_t uid, bool evicted) {
    jg_scene *s = ctx;
    size_t index;
    int16_t hx, hy;
    if (frame_sprite_resolve(s, uid, &index, &hx, &hy) == 0) return;
    jg_residency_release(&s->residency, (uint16_t)index);
    if (evicted) jg_residency_note_eviction(&s->residency);
}

/* obj+0x40 (JUNGS01): the frame count of the object's *current* sprite bank
   -- the type-15 header's count at +2, or 1 for a bare type-1 resource. The
   frame-window setter FUN_1000_6364 rejects a window whose endpoints are not
   below this. -1 means "cannot tell" (not a drawable handle): the runtime then
   writes the window unconditionally. */
static int32_t scene_frame_count(void *ctx, uint16_t handle) {
    jg_scene *s = ctx;
    if ((size_t)handle >= s->container.index_count) return -1;
    uint16_t type = s->container.index[handle].type;
    if (type == 1) return 1;
    if (type != 15) return -1;
    jg_blob t15;
    jg_error e;
    if (jg_container_resource(&s->container, handle, &t15, &e) != JG_OK)
        return -1;
    if (t15.size < 4) return -1;
    return (int32_t)rd16(t15.data + 2);
}

/* Frame-bank lookup for type-13 kind 2: frame `frame` of the type-15 resource
   bound to `handle` resolves through its uid list to a type-1 sprite. */
static bool scene_frame_sprite(void *ctx, uint16_t handle, uint16_t frame,
                               uint16_t *sprite_res) {
    jg_scene *s = ctx;
    if ((size_t)handle >= s->container.index_count) return false;
    if (s->container.index[handle].type != 15) return false;
    jg_blob t15;
    jg_error e;
    if (jg_container_resource(&s->container, handle, &t15, &e) != JG_OK)
        return false;
    if (t15.size < 0x14) return false;
    uint16_t count = rd16(t15.data + 2);
    if (frame >= count) return false;
    uint16_t uid = rd16(t15.data + 0x14 + (size_t)frame * 2);
    size_t idx;
    int16_t hx, hy;
    if (frame_sprite_resolve(s, uid, &idx, &hx, &hy) == 0) return false;
    *sprite_res = (uint16_t)idx;
    return true;
}

/* Payload fetch for tag 0x05: the behaviour word resolves to a type-13
   resource index, which the runtime copies into its private block. */
static bool scene_res_payload(void *ctx, uint16_t handle, const uint8_t **data,
                              size_t *len) {
    jg_scene *s = ctx;
    if ((size_t)handle >= s->container.index_count) return false;
    jg_blob b;
    jg_error e;
    if (jg_container_resource(&s->container, handle, &b, &e) != JG_OK)
        return false;
    *data = b.data;
    *len = b.size;
    return b.size != 0;
}

static bool scene_res_data(void *ctx, uint16_t word, const uint8_t **data,
                           size_t *len) {
    jg_scene *s = ctx;
    int32_t res = jg_runtime_var_get(s->runtime, word);
    if (res < 0 || (size_t)res >= s->container.index_count) return false;
    if (s->container.index[res].type != 13) return false;
    jg_blob b;
    jg_error e;
    if (jg_container_resource(&s->container, (size_t)res, &b, &e) != JG_OK)
        return false;
    *data = b.data;
    *len = b.size;
    return b.size != 0;
}

/* World->screen origin for tag-0x04 region registration: the records carry
   world coordinates, everything else works in screen coordinates. */
static void scene_view_origin(void *ctx, int16_t *x, int16_t *y) {
    jg_scene *s = ctx;
    *x = (int16_t)s->vp_x;
    *y = (int16_t)s->vp_y;
}

/* The pixel hit/collision tests (builtins 134/138) live further down, after
   the object-rect helpers they share; forward-declare the dispatcher and the
   scene hit test builtin 111's hover tracking calls back into. */
static bool scene_hit_builtin(jg_scene *s, uint16_t fn, const int32_t *args,
                              uint16_t argc, int32_t *out);
static uint16_t scene_hit_test(void *ctx, int32_t x, int32_t y);

/* Builtin 112 (A_025 play/trigger on the active channel). Builtins 138
   (S_080) and 134 (S_048) are the pixel hit/collision tests. */
static bool scene_builtin(void *ctx, uint16_t fn, const int32_t *args,
                          uint16_t argc, int32_t *out) {
    jg_scene *s = ctx;
    *out = 0;
    if (fn == 134 || fn == 138)
        return scene_hit_builtin(s, fn, args, argc, out);
    if (fn != 112) return false;
    if (argc < 1) return true;

    /* A_025 (JUNGA01 seg 0x0EDE): the operand is the channel's play flag --
       `cmp 1 / sbb / inc` turns it into 0 or 1, chan+4 remembers it, and the
       helper at seg 0x349C calls waveOutRestart when it is 1 and waveOutPause
       when it is 0. Shipped enter/exit script pairs use exactly this: 112 1
       on press, 112 0 on release. */
    if (s->active_voice == 0) return true;
    if (args[0] == 0) jg_mixer_pause(&s->mixer, s->active_voice);
    else              jg_mixer_resume(&s->mixer, s->active_voice);
    return true;
}

/* String-handle resolution for the string cluster (builtin 57): the bit-15
   "resource string" namespace of 1008:e9c2, which the original dispatches to
   the resource library (CALLF 1110:022c, a separate string space -- section
   3.4 records handles up to 0x28F there). Treating `handle & 0x7FFF` as a
   container index is therefore a **placeholder**, not the decoded mapping;
   the group-B tripwire is that handle 0x803E names container resource 62,
   which is a type-14 command stream in every minigame that uses it. The
   payload is only accepted when it looks like a string resource: one
   printable ASCII run, NUL-terminated, with at most NUL padding after it.
   Anything else resolves to "" rather than letting a command stream's bytes
   reach strcmp (findings/string_builtin.md 5.3 / risk R2). Text really is
   unknown until Q1/Q4 are answered. Pool handles (bit 15 clear) belong to
   the runtime. */
static bool scene_string_get(void *ctx, uint16_t handle, const char **out) {
    jg_scene *s = ctx;
    if (!(handle & 0x8000)) return false;
    *out = "";
    size_t index = handle & 0x7FFFu;
    if (index >= s->container.index_count) return true;
    jg_blob b;
    jg_error e;
    if (jg_container_resource(&s->container, index, &b, &e) != JG_OK)
        return true;
    size_t n = 0;
    for (;;) {
        if (n >= b.size) return true;                   /* no terminator */
        uint8_t ch = b.data[n];
        if (ch == 0) break;
        if (ch < 0x20 || ch > 0x7E) return true;        /* not ASCII text */
        if (n + 1 >= JG_STRING_SLOT_SIZE) return true;  /* longer than a slot */
        n++;
    }
    for (size_t k = n + 1; k < b.size; k++)
        if (b.data[k] != 0) return true;                /* trailing data */
    char *slot = s->res_str[s->res_str_next];
    s->res_str_next = (s->res_str_next + 1) % JG_STR_CACHE;
    if (n) memcpy(slot, b.data, n);
    slot[n] = '\0';
    *out = slot;
    return true;
}

jg_scene *jg_scene_open(const char *path, jg_error *e) {
    jg_scene *s = calloc(1, sizeof *s);
    if (!s) { jg_error_set(e, "scene: out of memory"); return NULL; }

    if (jg_container_open(path, &s->container, e) != JG_OK) {
        free(s);
        return NULL;
    }
    if (path) {
        size_t n = strlen(path) + 1;
        s->path = malloc(n);
        if (s->path) memcpy(s->path, path, n);
    }

    s->active_audio = -1;
    s->bd_res = SIZE_MAX;
    /* Explicit, so the default policy is visible where it is chosen. */
    s->strings_from_names = false;
    jg_mixer_init(&s->mixer);
    jg_residency_init(&s->residency);
    /* Stage 1: no arena limit. Stage 2 calibrates this one number against the
       device's Bug Drop pair (93.0 % pre-roll / 94.8 % settled card), which is
       the only place the original's create visibly fails. */
    jg_residency_set_budget(&s->residency, 0);
    /* Index the type-10 hot-spot overrides once. */
    for (size_t i = 0; i < s->container.index_count; i++) {
        if (s->container.index[i].type != 10) continue;
        jg_blob b;
        jg_error e;
        if (jg_container_resource(&s->container, i, &b, &e) != JG_OK) continue;
        if (b.size < 6) continue;
        s->t10 = realloc(s->t10, (s->t10_count + 1) * sizeof *s->t10);
        if (!s->t10) break;
        s->t10[s->t10_count].uid = (uint16_t)(0x8ACF + i);
        s->t10[s->t10_count].res = (uint16_t)i;
        s->t10[s->t10_count].dx = (int16_t)rd16(b.data + 2);
        s->t10[s->t10_count].dy = (int16_t)rd16(b.data + 4);
        s->t10_count++;
    }

    jg_runtime_ops ops;
    memset(&ops, 0, sizeof ops);
    /* Script calls resolve against the container; bind records enrich the
       object table with resource types; builtin 112 plays audio. */
    ops.call_script = scene_call_script;
    ops.effect = scene_effect;
    ops.builtin = scene_builtin;
    ops.res_type = scene_res_type;
    ops.res_payload = scene_res_payload;
    ops.res_data = scene_res_data;
    ops.frame_sprite = scene_frame_sprite;
    ops.sprite_acquire = scene_sprite_acquire;
    ops.sprite_release = scene_sprite_release;
    ops.frame_count = scene_frame_count;
    ops.view_origin = scene_view_origin;
    ops.hit_test = scene_hit_test;
    ops.string_get = scene_string_get;
    ops.ctx = s;

    s->runtime = jg_runtime_create(&ops);
    if (!s->runtime) {
        jg_container_close(&s->container);
        free(s);
        jg_error_set(e, "scene: out of memory");
        return NULL;
    }

    if (jg_scene_load_inits(s, e) != JG_OK ||
        jg_scene_load_strings(s, e) != JG_OK) {
        jg_scene_close(s);
        return NULL;
    }
    return s;
}

void jg_scene_close(jg_scene *s) {
    if (!s) return;
    free(s->t10);
    if (s->bd_res != SIZE_MAX) jg_residency_release(&s->residency, (uint16_t)s->bd_res);
    free(s->bd_px);
    free(s->path);
    jg_runtime_destroy(s->runtime);
    jg_container_close(&s->container);
    free(s);
}

jg_container *jg_scene_container(jg_scene *s) { return &s->container; }
const jg_residency *jg_scene_residency(const jg_scene *s) {
    return s ? &s->residency : NULL;
}

bool jg_scene_attach_assets(jg_scene *s, jg_assets *a, jg_error *e) {
    if (!s) { jg_error_set(e, "scene: no scene"); return false; }
    /* The set is per container and taken from the same bytes, so a sprite it
       lacks (an exporter outlier) simply keeps coming from the container --
       the mix is visible to the identity test rather than fatal here. */
    s->assets = a;
    (void)e;
    return true;
}

const jg_blob *jg_scene_palette(const jg_scene *s) {
    if (!s) return NULL;
    if (s->assets) {
        const jg_blob *pal = jg_assets_palette(s->assets);
        if (pal) return pal;
    }
    return &s->container.palette;
}

jg_runtime  *jg_scene_runtime(jg_scene *s)  { return s->runtime; }
size_t       jg_scene_script_calls(const jg_scene *s) { return s->script_calls; }

size_t jg_scene_script_errors(const jg_scene *s) {
    if (!s) return 0;
    return s->script_errors + s->depth_stops +
           jg_runtime_frame_faults(s->runtime);
}

size_t jg_scene_script_noops(const jg_scene *s) {
    if (!s) return 0;
    return s->script_noops;
}

const char *jg_scene_script_error(const jg_scene *s) {
    if (!s) return "";
    if (s->first_script_error[0]) return s->first_script_error;
    if (s->depth_stops) return "script call refused (nesting cap)";
    if (jg_runtime_frame_faults(s->runtime)) return "locals window exhausted";
    return "";
}

jg_status jg_scene_load_inits(jg_scene *s, jg_error *e) {
    uint32_t off = s->container.slot_off[3];
    uint32_t size = s->container.slot_size[3];
    if (size == 0) return JG_OK;
    if (size % 4 != 0 || (size_t)off + size > s->container.size) {
        jg_error_set(e, "scene: slot 3 out of range or misaligned");
        return JG_ERR;
    }
    const uint8_t *p = s->container.data + off;
    for (uint32_t i = 0; i < size; i += 4) {
        uint16_t uid  = rd16(p + i);
        uint16_t init = rd16(p + i + 2);
        jg_runtime_var_set(s->runtime, uid, (int16_t)init);
    }
    return JG_OK;
}

jg_status jg_scene_load_strings(jg_scene *s, jg_error *e) {
    (void)e;
    /* Default policy: populate nothing. The pool's writer is not decodable
       from the shipped containers -- no script writes a slot (builtin 118 has
       zero call sites and tag 0x77 is absent) and the container stores no text
       the compared handles could name (findings/string_builtin.md Q2/Q4), so
       every slot stays "" and strcmp compares equal. The names-table
       hypothesis (container slot 4 = the only INI-key text in a container) is
       behind strings_from_names, default off until Q4/Q7 are answered. */
    if (!s->strings_from_names) return JG_OK;
    const char *name;
    for (size_t i = 0, slot = 0; slot < JG_STRING_SLOTS; i++, slot++) {
        if (!jg_container_name(&s->container, i, &name, NULL)) break;
        jg_runtime_string_set(s->runtime, (uint16_t)slot, name);
    }
    return JG_OK;
}

bool jg_scene_find_script(const jg_scene *s, uint32_t slot5_off,
                          size_t *index_out) {
    const jg_container *c = &s->container;
    for (size_t i = 0; i < c->index_count; i++) {
        if (c->index[i].type == 14 && c->index[i].off == slot5_off) {
            if (index_out) *index_out = i;
            return true;
        }
    }
    return false;
}

/* Run one script function by container index with no arguments.
   Diagnostic/replay aid: the shipped scripts address each other through
   counters, event slots and computed handles, so a tool that wants to inspect
   what one particular script does (e.g. JUNGBUGD's res113, the rules-card
   reveal behind the VK_F1 slot) has no other way in. Errors are recorded like
   any other call, and the call is counted in jg_scene_script_calls. */
void jg_scene_run_script(jg_scene *s, uint16_t index) {
    if (!s || !s->runtime) return;
    scene_call_script(s, index, NULL, 0);
}

void jg_scene_focus(jg_scene *s) {
    /* Focus gain (JUNGLE.EXE 1008:edbc, from the window proc's case 0x1c =
       WM_ACTIVATEAPP): run the script registered by tag 0x1D and move the
       pending focus script to the active slot. This is what starts the
       menu's idle chain -- res0 registers res16, res16 arms timer 0
       (res15 -> tag 0x13 for 10 s). The engine has no window messages, so
       it models a window that is always focused and calls this once after
       run_main; focus_done makes a second call a no-op (the original only
       acts when the focus state actually changes). */
    if (!s || !s->runtime || s->focus_done) return;
    s->focus_done = true;
    jg_runtime *rt = s->runtime;
    /* Tag 0x1D stores a script *uid* (handle + 0x8ACF, the same base the
       mouse-over bridge posts with), e.g. res0 registers res16 as 0x8ADF. */
    uint16_t uid = (uint16_t)jg_runtime_global_get(rt, 0x14E6);
    uint16_t fn = uid >= 0x8ACF ? (uint16_t)(uid - 0x8ACF) : (uint16_t)0;
    if (getenv("JG_TRACE_SCRIPTS"))
        fprintf(stderr, "focus: script uid 0x%04x -> fn %u\n", uid, fn);
    if (uid != 0 && fn < s->container.index_count)
        scene_call_script(s, fn, NULL, 0);
    /* FUN_1008_edbc: 14EE = 14F0; 14F0 = 0 (a pending focus script becomes
       active). Nothing in the engine reads them yet; kept for fidelity. */
    jg_runtime_global_set(rt, 0x14EE, jg_runtime_global_get(rt, 0x14F0));
    jg_runtime_global_set(rt, 0x14F0, 0);
}

jg_status jg_scene_run_main(jg_scene *s, int32_t *retval, jg_error *e) {
    size_t index;
    if (!jg_scene_find_script(s, 0, &index)) {
        jg_error_set(e, "scene: no main type-14 script (slot-5 offset 0)");
        return JG_ERR;
    }
    jg_blob b;
    if (jg_container_resource(&s->container, index, &b, e) != JG_OK)
        return JG_ERR;
    return jg_script_exec(s->runtime, b.data, b.size, retval, e);
}

size_t jg_scene_tick(jg_scene *s, uint32_t now_ms) {
    /* The original drains the deferred event queue from the message loop
       (JUNGLE.EXE 1008:0085 -> FUN_1008_35de), once per iteration: run the
       queued script events (tag-0x1E posts and the mouse-over notifications)
       before this frame's timer handlers. */
    jg_runtime_event_dispatch(s->runtime);
    /* 1008:4fae: release-settle timers (200 units), before the script timers. */
    jg_runtime_input_tick(s->runtime, now_ms);
    uint16_t fns[MAX_TIMERS_HINT];
    size_t n = jg_runtime_poll_timers(s->runtime, now_ms, fns, MAX_TIMERS_HINT);
    for (size_t i = 0; i < n; i++) {
        /* The record's word is a script *uid*, not an index: tag 0x13 stores a
           handle uid (index + 0x8ACF), the same form tag 0x1D stores the focus
           script in and the event queue stores its handler in. All 83 shipped
           timer records carry uid words (0x8ADD, 0x8B5E, 0xA564, ...), and the
           original resolves the word when the timer fires
           (FUN_1008_cfe2 -> FUN_1008_669c(0xE, uid)). Storing the word raw and
           calling it as a resource index made every timer in every scene a
           no-op, which is why nothing ever followed the idle chain.
           jg_runtime_var_get() is the uid resolver: uid >= 0x159F wraps to the
           handle (uid + 0x7531 = index), 0x13FE.. is a local slot, below that
           a global slot -- so a variable holding a handle works too. */
        int32_t fn = jg_runtime_var_get(s->runtime, fns[i]);
        scene_call_script(s, (uint16_t)fn, NULL, 0);
    }
    return n;
}

void jg_scene_set_mouse(jg_scene *s, int16_t x, int16_t y) {
    jg_runtime_set_mouse(s->runtime, x, y);
}

size_t jg_scene_mouse_button(jg_scene *s, int16_t x, int16_t y,
                             uint8_t button, bool down) {
    /* The click point is the button message's own position, not the last
       motion position: a click without a preceding move still lands. */
    jg_runtime_set_mouse(s->runtime, x, y);
    return jg_runtime_mouse_button(s->runtime, x, y, button, down);
}

size_t jg_scene_animate(jg_scene *s, uint32_t now_ms) {
    size_t fired = jg_runtime_behaviour_tick(s->runtime, now_ms);
    jg_runtime *rt = s->runtime;
    jg_object *objs = jg_runtime_objects_mut(rt);
    size_t n = jg_runtime_object_count(rt);
    for (size_t i = 0; i < n; i++) {
        jg_object *o = &objs[i];
        if (!o->visible || o->hidden) continue;
        /* Builtin 90/91 appended records (beh_owned): the behaviour walker
           (jg_runtime_behaviour_tick) owns that object's animation and its
           due_a/due_b timers. Ticking it here as well would let the generic
           re-arm skeleton below consume those deadlines and advance the
           frame, which the original (S_001 -> 4b16/35cc/3f34) does not do. */
        if (o->beh_owned) continue;

        /* Type-5 path follow (JUNGS01 FUN_1000_1868 + FUN_1000_1810).
           Timer B (due_b / interval_b) advances one frame per fire. */
        if (o->behavior == 5 && o->interval_b != 0) {
            uint16_t max = o->path_max;
            int16_t px1 = o->px1, py1 = o->py1;
            int16_t px2 = o->px2, py2 = o->py2;
            if (o->path_dynamic) {
                /* builtin 91 (S_069): P1/P2/max are uid references. */
                max = (uint16_t)jg_runtime_var_get(rt, o->max_uid);
                px1 = (int16_t)jg_runtime_var_get(rt, o->ux1);
                py1 = (int16_t)jg_runtime_var_get(rt, o->uy1);
                px2 = (int16_t)jg_runtime_var_get(rt, o->ux2);
                py2 = (int16_t)jg_runtime_var_get(rt, o->uy2);
                if (o->path_rel) {
                    px1 += o->px0; py1 += o->py0;
                    px2 += o->px0; py2 += o->py0;
                }
            }
            if (max != 0 && o->due_b && (int32_t)(now_ms - o->due_b) >= 0) {
                o->due_b += o->interval_b;
                o->frame++;
                if (o->frame <= max) {
                    o->x = jg_sprite_path_step(o->px0, px1, px2,
                                               o->frame, max);
                    o->y = jg_sprite_path_step(o->py0, py1, py2,
                                               o->frame, max);
                }
                o->visual_dirty = true;
                fired++;
            }
            continue;
        }

        /* Kinds 1, 9, 16 and 21 are no longer field-modelled: builtin 90/91
           appends them as records (beh_owned) and the behaviour walker owns
           them. What is left here are the constructors that still feed the
           decoded field model (5, 7, 8, 10, 11, 12, 15, 17, ...). */

        /* 16 (and 13/14/15/18) have no per-frame body; 21 is a
           callback/emit operation, not an animation. */
        if (o->behavior == 13 || o->behavior == 14 || o->behavior == 15 ||
            o->behavior == 16 || o->behavior == 18 || o->behavior == 21)
            continue;

        /* Generic re-arm skeleton (types 1/2/4/7/9/10/11/12/17...). */
        if (o->due_a && (int32_t)(now_ms - o->due_a) >= 0) {
            if (o->interval_a) o->due_a += o->interval_a;
            else               o->due_a = 0;
            o->frame++;
            o->visual_dirty = true;
            fired++;
        }
        if (o->due_b && (int32_t)(now_ms - o->due_b) >= 0) {
            if (o->interval_b) o->due_b += o->interval_b;
            else               o->due_b = 0;
            fired++;
        }
    }
    return fired;
}

size_t jg_scene_dispatch_key(jg_scene *s, uint16_t vk, bool pressed) {
    if (vk >= 256) return 0;
    const jg_event_slot *ev = &jg_runtime_events(s->runtime)[vk];
    uint16_t val = ev->slot[pressed ? 0 : 1];
    if (val == 0) return 0;
    int32_t fn = jg_runtime_var_get(s->runtime, val);   /* handle -> script idx */
    if (fn < 0 || (uint32_t)fn >= s->container.index_count) return 0;
    scene_call_script(s, (uint16_t)fn, NULL, 0);
    return 1;
}

/* Place a sprite in screen coordinates: the JUNGS01 1000:61DE box formula is
   world-relative, and the scene's centred world origin is added here -- the
   one place the world->screen mapping lives. */
static void scene_sprite_box(const jg_scene *s, const jg_sprite_hdr *h,
                             int32_t x, int32_t y, bool flip_x, bool flip_y,
                             int16_t rect[4]) {
    jg_sprite_box(h, x + s->vp_x, y + s->vp_y, flip_x, flip_y, rect);
}

/* ---- sprite source seam ------------------------------------------------ */

/* A type-1 sprite header, from the attached converted assets when they have
   this resource, else from the container's 20-byte header. Returns false when
   neither has it. */
static bool scene_sprite_header(const jg_scene *s, size_t index,
                                jg_sprite_hdr *hdr) {
    if (index >= s->container.index_count) return false;
    if (s->assets && jg_assets_sprite_header(s->assets, index, hdr)) return true;
    jg_blob res;
    jg_error e;
    if (jg_container_resource(&s->container, index, &res, &e) != JG_OK)
        return false;
    return jg_sprite_parse_header(&res, hdr, &e) == JG_OK;
}

/* Decode a type-1 sprite into DST as stride*count bytes in top-down display
   order -- the layout jg_sprite_decode writes -- from whichever source holds
   it. Fills *hdr with the (re-parsed) header, exactly as jg_sprite_decode
   does. */
static bool scene_sprite_pixels(const jg_scene *s, size_t index,
                                uint8_t *dst, size_t dst_cap,
                                jg_sprite_hdr *hdr) {
    jg_error e;
    if (s->assets && jg_assets_has_sprite(s->assets, index))
        return jg_assets_sprite_decode(s->assets, index, dst, dst_cap, hdr, &e)
               == JG_OK;
    if (index >= s->container.index_count) return false;
    jg_blob res;
    if (jg_container_resource(&s->container, index, &res, &e) != JG_OK)
        return false;
    return jg_sprite_decode(&res, dst, dst_cap, hdr, &e) == JG_OK;
}

static bool render_sprite(jg_scene *s, size_t sprite_index,
                          const jg_sprite_hdr *hdr_in,
                          uint8_t *frame, int w, int h, int pitch,
                          int x, int y, bool mirror, int16_t rect[4]) {
    if (sprite_index >= s->container.index_count) return false;

    jg_sprite_hdr hdr;
    if (hdr_in) hdr = *hdr_in;
    else if (!scene_sprite_header(s, sprite_index, &hdr)) return false;
    int rows = (int)jg_sprite_rows(&hdr);
    size_t want = (size_t)hdr.stride * (size_t)rows;
    uint8_t *px = malloc(want ? want : 1);
    if (!px) return false;
    jg_sprite_hdr dhdr = hdr;
    if (!scene_sprite_pixels(s, sprite_index, px, want, &dhdr)) {
        free(px);
        return false;
    }
    /* Both decoders re-derive the header (jg_sprite_decode re-parses the
       resource, the asset path refills from the manifest); keep a
       caller-supplied hot-spot override (type-10 frame entry) for the box. */
    hdr = dhdr;
    if (hdr_in) { hdr.hot_x = hdr_in->hot_x; hdr.hot_y = hdr_in->hot_y; }

    int16_t box[4];
    scene_sprite_box(s, &hdr, x, y, mirror, false, box);
    int dx = box[0], dy = box[1];
    jg_blit_indexed(frame, w, h, pitch, dx, dy,
                    px, hdr.stride, hdr.width, rows, mirror);
    if (rect) {
        rect[0] = box[0];
        rect[1] = box[1];
        rect[2] = box[2];
        rect[3] = box[3];
    }
    free(px);
    return true;
}

/* Resolve which type-1 sprite an object should draw, plus its header and
   pixel row count, without decoding pixels. */
static bool resolve_sprite(jg_scene *s, jg_object *o,
                           size_t *sprite_index, jg_sprite_hdr *hdr,
                           int *rows) {
    bool hot_override = false;
    int16_t hot_x = 0, hot_y = 0;
    if (o->res1_type == 1) {
        *sprite_index = o->res1;
    } else if (o->res1_type == 15) {
        jg_blob t15;
        jg_error e;
        if (jg_container_resource(&s->container, o->res1, &t15, &e) != JG_OK)
            return false;
        if (t15.size < 0x14) return false;
        uint16_t count = rd16(t15.data + 2);
        if (count == 0) return false;
        uint16_t f = (uint16_t)o->frame % count;
        uint16_t uid = rd16(t15.data + 0x14 + (size_t)f * 2);
        /* 1000:606e: the object's own cache, else the load hook. A refusal
           fails the resolution, exactly as 1278 does when the first frame
           cannot be loaded. */
        if (!jg_runtime_frame_acquire(s->runtime, o, uid)) return false;
        int mode = frame_sprite_resolve(s, uid, sprite_index, &hot_x, &hot_y);
        if (mode == 0) return false;
        hot_override = (mode == 2);
    } else {
        return false;
    }
    if (!scene_sprite_header(s, *sprite_index, hdr)) return false;
    if (hot_override) { hdr->hot_x = hot_x; hdr->hot_y = hot_y; }
    *rows = (int)jg_sprite_rows(hdr);
    return true;
}

static void sprite_rect(const jg_scene *s, const jg_object *o,
                        const jg_sprite_hdr *hdr, int rows, int16_t rect[4]) {
    (void)rows;                      /* rows == hdr->count for both codecs */
    scene_sprite_box(s, hdr, o->x, o->y, o->mirror, o->flip_v, rect);
}

/* Union of `b` into `a` (screen rects). */
static void rect_union(int16_t a[4], const int16_t b[4]) {
    if (b[0] < a[0]) a[0] = b[0];
    if (b[1] < a[1]) a[1] = b[1];
    if (b[2] > a[2]) a[2] = b[2];
    if (b[3] > a[3]) a[3] = b[3];
}

/* Rect an object occupies without drawing it: the union of its kind-2 part
   boxes when it has a part set, else its single sprite box. */
static bool object_rect(jg_scene *s, jg_object *o, int16_t rect[4]) {
    if (o->part_count) {
        bool any = false;
        for (uint8_t i = 0; i < o->part_count; i++) {
            jg_sprite_hdr hdr;
            if (!scene_sprite_header(s, o->part_sprite[i], &hdr)) continue;
            int16_t r[4];
            scene_sprite_box(s, &hdr, o->x, o->y, o->mirror, o->flip_v, r);
            if (!any) { memcpy(rect, r, sizeof r); any = true; }
            else rect_union(rect, r);
        }
        return any;
    }
    size_t sprite_index;
    jg_sprite_hdr hdr;
    int rows;
    if (!resolve_sprite(s, o, &sprite_index, &hdr, &rows)) return false;
    sprite_rect(s, o, &hdr, rows, rect);
    return true;
}

/* ---- pixel hit/collision tests (builtins 138 / 134) -------------------

   Both are per-pixel transparency tests: palette index 0 is transparent and
   the sample is taken in the sprite's own coordinates, mirrored by the
   object's flip flags (JUNGS01 1000:304e). A composite object is tested part
   by part, each part box placed by the same jg_sprite_box rule the renderer
   uses. Decoded sprites are cached for the duration of one builtin call so
   the pairwise composite test (at most 4 x 4 pairs) does not decode the same
   sprite repeatedly; the cache is bounded and freed before returning. */

typedef struct {
    uint16_t      res;
    bool          ok;
    jg_sprite_hdr hdr;
    uint8_t      *px;      /* jg_sprite_decode order (top-down display) */
} hit_sprite;

#define HIT_SPRITE_MAX (JG_MAX_PARTS * 2 + 2)   /* both part sets + both wholes */

typedef struct {
    hit_sprite s[HIT_SPRITE_MAX];
    size_t     n;
} hit_cache;

typedef struct {
    uint16_t sprite;    /* type-1 resource index */
    int16_t  rect[4];   /* screen box, placed like the renderer places it */
} hit_piece;

static jg_object *scene_object(jg_scene *s, uint16_t handle) {
    jg_runtime *rt = s->runtime;
    jg_object *objs = jg_runtime_objects_mut(rt);
    size_t n = jg_runtime_object_count(rt);
    for (size_t i = 0; i < n; i++)
        if (objs[i].handle == handle) return &objs[i];
    return NULL;
}

static const hit_sprite *hit_sprite_get(jg_scene *s, hit_cache *c,
                                        uint16_t res) {
    for (size_t i = 0; i < c->n; i++)
        if (c->s[i].res == res) return &c->s[i];
    if (c->n >= HIT_SPRITE_MAX) return NULL;

    hit_sprite *h = &c->s[c->n++];
    memset(h, 0, sizeof *h);
    h->res = res;

    if (!scene_sprite_header(s, res, &h->hdr)) return h;
    size_t want = (size_t)h->hdr.stride * (size_t)h->hdr.count;
    h->px = malloc(want ? want : 1);
    if (!h->px) return h;
    if (!scene_sprite_pixels(s, res, h->px, want, &h->hdr)) {
        free(h->px);
        h->px = NULL;
        return h;
    }
    h->ok = true;
    return h;
}

static void hit_cache_free(hit_cache *c) {
    for (size_t i = 0; i < c->n; i++) free(c->s[i].px);
    c->n = 0;
}

/* One pixel of a decoded sprite. `x`/`y` are box-relative; the flip flags
   mirror them into source coordinates (0 <= x < width, 0 <= y < count). */
static bool hit_sprite_opaque(const hit_sprite *h, bool mirror, bool flip_v,
                              int32_t x, int32_t y) {
    if (!h || !h->ok) return false;
    if (x < 0 || y < 0 || x >= (int32_t)h->hdr.width ||
        y >= (int32_t)h->hdr.count) return false;
    if ((uint32_t)h->hdr.width > h->hdr.stride) return false;   /* malformed */
    if (mirror) x = (int32_t)h->hdr.width - 1 - x;
    if (flip_v) y = (int32_t)h->hdr.count - 1 - y;
    return h->px[(size_t)y * (size_t)h->hdr.stride + (size_t)x] != 0;
}

/* The pieces a hit test walks: one per kind-2 part, or the object's single
   current sprite as one piece. Returns the piece count (0 = no sprite). */
static uint8_t object_pieces(jg_scene *s, jg_object *o,
                             hit_piece pieces[JG_MAX_PARTS]) {
    if (o->part_count) {
        uint8_t n = 0;
        for (uint8_t i = 0; i < o->part_count && i < JG_MAX_PARTS; i++) {
            jg_sprite_hdr hdr;
            if (!scene_sprite_header(s, o->part_sprite[i], &hdr)) continue;
            scene_sprite_box(s, &hdr, o->x, o->y, o->mirror, o->flip_v,
                             pieces[n].rect);
            pieces[n].sprite = o->part_sprite[i];
            n++;
        }
        return n;
    }
    size_t sprite_index;
    jg_sprite_hdr hdr;
    int rows;
    if (!resolve_sprite(s, o, &sprite_index, &hdr, &rows)) return 0;
    if (sprite_index > UINT16_MAX) return 0;
    pieces[0].sprite = (uint16_t)sprite_index;
    sprite_rect(s, o, &hdr, rows, pieces[0].rect);
    return 1;
}

/* S_080 (JUNGS01 1000:6798): point hit test. Status (+0x4E) gates unless
   +0x5D overrides, then the object rect, then +0x5E rect-only, then the
   pixels: the single sprite, or every kind-2 part whose own box holds the
   point. */
static int32_t hit_test_point(jg_scene *s, jg_object *o, int32_t x,
                              int32_t y) {
    if (!o->visible && !o->hit_when_hidden) return 0;

    int16_t rect[4];
    if (!object_rect(s, o, rect)) return 0;
    if (x < rect[0] || x >= rect[2] || y < rect[1] || y >= rect[3]) return 0;
    if (o->hit_rect_only) return 1;

    hit_piece pieces[JG_MAX_PARTS];
    uint8_t n = object_pieces(s, o, pieces);
    hit_cache cache;
    memset(&cache, 0, sizeof cache);
    int32_t hit = 0;
    for (uint8_t i = 0; i < n && !hit; i++) {
        if (x < pieces[i].rect[0] || x >= pieces[i].rect[2] ||
            y < pieces[i].rect[1] || y >= pieces[i].rect[3]) continue;
        const hit_sprite *h = hit_sprite_get(s, &cache, pieces[i].sprite);
        if (hit_sprite_opaque(h, o->mirror, o->flip_v,
                              x - pieces[i].rect[0],
                              y - pieces[i].rect[1]))
            hit = 1;
    }
    hit_cache_free(&cache);
    return hit;
}

/* S_048 (JUNGS01 1000:09be): collision query. Group and status gates, then
   the rect intersection; a composite side is tested part by part (1000:081e,
   0854, 0920), a non-composite side as one whole sprite, and the pixel
   compare (1000:2306) succeeds on the first spot where both are opaque. */
static int32_t hit_test_collide(jg_scene *s, jg_object *a, jg_object *b,
                                bool force_a, bool force_b,
                                bool same_group) {
    if (same_group && a->group != b->group) return 0;
    if (!a->visible && !force_a) return 0;
    if (!b->visible && !force_b) return 0;

    int16_t ra[4], rb[4];
    if (!object_rect(s, a, ra) || !object_rect(s, b, rb)) return 0;
    if (!(ra[0] < rb[2] && ra[2] > rb[0] &&
          ra[1] < rb[3] && ra[3] > rb[1])) return 0;

    hit_piece pa[JG_MAX_PARTS], pb[JG_MAX_PARTS];
    uint8_t na = object_pieces(s, a, pa);
    uint8_t nb = object_pieces(s, b, pb);
    if (na == 0 || nb == 0) return 0;

    hit_cache cache;
    memset(&cache, 0, sizeof cache);
    int32_t hit = 0;
    for (uint8_t i = 0; i < na && !hit; i++) {
        for (uint8_t j = 0; j < nb && !hit; j++) {
            int32_t l = pa[i].rect[0] > pb[j].rect[0] ? pa[i].rect[0]
                                                     : pb[j].rect[0];
            int32_t t = pa[i].rect[1] > pb[j].rect[1] ? pa[i].rect[1]
                                                     : pb[j].rect[1];
            int32_t r = pa[i].rect[2] < pb[j].rect[2] ? pa[i].rect[2]
                                                     : pb[j].rect[2];
            int32_t bo = pa[i].rect[3] < pb[j].rect[3] ? pa[i].rect[3]
                                                      : pb[j].rect[3];
            if (l >= r || t >= bo) continue;
            /* Defensive: wrapped int16 boxes could otherwise describe an
               enormous scan region. Shipped content never approaches this. */
            if ((int64_t)(r - l) * (int64_t)(bo - t) > (int64_t)1 << 22) continue;
            const hit_sprite *ha = hit_sprite_get(s, &cache, pa[i].sprite);
            const hit_sprite *hb = hit_sprite_get(s, &cache, pb[j].sprite);
            if (!ha || !hb || !ha->ok || !hb->ok) continue;
            for (int32_t y = t; y < bo && !hit; y++) {
                for (int32_t x = l; x < r; x++) {
                    if (!hit_sprite_opaque(ha, a->mirror, a->flip_v,
                                           x - pa[i].rect[0],
                                           y - pa[i].rect[1]))
                        continue;
                    if (hit_sprite_opaque(hb, b->mirror, b->flip_v,
                                          x - pb[j].rect[0],
                                          y - pb[j].rect[1])) {
                        hit = 1;
                        break;
                    }
                }
            }
        }
    }
    hit_cache_free(&cache);
    return hit;
}

/* Builtins 134 (S_048) and 138 (S_080) sit behind the type-15 gate
   (FUN_1008_6782): each handle must name a *bound* type-15 object. A destroyed
   object keeps its type and handle (only alive/visible are cleared), exactly
   as JUNGS01's bank entry survives S_010, so `alive` is deliberately not part
   of the gate -- the status byte is, and it clears on destroy. */
static bool scene_hit_builtin(jg_scene *s, uint16_t fn, const int32_t *args,
                              uint16_t argc, int32_t *out) {
    *out = 0;
    if (fn == 138) {
        if (argc < 3) return true;
        jg_object *o = scene_object(s, (uint16_t)args[0]);
        if (!o || o->res1_type != 15) return true;
        *out = hit_test_point(s, o, (int32_t)(int16_t)args[1],
                              (int32_t)(int16_t)args[2]);
        return true;
    }
    if (argc < 5) return true;
    jg_object *a = scene_object(s, (uint16_t)args[0]);
    jg_object *b = scene_object(s, (uint16_t)args[1]);
    if (!a || !b || a->res1_type != 15 || b->res1_type != 15) return true;
    *out = hit_test_collide(s, a, b, args[2] != 0, args[3] != 0,
                            args[4] != 0);
    return true;
}

/* S_029 (JUNGS01 1000:6888): the scene hit test -- the topmost object under
   the point, or 0. JUNGS01 walks the view's sprite list from the top and
   tests each sprite's box, status flags and pixel mask; the object table is
   the engine's equivalent list (objects render in table order, so the last
   one is on top) and hit_test_point is the per-object body (S_080). Two
   details of the DLL body are not reproduced: the view playfield bounds
   (view+0x862) -- the whole frame is the playfield at 1:1 -- and the
   separate hot-region tracker FUN_1008_2310. The handle returned is what the
   script receives as the second argument: S_022 reads the sprite's owner id.
   A handler must be registered for it to be called (the original gates on
   DS:0x1518), and hidden objects stay hittable, exactly as 138 behaves. */
uint16_t jg_scene_hit_object(jg_scene *s, int32_t x, int32_t y) {
    return scene_hit_test(s, x, y);
}

static uint16_t scene_hit_test(void *ctx, int32_t x, int32_t y) {
    jg_scene *s = ctx;
    jg_runtime *rt = s->runtime;
    jg_object *objs = jg_runtime_objects_mut(rt);
    size_t n = jg_runtime_object_count(rt);
    for (size_t i = n; i-- > 0; )
        if (hit_test_point(s, &objs[i], x, y)) return objs[i].handle;
    return 0;
}

/* Draw one object: its kind-2 parts (each at the object anchor) or its single
   sprite. Returns false when nothing was drawn. */
static bool render_object(jg_scene *s, jg_object *o, uint8_t *frame,
                          int w, int h, int pitch, int16_t rect[4]) {
    if (o->part_count) {
        bool any = false;
        for (uint8_t i = 0; i < o->part_count; i++) {
            int16_t r[4];
            if (!render_sprite(s, o->part_sprite[i], NULL, frame, w, h, pitch,
                               o->x, o->y, o->mirror, r))
                continue;
            if (!any) { memcpy(rect, r, sizeof r); any = true; }
            else rect_union(rect, r);
        }
        return any;
    }
    size_t sprite_index;
    jg_sprite_hdr hdr;
    int rows;
    if (!resolve_sprite(s, o, &sprite_index, &hdr, &rows)) return false;
    return render_sprite(s, sprite_index, &hdr, frame, w, h, pitch,
                         o->x, o->y, o->mirror, rect);
}

/* Pick and decode the tag-0x06 page that matches the render target. The
   record's two uids are the 800x600 and 640x480 variants; prefer an exact
   size match, else the largest variant that fits, else the first one. Decoded
   once per (resource, size) choice and cached in the scene. */
static void backdrop_prepare(jg_scene *s, int w, int h) {
    if (!s->bd_bound) return;

    size_t cand[2];
    jg_sprite_hdr hdr[2];
    size_t n = 0;
    for (int i = 0; i < 2; i++) {
        if (!s->bd_uid[i]) continue;
        size_t idx;
        if (!scene_find_media_uid(s, 1, s->bd_uid[i], &idx)) continue;
        if (!scene_sprite_header(s, idx, &hdr[n])) continue;
        cand[n] = idx;
        n++;
    }
    if (!n) return;

    size_t pick = 0;
    bool exact = false;
    for (size_t i = 0; i < n; i++) {
        if (hdr[i].width == (uint16_t)w && hdr[i].count == (uint16_t)h) {
            pick = i;
            exact = true;
            break;
        }
    }
    if (!exact) {
        size_t area = 0;
        for (size_t i = 0; i < n; i++) {
            if (hdr[i].width > (uint16_t)w || hdr[i].count > (uint16_t)h)
                continue;
            size_t a = (size_t)hdr[i].width * hdr[i].count;
            if (a > area) { area = a; pick = i; }
        }
    }

    if (cand[pick] == s->bd_res && s->bd_px) return;   /* already cached */

    /* The backdrop is a real WINMALLOC of the *whole page* (up to 480,000 px
       for an 800x600 intro page), so it belongs in the residency ledger: it is
       the largest thing a scene holds and the arena model is meaningless
       without it. Release the old page before taking the new one, as the
       original frees the previous backdrop. */
    if (s->bd_res != SIZE_MAX) jg_residency_release(&s->residency, (uint16_t)s->bd_res);
    free(s->bd_px);
    s->bd_px = NULL;
    s->bd_res = SIZE_MAX;

    jg_sprite_hdr hh;
    if (!scene_sprite_header(s, cand[pick], &hh)) return;
    size_t want = (size_t)hh.stride * (size_t)hh.count;
    uint8_t *px = malloc(want ? want : 1);
    if (!px) return;
    if (!scene_sprite_pixels(s, cand[pick], px, want, &hh)) {
        free(px);
        return;
    }
    s->bd_px = px;
    s->bd_hdr = hh;
    s->bd_res = cand[pick];
    /* Pin the page in the ledger for as long as the cache holds it. */
    if (!jg_residency_acquire(&s->residency, (uint16_t)s->bd_res, 0,
                              (uint32_t)want, NULL))
        fprintf(stderr, "residency: backdrop %zu refused\n", cand[pick]);
}

size_t jg_scene_link_count(const jg_scene *s) {
    return s ? s->link_count : 0;
}

const char *jg_scene_link_name(const jg_scene *s, size_t index) {
    if (!s || index >= s->link_count) return NULL;
    return s->link_names[index];
}

const char *jg_scene_pending_scene(const jg_scene *s) {
    if (!s || s->link_count == 0) return NULL;
    if (s->link_request < 1 || s->link_request > (int16_t)s->link_count)
        return NULL;
    return s->link_names[s->link_request - 1];
}

void jg_scene_set_viewport(jg_scene *s, int w, int h) {
    s->vp_x = w > 0 ? (w - 1) / 2 : 0;
    s->vp_y = h > 0 ? (h - 1) / 2 : 0;
    s->vp_w = w;
    s->vp_h = h;
}

const char *jg_scene_path(const jg_scene *s) {
    return s && s->path ? s->path : "";
}

bool jg_scene_take_link(jg_scene *s, char *out, size_t cap) {
    if (!s || !out || cap == 0) return false;
    const char *want = jg_scene_pending_scene(s);
    if (!want) return false;
    snprintf(out, cap, "%s", want);
    s->link_request = 0;              /* one switch per request */
    return true;
}

jg_scene *jg_scene_follow_link(jg_scene *s, const char *assets_dir,
                               jg_error *e) {
    char name[64];
    if (!jg_scene_take_link(s, name, sizeof name)) return NULL;

    /* Same directory as the container we were opened from. */
    char path[1024];
    const char *cur = jg_scene_path(s);
    const char *slash = strrchr(cur, '/');
    if (slash) {
        size_t n = (size_t)(slash - cur) + 1;
        if (n + strlen(name) + 1 > sizeof path) return NULL;
        memcpy(path, cur, n);
        snprintf(path + n, sizeof path - n, "%s", name);
    } else {
        snprintf(path, sizeof path, "%s", name);
    }

    jg_scene *next = jg_scene_open(path, e);
    if (!next) {
        /* The containers store the names in lower case ("jungshot.bin") while
           the shipped files are upper case, and the original reads them on a
           case-insensitive filesystem. Retry with the name upper-cased before
           giving up -- every shipped .BIN is upper case. */
        /* Only the basename: the directory keeps its own case. */
        char *base = strrchr(path, '/');
        base = base ? base + 1 : path;
        for (char *c = base; *c; c++)
            if (*c >= 'a' && *c <= 'z') *c = (char)(*c - 'a' + 'A');
        next = jg_scene_open(path, e);
    }
    if (!next) return NULL;           /* the old scene stays valid */
    if (assets_dir && *assets_dir) {
        jg_assets *a = jg_assets_open(assets_dir, e);
        if (a) jg_scene_attach_assets(next, a, e);
    }
    jg_scene_set_viewport(next, s->vp_w, s->vp_h);
    if (jg_scene_run_main(next, NULL, e) != JG_OK) {
        jg_scene_close(next);
        return NULL;
    }
    jg_scene_focus(next);             /* the new screen's WM_ACTIVATEAPP */
    jg_scene_close(s);
    return next;
}

size_t jg_scene_render(jg_scene *s, uint8_t *frame, int w, int h, int pitch) {
    size_t drawn = 0;

    backdrop_prepare(s, w, h);
    if (s->bd_px) {
        int16_t box[4];
        scene_sprite_box(s, &s->bd_hdr, 0, 0, false, false, box);
        jg_blit_indexed(frame, w, h, pitch, box[0], box[1], s->bd_px,
                        s->bd_hdr.stride, s->bd_hdr.width, s->bd_hdr.count,
                        false);
    }
    jg_runtime *rt = s->runtime;
    jg_object *objs = jg_runtime_objects_mut(rt);
    size_t n = jg_runtime_object_count(rt);

    for (size_t i = 0; i < n; i++) {
        jg_object *o = &objs[i];
        if (!o->visible || o->hidden) continue;
        int16_t rect[4];
        if (!render_object(s, o, frame, w, h, pitch, rect)) continue;
        drawn++;
        /* advance the dirty-rect cache: previous <- current <- just drawn */
        o->pr_left = o->r_left;   o->pr_top = o->r_top;
        o->pr_right = o->r_right; o->pr_bottom = o->r_bottom;
        o->r_left = rect[0];      o->r_top = rect[1];
        o->r_right = rect[2];     o->r_bottom = rect[3];
    }
    return drawn;
}

typedef struct { int16_t l, t, r, b; } dirty_rect;

static bool dirty_intersects(const dirty_rect *a, const dirty_rect *b) {
    return a->l < b->r && a->r > b->l && a->t < b->b && a->b > b->t;
}

#define DIRTY_MAX 512

size_t jg_scene_render_dirty(jg_scene *s, uint8_t *frame, int w, int h,
                             int pitch, const uint8_t *backdrop) {
    jg_runtime *rt = s->runtime;
    jg_object *objs = jg_runtime_objects_mut(rt);
    size_t n = jg_runtime_object_count(rt);

    dirty_rect dirty[DIRTY_MAX];
    size_t ndirty = 0;

    /* Pass A: resolve current rects; a dirty rect is the previous + current
       rect of every changed object, plus the previous rect of hidden ones. */
    for (size_t i = 0; i < n; i++) {
        jg_object *o = &objs[i];
        dirty_rect prev = { o->pr_left, o->pr_top, o->pr_right, o->pr_bottom };
        if (!o->visible || o->hidden) {
            if (prev.r > prev.l && prev.b > prev.t && ndirty < DIRTY_MAX)
                dirty[ndirty++] = prev;
            o->pr_left = o->pr_top = o->pr_right = o->pr_bottom = 0;
            o->r_left = o->r_top = o->r_right = o->r_bottom = 0;
            continue;
        }

        int16_t rect[4];
        if (!object_rect(s, o, rect)) {
            o->r_left = o->r_top = o->r_right = o->r_bottom = 0;
            continue;
        }
        dirty_rect cur = { rect[0], rect[1], rect[2], rect[3] };

        if (o->visual_dirty) {
            if (prev.r > prev.l && prev.b > prev.t && ndirty < DIRTY_MAX)
                dirty[ndirty++] = prev;
            if (cur.r > cur.l && cur.b > cur.t && ndirty < DIRTY_MAX)
                dirty[ndirty++] = cur;
        }
        o->r_left = cur.l; o->r_top = cur.t;
        o->r_right = cur.r; o->r_bottom = cur.b;
    }

    /* Erase: restore backdrop pixels inside every dirty rect. */
    for (size_t d = 0; d < ndirty; d++) {
        int x0 = dirty[d].l < 0 ? 0 : dirty[d].l;
        int y0 = dirty[d].t < 0 ? 0 : dirty[d].t;
        int x1 = dirty[d].r > w ? w : dirty[d].r;
        int y1 = dirty[d].b > h ? h : dirty[d].b;
        if (x0 >= x1 || y0 >= y1) continue;
        for (int y = y0; y < y1; y++)
            memcpy(frame + (size_t)y * pitch + x0,
                   backdrop + (size_t)y * pitch + x0, (size_t)(x1 - x0));
    }

    /* Pass B: redraw changed objects and any object overlapping a dirty rect,
       then advance the previous-rect cache and clear the dirty flag. */
    size_t drawn = 0;
    for (size_t i = 0; i < n; i++) {
        jg_object *o = &objs[i];
        if (!o->visible || o->hidden) continue;
        dirty_rect cur = { o->r_left, o->r_top, o->r_right, o->r_bottom };
        bool hit = false;
        for (size_t d = 0; d < ndirty; d++)
            if (dirty_intersects(&cur, &dirty[d])) { hit = true; break; }
        if (!hit) continue;

        int16_t rect[4];
        if (render_object(s, o, frame, w, h, pitch, rect))
            drawn++;
        o->pr_left = o->r_left; o->pr_top = o->r_top;
        o->pr_right = o->r_right; o->pr_bottom = o->r_bottom;
        o->visual_dirty = false;
    }
    return drawn;
}
