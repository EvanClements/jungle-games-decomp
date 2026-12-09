#include "jungle/runtime.h"
#include "jungle/sprite.h"
#include "jungle/stream.h"
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GLOBAL_VARS  0x13FEu    /* uid 0x0000 .. 0x13FD (globals) */
#define LOCAL_BASE   0x13FE     /* first local uid (frame slot 0) */
#define LOCAL_RANGE  0x1A1u     /* 0x13FE..0x159E inclusive = 417 words */
#define MAX_FRAMES   30u        /* local-window stack depth; the script
                                   nesting guard (DS:0x1514) is in scene.c */
#define LOCALS_CAP   (LOCAL_RANGE * (MAX_FRAMES + 1))
#define GLOBAL_COUNT 0x10000u   /* one int32 per DS word address */
#define MAX_STEPS    1000000u
#define MAX_OBJECTS  256u
#define MAX_TIMERS   20u
#define EVENT_COUNT  256u
#define EVENT_QUEUE_MAX 40u     /* DS:0x40B2 limit (0x28 records) */

/* One deferred script event: JUNGLE.EXE's 0x12-byte record at DS:0x5771
   (handler uid @+2, arg1 @+6, arg2 @+8) reduced to the three words the engine
   uses. Both the tag-0x1E poster (FUN_1008_ea92) and the mouse-over bridge
   append here. */
typedef struct {
    uint16_t target;    /* handler uid: var_get(target) is the script handle */
    uint16_t arg1;      /* resolved arg 0, parked in uid 0x13FE */
    uint16_t arg2;      /* resolved arg 1, parked in uid 0x13FF */
} jg_script_event;

typedef struct { uint8_t action, latch, state; } jg_keyact;
typedef struct {
    uint16_t history, current, buttons, script;
    uint8_t  remap;
} jg_input_player;

struct jg_runtime {
    int32_t       *vars;      /* GLOBAL_VARS entries, uid-indexed */
    int32_t        locals[LOCALS_CAP];
    /* Index of local uid 0x13FE's word. The locals region DESCENDS: uid
       0x13FE+k lives at locals[fp - k], mirroring the original's address
       arithmetic `[DS:0x10AC] + 0x27FC - 2*uid` (FUN_1008_1bf2 case 0x02/0x04,
       FUN_1008_2020). See jg_runtime_var_read_cb. */
    int32_t        fp;
    uint32_t       frame_faults;   /* script calls refused: no locals room */
    int32_t       *globals;   /* GLOBAL_COUNT entries, address-indexed */
    uint32_t       rng;
    uint32_t       now;
    uint32_t       pause_base;  /* now at the moment the clock was paused */
    bool           paused;
    /* See jg_runtime_refuse_create_once: the one resource index whose next
       create fails (0 = none). */
    uint16_t       refuse_create_uid;
    bool           tag20_enabled;   /* see jg_runtime_enable_tag20 */
    jg_runtime_ops ops;
    jg_expr_env    env;
    jg_object      objects[MAX_OBJECTS];
    size_t         object_count;
    size_t         behaviour_inert; /* dispatch calls with no engine body */
    bool           kind21_busy;     /* FUN_1000_43be's ctx+0xA7F latch */
    jg_timer       timers[MAX_TIMERS];
    size_t         timer_count;
    jg_event_slot  events[EVENT_COUNT];
    uint8_t        keys[256];
    /* Builtin 107 (FUN_1008_5066): the two action-key chords, DS:0x3C +
       slot*12 -- six u16 VK codes per player. Written by the script, not yet
       consumed: the binding pass FUN_1008_4fde and the FUN_1008_4e6e key
       poller it feeds are unported. */
    uint16_t       chord[JG_CHORD_SLOTS][JG_CHORD_WORDS];
    /* P3 key-action layer (see runtime.h). The state bytes come from the
       shipped image, not from scripts: record order 0..5 -> field order
       3,5,7,6,1,2 -> up,down,left,right,button1,button2. */
    jg_keyact      keyact[JG_INPUT_ACTIONS];
    uint8_t        action_mask[JG_INPUT_ACTIONS];   /* DS:0x48D1 */
    uint8_t        input_owner[256];                /* DS:0x48CB */
    jg_input_player input_player[JG_INPUT_PLAYERS];
    struct { uint8_t action; uint32_t due; bool live; }
                   input_settle[JG_INPUT_SETTLE];
    bool           input_disabled;                  /* DS:0x5A5D */
    /* Builtin 137 (1008:1a3a -> FUN_1008_488e): the two player input-device
       slots at DS:0x44BA, reduced to kind + attached state. The polling
       backend (joySetCapture/GetKeyState) is a platform concern. */
    jg_input_device input_device[JG_INPUT_SLOTS];
    /* The string pool (DS:0x10A0 descriptor's 128-byte slots). The original
       keeps one table per resource file; the engine keeps a single pool per
       runtime, which reproduces every shipped strcmp site (all intra-scene). */
    char           strings[JG_STRING_SLOTS][JG_STRING_SLOT_SIZE];
    /* Builtin 111 (mouse-over handler): the registration, the object last
       reported under the pointer and the pointer position (JUNGLE.EXE DS:0x1518
       / DS:0x151A). */
    uint16_t       cursor_script;
    uint16_t       cursor_hover;
    int16_t        mouse_x, mouse_y;
    bool           mouse_valid;     /* the platform reported a position */
    /* Tag-0x04 click regions (DS:0x55D9, count in DS:0x55DD). The original
       heap-grows the table; the engine caps it (see JG_MAX_HOT_GROUPS) and
       drops the 33rd region -- a bounded divergence, no shipped container
       registers more than 8. */
    jg_hot_group   hot_groups[JG_MAX_HOT_GROUPS];
    size_t         hot_count;
    /* Tag-0x04 object half: payload word +0 / byte +0x0E per resource handle
       (FUN_1008_2dc0's 0x7b58 -> 0x784a -> payload writes). Kept by handle
       rather than on the object because the record writes the *loaded type-15
       payload* and need not have instantiated an object. */
    jg_click_slot  click_slots[JG_MAX_CLICK_SLOTS];
    size_t         click_count;
    bool           click_all_disabled;  /* 0x3788(1): every slot starts off */
    /* The deferred event queue (DS:0x5771, count in DS:0x40B2): tag-0x1E posts
       and the mouse-over notifications share it. */
    jg_script_event event_queue[EVENT_QUEUE_MAX];
    size_t          event_queue_count;
};

static uint16_t rd16(const uint8_t *b, size_t p) {
    return (uint16_t)(b[p] | (uint16_t)(b[p + 1] << 8));
}
static int16_t rds16(const uint8_t *b, size_t p) {
    return (int16_t)rd16(b, p);
}

/* ---- variable store -------------------------------------------------- */

/* The locals window descends from the frame base. Proof (2026-12-04): the
   original's uid resolver is

       uid <  0x13FE : addr = 2*uid + DS:0x151E            (static/global slot)
       uid >= 0x13FE : addr = [DS:0x10AC] + 0x27FC - 2*uid  (frame local)

   in FUN_1008_1bf2 (push.var / push.addr) and FUN_1008_2020; the token-0x0D
   handler FUN_1008_1b5e parks argument k at exactly that address, which is
   why a callee reads parameter k at uid 0x13FE+k. It also means a callee's
   slot k aliases the caller's slot (frame_size + k) -- see
   findings/script_frames.md. The engine keeps the same uid space but indexes
   its flat window downward, so `uid - LOCAL_BASE` is subtracted. */
static int32_t local_slot(const jg_runtime *rt, uint16_t uid) {
    return rt->fp - (int32_t)(uid - LOCAL_BASE);
}

int32_t jg_runtime_var_read_cb(void *ctx, uint16_t uid) {
    jg_runtime *rt = ctx;
    if (uid >= 0x159F) return (int16_t)(uid + 0x7531); /* handle, 16-bit wrap */
    if (uid >= LOCAL_BASE) {
        int32_t i = local_slot(rt, uid);
        if (i < 0 || i >= (int32_t)LOCALS_CAP) return 0;   /* outside window */
        return rt->locals[i];
    }
    return rt->vars[uid];
}

void jg_runtime_var_write_cb(void *ctx, uint16_t uid, int32_t val) {
    jg_runtime *rt = ctx;
    if (uid >= 0x159F) return;                          /* handles are read-only */
    if (uid >= LOCAL_BASE) {
        int32_t i = local_slot(rt, uid);
        if (i < 0 || i >= (int32_t)LOCALS_CAP) return;
        rt->locals[i] = (int16_t)val;
        return;
    }
    rt->vars[uid] = (int16_t)val;                       /* engine word truncation */
}

void jg_runtime_var_set(jg_runtime *rt, uint16_t uid, int32_t val) {
    jg_runtime_var_write_cb(rt, uid, val);
}

int32_t jg_runtime_var_get(const jg_runtime *rt, uint16_t uid) {
    return jg_runtime_var_read_cb((void *)rt, uid);
}

uint32_t jg_runtime_frame_faults(const jg_runtime *rt) {
    return rt ? rt->frame_faults : 0;
}

/* ---- string pool ------------------------------------------------------ */

void jg_runtime_string_set(jg_runtime *rt, uint16_t index, const char *s) {
    if (!rt || index >= JG_STRING_SLOTS) return;
    size_t n = s ? strlen(s) : 0;
    if (n >= JG_STRING_SLOT_SIZE) n = JG_STRING_SLOT_SIZE - 1;
    if (n) memcpy(rt->strings[index], s, n);
    rt->strings[index][n] = '\0';
}

const char *jg_runtime_string_get(const jg_runtime *rt, uint16_t index) {
    if (!rt || index >= JG_STRING_SLOTS) return "";
    return rt->strings[index];
}

/* 1008:e9c2 as decompiled (findings/string_builtin.md section 9.1):

       if (handle == 0) return far(0);
       if (handle & 0x8000) return CALLF 1110:022c(handle & 0x7FFF, hInstance);
       idx = (handle & 0x7FFF) - 1;
       if (count <= idx) return far(0);
       return pool + (idx << 7);

   The bit-15 branch never touches the slot pool (it has no -1 adjustment),
   so a handle the hook declines resolves to "" instead of indexing a slot. */
const char *jg_runtime_string_resolve(const jg_runtime *rt, uint16_t handle) {
    if (!rt) return "";
    if (handle == 0) return NULL;
    if (handle & 0x8000) {
        const char *s = NULL;
        if (rt->ops.string_get && rt->ops.string_get(rt->ops.ctx, handle, &s))
            return s ? s : "";
        return "";
    }
    uint32_t index = (uint32_t)(handle & 0x7FFFu) - 1u;   /* 1-based */
    if (index >= JG_STRING_SLOTS) return "";
    return rt->strings[index];
}

/* ---- object table ---------------------------------------------------- */

static jg_object *object_by_handle(jg_runtime *rt, uint16_t handle);

jg_object *jg_runtime_object_create(jg_runtime *rt, uint16_t handle,
                                        uint16_t res_index, int16_t res_type) {
    return jg_runtime_object_create_keyed(rt, handle, res_index, res_type, 0);
}

jg_object *jg_runtime_object_create_keyed(jg_runtime *rt, uint16_t handle,
                                          uint16_t res_index, int16_t res_type,
                                          uint16_t group) {
    jg_object *o = object_by_handle(rt, handle);
    if (o) {
        /* CreateDispatch(15, uid) on an instantiated object is a no-op: the
           original returns the existing JUNGS01 object and keeps its current
           type-15 bank. Re-initialising here silently undid tag 0x18 rebinds
           (res557 re-points object uid 0x8D12 at res1004; the next tag 0x05
           on the same object put res1 back to the old resource). */
        return o;
    }
    if (rt->object_count >= MAX_OBJECTS) return NULL;
    /* 1000:1122-1113c: scan back from the end while the resident key is
       greater than the new one, shift the tail up a slot, insert there. The
       shipped scenes depend on it: the device's ctx list reads back in key
       order (0, 10, 30, 31, 40..., 28000, 29000, 29001, 30000), and that order
       is the draw order. */
    size_t at = rt->object_count;
    while (at > 0 && rt->objects[at - 1].group > group) {
        rt->objects[at] = rt->objects[at - 1];
        at--;
    }
    o = &rt->objects[at];
    memset(o, 0, sizeof *o);
    rt->object_count++;
    o->uid = (uint16_t)(handle - 0x7531);   /* script-visible uid literal */
    o->handle = handle;
    o->res1 = res_index;
    o->res1_type = res_type;
    o->group = group;
    o->alive = true;
    o->visible = true;
    o->visual_dirty = true;
    return o;
}

static jg_object *object_by_handle(jg_runtime *rt, uint16_t handle) {
    for (size_t i = 0; i < rt->object_count; i++)
        if (rt->objects[i].handle == handle) return &rt->objects[i];
    return NULL;
}

/* CreateDispatch(15, uid) equivalent for the v1 object table: find the
   type-15 behavior object for `handle`, or create it. `handle` is the
   synthetic uid handle (uid + 0x7531); its uid is recovered by the same
   subtraction the original builtin 90/91 handler performs. */
/* FUN_1008_5e9a's group-key read: the type-15 payload's +0x0C word resolved
   through the uid rule is what it pushes to S_009 as obj+0x38 (1008:5f13 ->
   5f4a). Returns false on the unset 0xFFFF sentinel (S_009 fails on it, so the
   object is never created). */
static uint16_t resolve_word(jg_runtime *rt, uint16_t word);

static bool payload_group(jg_runtime *rt, uint16_t handle, uint16_t *key) {
    *key = 0;
    if (!rt->ops.res_payload) return true;
    const uint8_t *p = NULL;
    size_t n = 0;
    if (!rt->ops.res_payload(rt->ops.ctx, handle, &p, &n) || n < 0x0E) {
        if (getenv("JG_TRACE_GROUP"))
            fprintf(stderr, "group handle=%#06x: no payload (n=%u)\n",
                    (unsigned)handle, (unsigned)n);
        return true;
    }
    uint16_t init = rd16(p, 0x0C);
    if (init == 0xFFFF) return false;
    *key = resolve_word(rt, init);
    if (getenv("JG_TRACE_GROUP"))
        fprintf(stderr, "group handle=%#06x init=%#06x -> %#06x (%u)\n",
                (unsigned)handle, (unsigned)init, (unsigned)*key, (unsigned)*key);
    return true;
}

static jg_object *object_find_or_create_behavior(jg_runtime *rt,
                                                 uint16_t handle) {
    jg_object *o = object_by_handle(rt, handle);
    if (o) return o;
    /* The handle is the type-15 resource index; binding that resource lets
       resolve_sprite walk its frame list. 91/90/101 reach the table through
       here, and the original's single instantiation path (FUN_1008_5e9a)
       always applies the payload's group key, so this does too. */
    uint16_t group = 0;
    payload_group(rt, handle, &group);
    return jg_runtime_object_create_keyed(rt, handle, handle, 15, group);
}

static jg_object *object_by_uid(jg_runtime *rt, uint16_t uid) {
    for (size_t i = 0; i < rt->object_count; i++)
        if (rt->objects[i].uid == uid) return &rt->objects[i];
    return NULL;
}

/* ---- object animation timers (S_036/S_041/S_040/S_059) ------------- */

void jg_object_arm_b(jg_object *o, uint16_t lo, uint16_t hi, uint32_t now_ms) {
    (void)hi;                       /* engine intervals are 16-bit ms */
    o->interval_b = lo;
    o->due_b = now_ms + o->interval_b;
    o->due_a = now_ms + o->interval_a;
}

void jg_object_arm_a(jg_object *o, uint16_t lo, uint16_t hi, uint32_t now_ms) {
    (void)hi;
    o->interval_a = lo;
    o->due_b = now_ms + o->interval_b;
    o->due_a = now_ms + o->interval_a;
}

void jg_object_set_due_b(jg_object *o, uint32_t due) { o->due_b = due; }
void jg_object_set_due_a(jg_object *o, uint32_t due) { o->due_a = due; }

jg_object *jg_runtime_arm_timers(jg_runtime *rt, uint16_t uid,
                                 uint16_t interval_a, uint16_t interval_b,
                                 uint32_t now_ms) {
    jg_object *o = object_by_uid(rt, uid);
    if (!o) return NULL;
    jg_object_arm_b(o, interval_b, 0, now_ms);   /* S_041 first */
    jg_object_arm_a(o, interval_a, 0, now_ms);   /* then S_036 */
    return o;
}

/* Resolve a script word to its handle (resource index), mirroring the VM's
   resolve(): <0x13FE static slot, 0x13FE..0x159E frame local, else word+0x7531.
   jg_runtime_var_get implements exactly that. A frame slot's number is its
   offset from the frame base: uid 0x13FE + k is local k (see
   jg_runtime_var_read_cb), which is how shipped streams read their
   parameters -- 4255 reads of v13FE, none of v159E. */
static uint16_t resolve_word(jg_runtime *rt, uint16_t word) {
    return (uint16_t)jg_runtime_var_get(rt, word);
}

static jg_object *object_by_arg(jg_runtime *rt, uint16_t word) {
    return object_by_handle(rt, resolve_word(rt, word));
}

static void beh_unbind(jg_object *o);   /* FUN_1000_56c2's record teardown */

/* ---- the object's frame cache (JUNGS01 1000:5f14 / 5ea2 / 6054) --------

   `1000:606e` resolves each frame through a 20-entry list on the object
   (base obj+0x2C, count obj+0x42, 6-byte {ofs, seg, uid} entries). A hit is
   moved to the front; a miss is loaded through the app's hook and inserted at
   the front, and the 21st entry evicts the tail with a release. The port keeps
   the uid and lets the scene's hook size and count the resource, so an entry
   is a reference that lives exactly as long as the entry does.

   Everything that needs a sprite for an object goes through this: the
   create's first frame (1000:1278), the draw and rect paths, and the kind-2
   part list. That is what makes the residency ledger see the same pattern the
   original's WINMALLOC does. */

static int cache_find(const jg_object *o, uint16_t uid) {
    for (uint8_t i = 0; i < o->frame_cache_n; i++)
        if (o->frame_cache[i] == uid) return (int)i;
    return -1;
}

bool jg_runtime_frame_acquire(jg_runtime *rt, jg_object *o, uint16_t uid) {
    if (!rt || !o) return true;
    int at = cache_find(o, uid);
    if (at == 0) return true;                    /* 5f14's fast path */
    if (at > 0) {                                /* hit: promote to the front */
        memmove(&o->frame_cache[1], &o->frame_cache[0],
                (size_t)at * sizeof o->frame_cache[0]);
        o->frame_cache[0] = uid;
        return true;
    }
    if (rt->ops.sprite_acquire && !rt->ops.sprite_acquire(rt->ops.ctx, uid))
        return false;                            /* WINMALLOC said no */
    if (o->frame_cache_n == JG_FRAME_CACHE) {     /* 5ea2: evict the tail */
        uint16_t victim = o->frame_cache[JG_FRAME_CACHE - 1];
        if (rt->ops.sprite_release)
            rt->ops.sprite_release(rt->ops.ctx, victim, true);
        o->frame_cache_n--;
    }
    memmove(&o->frame_cache[1], &o->frame_cache[0],
            (size_t)o->frame_cache_n * sizeof o->frame_cache[0]);
    o->frame_cache[0] = uid;
    o->frame_cache_n++;
    return true;
}

void jg_runtime_frame_release_all(jg_runtime *rt, jg_object *o) {
    if (!o) return;
    if (rt && rt->ops.sprite_release)
        for (uint8_t i = 0; i < o->frame_cache_n; i++)
            rt->ops.sprite_release(rt->ops.ctx, o->frame_cache[i], false);
    o->frame_cache_n = 0;
}

/* 1008:5fdc -- the create's frame walk, and what it loads.

   The payload's +2 is the count and +0x14 the word list. 5e9a copies the count
   into +4 first (`*(u16*)(p+4) = *(u16*)(p+2)`), so the shipped payload's +4 is
   not the count. `+0x10` is the "strict" flag:

     strict  (p+0x10 != 0): only types 1/0x10/10 are frames, and each is stored
                            in the frame array as a uid with no segment, i.e.
                            DEFERRED -- 1278 loads just the first.
     default (p+0x10 == 0): every word goes through FUN_1008_669c, which LOADS
                            it (type 1 `59d2`, type 10 `5a66`, type 13 `5bb2`,
                            ...), so the whole list is resident by the time the
                            create returns.

   That second path is why the arena matters at all: shipped payloads carry
   16-40 words each (res537 is a type-13 behaviour word followed by 20
   sprites), so a load chain touches hundreds of sprites. The port used to load
   only each object's first frame, which under-counts exactly the pressure this
   model exists to measure.

   A word naming a resource whose loader is not modelled (behaviour 13, audio 7,
   cache 4/8) is skipped: 669c returning 0 for it aborts the create in the
   original, which section 11.2 of findings/bugdrop_intro_timeline.md measured
   to be far too strict for this port. */
static bool object_acquire_frames(jg_runtime *rt, jg_object *o,
                                  uint16_t handle) {
    if (!rt->ops.res_payload) return true;
    const uint8_t *p = NULL;
    size_t n = 0;
    if (!rt->ops.res_payload(rt->ops.ctx, handle, &p, &n)) return true;
    if (n < 0x16) return true;
    uint16_t count = rd16(p, 2);
    if (count == 0) return true;
    bool strict = n >= 0x12 && rd16(p, 0x10) != 0;
    for (uint16_t k = 0; k < count; k++) {
        if (0x14 + 2u * k + 2u > n) break;
        uint16_t w = rd16(p, 0x14 + 2u * k);
        int16_t t = rt->ops.res_type ? rt->ops.res_type(rt->ops.ctx, w) : -1;
        if (t != 1 && t != 10 && t != 16) {
            if (t == 4 || t == 7 || t == 8 || t == 9 || t == 0xB || t == 0xC ||
                t == 0xD || t == 0xE || t == 0xF) continue;
            return false;   /* FUN_1008_669c: default -> 0, so 5fdc fails */
        }
        if (!jg_runtime_frame_acquire(rt, o, w)) return false;
        if (strict) break;                    /* 1278: only the first */
    }
    return true;
}

static bool refuse_this_create(jg_runtime *rt, uint16_t handle);

/* Tag 0x02 / 0x05 creation: resolve the word, ask the container for the
   resource type, and only type 15 has a real create case (the type-1 slot in
   the dispatcher is leftover DOS-stub code). The handle is the resource
   index, so the object binds to that resource directly. */
static jg_object *object_create_from_word(jg_runtime *rt, uint16_t word) {
    int16_t type = rt->ops.res_type ? rt->ops.res_type(rt->ops.ctx, word) : -1;
    uint16_t handle = resolve_word(rt, word);
    if (type != 15) return NULL;
    /* The device's one failed load (see jg_runtime_refuse_create_once): the
       create behaves as if FUN_1008_6866's RESLOADRESOURCE returned 0, i.e.
       nothing is instantiated. */
    if (refuse_this_create(rt, handle)) return NULL;
    /* Type-15 payload +0x0C is the uid of the object's *initial sprite*,
       passed to S_009 by FUN_1008_5e9a. 0 means "none" and 0xFFFF is the
       unset uid-table sentinel: S_009 fails on it, so the object is never
       created -- this is why JUNGMAIN's PAUSE board (uid 0xFFFF) is absent
       from the captured menu (that gate lifted agreement 74.4% -> 93.0%).
       Any *other* value is resolved to a sprite handle; when the lookup is
       out of range (e.g. res1924's +0x0C = 0x8ACE, which resolves to 0xFFFF)
       the original still creates the object, just without an initial sprite.
       The earlier rule rejected every out-of-range resolution, which kept
       JUNGMain's frog (res1924, 1.6k px of the reference) from ever
       existing. */
    uint16_t group = 0;
    if (!payload_group(rt, handle, &group)) return NULL;
    jg_object *o = jg_runtime_object_create_keyed(rt, handle, handle, 15, group);
    if (o && !object_acquire_frames(rt, o, handle)) {
        /* FUN_1008_56c2: tear the half-built object down again. */
        o->alive = false;
        o->visible = false;
        beh_unbind(o);
        return NULL;
    }
    return o;
}

/* ---- type-13 behaviour blocks (S_039 / FUN_1000_45b2 / FUN_1000_4b16) ----

   A tag-0x05 record binds the type-13 resource at its behaviour uid. The
   original LocalAllocs a private copy of the payload (S_039, JUNGS01
   1000:4c8c): the record interpreters rewrite resolved uids, counters and
   armed flags in place, so two objects driven by the same resource must not
   share storage. This port keeps the same model with a bounded heap copy.

   Record framing is the DLL's kind-size table at DS:0x0BCE. It is zero in
   the image and filled by FUN_1000_4554 at start-up; the values recovered
   there (2026-12-04) match tools/parse7l.py's TYPE13_SIZES exactly --
   findings/behaviour_records.md section 1. Kind 6 is a loop record
   {count, reload, back_offset} and kind 20 is the only variable-length kind:
   its second word is the total record size (see beh_tick's case 20). */

#define BEH_NONE 0xFFFFu
#define BEH_NO_GATE 0xFFFFu     /* frame count unknown: no window guard */
#define BEH_CHAIN_LIMIT 4096u   /* pathological loop guard */

static uint16_t beh_record_size(const jg_object *o, uint16_t off) {
    /* FUN_1000_4554 fills this table at DS:0x0BCE with
       {1:10, 2:14, 3:2, 4:2, 5:30, 6:8, 7:10, 8:2, 9:22, 10:8, 11:6, 12:8,
        13:4, 14:4, 15:8, 16:6, 17:4, 18:4, 19:2, 20:4, 21:14, 22:12}
       (kind 20's word is only a fallback: its size is the u16 at +2). The port
       used to leave 3/4/18/19/20/21 at 0, which is only harmless while no
       shipped block contains them -- builtin 91 appends a kind-21 record, so
       its 14-byte framing is load-bearing now (findings/behaviour_records.md
       section 1). */
    static const uint8_t sizes[23] = {
        0, 10, 14, 2, 2, 30, 8, 10, 2, 22, 8, 6, 8,
        4, 4, 8, 6, 4, 4, 2, 4, 14, 12
    };
    if (off + 2 > o->beh_size) return 0;
    uint16_t kind = rd16(o->beh_data, off);
    if (kind == 20) {
        if (off + 4 > o->beh_size) return 0;
        uint16_t size = rd16(o->beh_data, off + 2);
        return size >= 4 ? size : 0;
    }
    return kind < 23 ? sizes[kind] : 0;
}

static uint16_t beh_get16(const jg_object *o, uint16_t off) {
    return (uint32_t)off + 2 <= o->beh_size ? rd16(o->beh_data, off) : 0;
}
static uint8_t beh_get8(const jg_object *o, uint16_t off) {
    return off < o->beh_size ? o->beh_data[off] : 0;
}
static void beh_put8(jg_object *o, uint16_t off, uint8_t v) {
    if (off < o->beh_size) o->beh_data[off] = v;
}
static void beh_put16(jg_object *o, uint16_t off, uint16_t v) {
    if ((uint32_t)off + 2 > o->beh_size) return;
    o->beh_data[off] = (uint8_t)(v & 0xFF);
    o->beh_data[off + 1] = (uint8_t)(v >> 8);
}
static int16_t beh_geti16(const jg_object *o, uint16_t off) {
    return (int16_t)beh_get16(o, off);
}

static void beh_unbind(jg_object *o) {
    free(o->beh_data);
    o->beh_data = NULL;
    o->beh_size = 0;
    o->beh_cursor = 0;
    o->beh_kind = 0;
    o->beh_latched = false;
    o->beh_animated = false;
    o->beh_dirty = false;
    o->beh_frame_first = o->beh_frame_last = 0;
    /* The part set is object state (obj+0x2E/+0x4C), so it survives an
       unbind: the original only frees the behaviour block. */
    o->due_a = o->due_b = 0;
    o->interval_a = o->interval_b = 0;
}

/* FUN_1000_4164: advance past the current record and return the next one,
   consuming kind-6 loop-control records on the way. Returns BEH_NONE at the
   block end (the caller then runs S_010's unbind). */
static uint16_t beh_next_record(jg_object *o) {
    uint8_t *d = o->beh_data;
    uint16_t off;
    if (o->beh_cursor) {
        off = (uint16_t)(o->beh_cursor - 1);
        uint16_t size = beh_record_size(o, off);
        if (size < 2 || (uint32_t)off + size > o->beh_size) return BEH_NONE;
        off = (uint16_t)(off + size);
    } else {
        off = 0;
    }
    for (uint32_t guard = 0; guard < BEH_CHAIN_LIMIT; guard++) {
        if ((uint32_t)off + 2 > o->beh_size) return BEH_NONE;
        uint16_t kind = rd16(d, off);
        if (kind != 6) return off;
        if ((uint32_t)off + 8 > o->beh_size) return BEH_NONE;
        uint16_t count = rd16(d, off + 2);
        uint16_t reload = rd16(d, off + 4);
        uint16_t target = rd16(d, off + 6);
        if (o->beh_loop_break || count == 1) {
            /* Reload and fall through the loop-control record. */
            d[off + 2] = (uint8_t)(reload & 0xFF);
            d[off + 3] = (uint8_t)(reload >> 8);
            off = (uint16_t)(off + 8);
        } else {
            if (count) {
                count--;
                d[off + 2] = (uint8_t)(count & 0xFF);
                d[off + 3] = (uint8_t)(count >> 8);
            }
            if ((uint32_t)target + 2 > o->beh_size) return BEH_NONE;
            off = target;
        }
    }
    return BEH_NONE;
}

/* FUN_1000_37ca: the only anchor writer. `relative` adds to the current
   position; both proceeds update the dirty-rect flag. */
static void beh_move(jg_object *o, bool relative, int16_t x, int16_t y) {
    o->x = relative ? (int16_t)(o->x + x) : x;
    o->y = relative ? (int16_t)(o->y + y) : y;
    o->visual_dirty = true;
    o->beh_moved = true;         /* obj+0x4F */
}

/* resolve() for one block word. */
static uint16_t beh_resolve(jg_runtime *rt, const jg_object *o, uint16_t off) {
    return resolve_word(rt, beh_get16(o, off));
}

/* FUN_1000_45b2 kind 7 / FUN_1000_41d6: mirror flags + optional relative move. */
static void beh_apply_mirror_move(jg_runtime *rt, jg_object *o, uint16_t off) {
    bool flip_h = beh_resolve(rt, o, off + 2) == 0;
    bool flip_v = beh_resolve(rt, o, off + 4) == 0;
    int16_t dx = (int16_t)beh_resolve(rt, o, off + 6);
    int16_t dy = (int16_t)beh_resolve(rt, o, off + 8);
    if (o->mirror != flip_h || o->flip_v != flip_v)
        o->visual_dirty = true;
    o->mirror = flip_h;
    o->flip_v = flip_v;
    if (dx || dy) {
        beh_move(o, true, dx, dy);
        o->beh_dirty = true;
    }
}

/* obj+0x40, the sprite bank's frame count, or BEH_NO_GATE when the port
   cannot know it. */
static uint16_t beh_frame_total(jg_runtime *rt, const jg_object *o) {
    if (!rt->ops.frame_count) return BEH_NO_GATE;
    int32_t n = rt->ops.frame_count(rt->ops.ctx, o->res1);
    return n < 0 ? BEH_NO_GATE : (uint16_t)n;
}

/* FUN_1000_6364 (JUNGS01 1000:6364, decoded 2026-12-07): the frame-window
   setter shared by kind 1 and kind 15.

     int 6364(last, first, current, obj)     // stdcall, rightmost first

   The argument order comes from the callers' push blocks (1000:46ab for kind
   1, 1000:4a6d for kind 15), so the callee's param_1 = last, param_2 = first,
   param_3 = current, param_4 = obj. If either window endpoint is not a valid
   frame of the object's sprite bank -- frame count at obj+0x40 -- the call
   returns 0 and writes *nothing*: no window, no current frame, no
   animated/redraw flag (1000:636f-637a). Otherwise

     obj+0x48 = first, obj+0x4a = last, obj+0x53 = first <= last,
     obj+0x55 = last != first, obj+0x51 = 1 (redraw request),
     obj+0x46 = current clamped into the window,
     return    = |last - first| + 1                          (the wait count)

   The engine's +0x48/+0x4a/+0x53 are beh_frame_first/last/ascending, +0x46 is
   `frame` (the pending frame the redraw helper 36a2 consumes) and +0x55 is
   beh_animated. */
static uint16_t beh_frame_window(jg_runtime *rt, jg_object *o,
                                 uint16_t first, uint16_t last,
                                 uint16_t current) {
    uint16_t total = beh_frame_total(rt, o);
    if (total != BEH_NO_GATE && (first >= total || last >= total)) return 0;
    o->beh_frame_first = first;
    o->beh_frame_last = last;
    o->beh_frame_ascending = first <= last;
    o->beh_animated = last != first;
    o->visual_dirty = true;                  /* obj+0x51: redraw request */
    if (first <= last) {
        o->frame = (current < first || current > last) ? first : current;
        return (uint16_t)(last - first + 1);
    }
    o->frame = (current < last || current > first) ? first : current;
    return (uint16_t)(first - last + 1);
}

/* FUN_1000_44e8(record): kind 5/9's step count from the distance and a speed.
   `record+0x14` is the speed word (0 counts as 1) and is overwritten with
   ceil(max(|dx|, |dy|) / speed). Script 113's card passes speed 32 and has to
   travel 394 rows, i.e. 13 steps, which is the slide the device shows. */
static void beh_steps_from_speed(jg_object *o, uint16_t off) {
    int32_t dx = (int32_t)beh_geti16(o, off + 0x0A) - beh_geti16(o, off + 0x0E);
    int32_t dy = (int32_t)beh_geti16(o, off + 0x0C) - beh_geti16(o, off + 0x10);
    if (dx < 0) dx = -dx;
    if (dy < 0) dy = -dy;
    int32_t dist = dx > dy ? dx : dy;
    int32_t speed = beh_get16(o, off + 0x14);
    if (speed == 0) speed = 1;
    beh_put16(o, off + 0x14,
              (uint16_t)(dist / speed + (dist % speed != 0 ? 1 : 0)));
}

/* The uid encoding every 21-case constructor applies to a value: `word -
   0x7531`, which is the same wrap as `+0x8ACF` (the two bases are equal modulo
   65536). FUN_1000_45b2's remap-table lookup resolves it back. */
static uint16_t beh_enc(int32_t v) { return (uint16_t)((uint32_t)v - 0x7531u); }

/* FUN_1000_5324: builtin 90's constructors rewind the block before appending
   (end = base, current = base), so FUN_1000_5d06 then writes at the base and
   the object's behaviour array ends up holding just the new record. Builtin
   91 (S_069) appends without the rewind. The port drops the contents and
   leaves the block un-entered; the caller either makes the record current
   (beh_start_at_record_and_tick) or enters it (beh_enter_chain). */
static void beh_rewind(jg_object *o) {
    o->beh_size = 0;
    o->beh_cursor = 0;
    o->beh_kind = 0;
    o->beh_loop_break = false;          /* +0x5A, cleared by 5324 */
    /* +0x54 is also cleared; the port has no field for it (43be sets it as a
       "re-enter on the way out" latch, which the walker does not model). */
}

/* FUN_1000_52c6 -> FUN_1000_5d06: append one record to the object's behaviour
   block, preserving the walk position. An object can therefore hold several
   records at once (the walker runs them in order); only tag 0x05's S_039
   *replaces* the block. */
static bool beh_append(jg_object *o, const uint8_t *rec, uint16_t len) {
    if (len < 2 || len > JG_BEHAVIOUR_MAX) return false;
    uint32_t size = (uint32_t)o->beh_size + len;
    if (size > JG_BEHAVIOUR_MAX) return false;
    uint8_t *p = realloc(o->beh_data, size);
    if (!p) return false;
    memcpy(p + o->beh_size, rec, len);
    o->beh_data = p;
    o->beh_size = (uint16_t)size;
    o->beh_owned = true;
    if (getenv("JG_TRACE_BEH"))
        fprintf(stderr, "beh append obj=%#06x kind=%u off=%u size=%u "
                "cursor=%u\n", (unsigned)o->handle,
                (unsigned)rd16(rec, 0), (unsigned)(size - len), (unsigned)size,
                (unsigned)o->beh_cursor);
    return true;
}

/* FUN_1000_45b2: advance one record and apply it. Returns non-zero when the
   caller should apply the following record immediately (the recursion in the
   original). */
static int beh_enter(jg_runtime *rt, jg_object *o) {
    uint16_t off = beh_next_record(o);
    if (off == BEH_NONE) {
        beh_unbind(o);                       /* S_010 */
        return 0;
    }
    o->beh_cursor = (uint16_t)(off + 1);
    uint16_t kind = beh_get16(o, off);
    o->beh_kind = kind;
    o->beh_dirty = false;

    switch (kind) {
    case 1: {                                /* frame window + wait count */
        /* Record {1, first, last, count, interval} (10 bytes). 1000:4616
           resolves +2 twice and +4 once, then calls
           6364(resolve(+4), resolve(+2), resolve(+2)): the *current* frame
           argument is the first endpoint, so entering a window always
           restarts the animation on `first` -- it is not a clamp of whatever
           frame the object happened to show. The returned count is written to
           +6 even when 6364 rejects the window (then 0, 1000:46ba), and the
           record never chains. */
        uint16_t first = beh_resolve(rt, o, off + 2);
        uint16_t last  = beh_resolve(rt, o, off + 4);
        uint16_t count = beh_frame_window(rt, o, first, last, first);
        beh_put16(o, off + 6, count);
        return 0;
    }
    case 20:
        /* A 0x14 wrapper is not applied by the enter path (FUN_1000_45b2
           has no case for it); the per-frame dispatcher runs its payload on
           the next tick. */
        return 0;
    case 2:                                  /* dynamic composite: disarm */
        beh_put8(o, off + 0xC, 0);           /* 1000:46c8 clears the flag */
        o->beh_dirty = false;
        return 0;
    case 3: case 4: case 6: case 8: case 10:
        return 0;                            /* no enter body */
    case 5: {                                /* curve move: arm */
        int32_t p0x = o->x, p0y = o->y;
        int32_t p1x = beh_resolve(rt, o, off + 6);
        int32_t p1y = beh_resolve(rt, o, off + 8);
        int32_t p2x = beh_resolve(rt, o, off + 0xA);
        int32_t p2y = beh_resolve(rt, o, off + 0xC);
        if (beh_get8(o, off + 4) != 0) {
            p1x += p0x; p1y += p0y;
            p2x += p0x; p2y += p0y;
        }
        beh_put16(o, off + 0xE, (uint16_t)p0x);
        beh_put16(o, off + 0x10, (uint16_t)p0y);
        beh_put16(o, off + 0x12, (uint16_t)p1x);
        beh_put16(o, off + 0x14, (uint16_t)p1y);
        beh_put16(o, off + 0x16, (uint16_t)p2x);
        beh_put16(o, off + 0x18, (uint16_t)p2y);
        beh_put16(o, off + 0x1A, 0);                        /* t */
        beh_put16(o, off + 0x1C, beh_resolve(rt, o, off + 2)); /* steps */
        o->beh_animated = true;
        return 0;
    }
    case 7:                                  /* mirror + optional move */
        beh_apply_mirror_move(rt, o, off);
        return 1;
    case 9: {                                /* linear move: arm */
        int32_t p0x = o->x, p0y = o->y;
        int32_t tx = beh_resolve(rt, o, off + 6);
        int32_t ty = beh_resolve(rt, o, off + 8);
        if (beh_get8(o, off + 5) != 0) { tx += p0x; ty += p0y; }
        beh_put16(o, off + 0xA, (uint16_t)p0x);
        beh_put16(o, off + 0xC, (uint16_t)p0y);
        beh_put16(o, off + 0xE, (uint16_t)tx);
        beh_put16(o, off + 0x10, (uint16_t)ty);
        beh_put16(o, off + 0x12, 0);                        /* t */
        beh_put16(o, off + 0x14, beh_resolve(rt, o, off + 2)); /* steps */
        /* 45b2's case 9 ends with `if (rec+4) 44e8(rec)`: the record stores a
           SPEED when this byte is set, and 44e8 turns it into a step count
           from the distance. It does not touch obj+0x55 (the original's case
           body only sets it via 6364), so the port must not set
           beh_animated here. */
        if (beh_get8(o, off + 4) != 0) beh_steps_from_speed(o, off);
        return 0;
    }
    case 11:                                 /* disarm the one-shot delay */
        beh_put16(o, off + 4, 0);
        return 0;
    case 12:                                 /* immediate move */
        beh_move(o, beh_get8(o, off + 6) != 0,
                 (int16_t)beh_resolve(rt, o, off + 2),
                 (int16_t)beh_resolve(rt, o, off + 4));
        o->beh_dirty = true;
        return 1;
    case 13:                                 /* latch flag, zero timers */
        o->beh_latched = beh_get8(o, off + 2) != 0;
        o->due_a = o->due_b = 0;
        o->interval_a = o->interval_b = 0;
        return 1;
    case 14: {                               /* S_036: interval + both deadlines
                                                (obj+0x20/0x22 written, dueA
                                                rebased to now+ms, dueB to
                                                now+interval_b) */
        uint16_t ms = beh_resolve(rt, o, off + 2);
        o->interval_a = ms;
        o->due_a = rt->now + ms;
        o->due_b = rt->now + o->interval_b;
        return 1;
    }
    case 15: {                               /* frame window, no count */
        /* Record {15, current, first, last} (8 bytes), 1000:49ce: the body
           resolves +2 (current), +4 (first) and +6 (last) and calls
           6364(resolve(+6), resolve(+4), resolve(+2)). The return is ignored
           and the record always chains (1000:4a7a -> 49aa), rejected window
           or not. The old port read +2/+4 as the window and set the frame to
           +2, which made a shipped window like `0f 00 cf 8a cf 8a e8 8a`
           ([0,25] at resolve) a [0,0] window. */
        uint16_t current = beh_resolve(rt, o, off + 2);
        uint16_t first   = beh_resolve(rt, o, off + 4);
        uint16_t last    = beh_resolve(rt, o, off + 6);
        (void)beh_frame_window(rt, o, first, last, current);
        return 1;
    }
    case 16: {                               /* S_041 interval (+ S_036) */
        /* 45b2 case 0x10: S_041(resolve(+2)) arms TIMER B (+0x1C interval,
           +0x14 deadline) and rebases due_a; only when +4 is non-zero does it
           also call S_036(resolve(+4)), which arms TIMER A (+0x20/+0x18). The
           port had the two swapped, which made a kind-16 record gate a
           following kind 9 on the wrong clock (kind 9's body 3f34 reads
           due_b/interval_b). */
        uint16_t ms = beh_resolve(rt, o, off + 2);
        o->interval_b = ms;
        o->due_b = rt->now + ms;
        o->due_a = rt->now + o->interval_a;      /* S_041's other write */
        if (beh_get16(o, off + 4) != 0) {
            uint16_t ms2 = beh_resolve(rt, o, off + 4);
            o->interval_a = ms2;
            o->due_a = rt->now + ms2;
            o->due_b = rt->now + o->interval_b;  /* S_036's other write */
        }
        return 1;
    }
    case 22:
        /* FUN_1000_45b2's table has no enter body above kind 16: the record
           stays put and the per-frame tick owns it (kind 22 = the gated
           host-sprite bind). Staying is the enter pass's "nothing to do
           yet"; counting it inert would blame the enter pass for a body the
           tick does have. */
        return 0;
    case 19: case 21:
        /* Same shape for the host callbacks: 45b2's switch stops at 0x10, so
           the record is not applied at enter time and stays current; the tick
           (43be -> c59e) owns it. */
        return 0;
    default:
        rt->behaviour_inert++;               /* kind > 16 / unknown */
        return 0;
    }
}

/* FUN_1000_4b16: tick the current record. Returns 1 when the record is
   finished and the caller should advance. */
static int beh_tick(jg_runtime *rt, jg_object *o) {
    uint16_t off = o->beh_cursor ? (uint16_t)(o->beh_cursor - 1) : BEH_NONE;
    if (off == BEH_NONE || (uint32_t)off + 2 > o->beh_size) {
        beh_unbind(o);
        return 0;
    }
    uint16_t kind = beh_get16(o, off);
    o->beh_kind = kind;
    /* The original compares timeGetTime() against the deadline word; a
       zeroed deadline is therefore already due (this is how a bare kind-1
       record with no interval runs to completion on the first frame). */
    bool due = (int32_t)(rt->now - o->due_a) >= 0;

    switch (kind) {
    case 1: {                                /* wait/count loop */
        /* FUN_1000_35cc: the count is checked *before* the deadline, and a
           zero count skips the whole body and returns 1 ("advance"). That is
           how a finished window reaches the record behind it -- shipped
           behaviours put a tag-0x14 wrapper there that calls 556(next step),
           so the entire menu step chain hangs off this return. Getting it
           wrong leaves the object looping one window forever. */
        uint16_t count0 = beh_get16(o, off + 6);
        if (count0 == 0) return 1;
        if (!due) return 0;
        uint16_t iv = beh_resolve(rt, o, off + 8);
        if (iv != 0xFFFF) o->interval_a = iv;
        o->due_a = rt->now + o->interval_a;
        o->beh_animated = true;
        o->visual_dirty = true;
        uint16_t count = count0;
        beh_put16(o, off + 6, (uint16_t)(count - 1));
        /* FUN_1000_63ee, reached from the redraw helper 36a2 whenever 35cc
           sets obj+0x51: step one frame in the window's direction and wrap to
           `first` past the far end. This is the "who advances obj+0x46"
           answer -- the window is not a clamp, it is the animation. res599's
           window 112..114 steps to frame 113, which is the reference
           warthog's pose. */
        if (o->beh_frame_last != o->beh_frame_first) {
            if (o->beh_frame_ascending) {
                o->frame = (uint16_t)(o->frame + 1);
                if (o->frame > o->beh_frame_last) o->frame = o->beh_frame_first;
            } else {
                o->frame = (uint16_t)(o->frame - 1);
                if (o->frame < o->beh_frame_last) o->frame = o->beh_frame_first;
            }
        }
        return (count <= 1 && o->interval_a == 0) ? 1 : 0;
    }
    case 2: {                                /* dynamic composite parts (0d3c) */
        /* FUN_1000_0d3c tests the deadline *first* (top of the function) and
           only then the "already evaluated" flag byte at rec+0xC. Testing the
           flag first makes a record advance on the very next frame instead of
           after its interval, which ran JUNGMAIN's waterfall (res72: 30
           records, 83 ms each) at 32 ms per record -- 2.6x too fast. The
           oracle burst measures the original's period at 2.514 s (176 frames
           at 70 Hz), i.e. 83.8 ms per record. */
        if (!due) return 0;
        if (beh_get8(o, off + 0xC) != 0) return 1;     /* evaluated: advance */
        /* Interval, given as a uid (0xFFFF = keep). The generic deadline test
           above already returned 0 when not due, and due_a was rebased by the
           previous evaluation, so re-arm it the way 0d62 does. */
        if (beh_get16(o, off + 0xA) != 0xFFFF) {
            o->interval_a = beh_resolve(rt, o, off + 0xA);
            o->interval_b = 0;
        }
        if (!o->beh_latched || o->due_a == 0) o->due_a = rt->now;
        o->due_a += o->interval_a;

        uint8_t count = beh_get8(o, off + 0xD);
        uint16_t sprites[JG_MAX_PARTS];
        uint8_t n = 0;
        uint8_t same = 0;
        bool ok = true;
        for (uint8_t i = 0; i < count && n < JG_MAX_PARTS; i++) {
            uint16_t word = beh_get16(o, off + 2 + (uint16_t)i * 2);
            if (word == 0xFFFF) continue;              /* skip */
            uint16_t frame = beh_resolve(rt, o, off + 2 + (uint16_t)i * 2);
            uint16_t spr;
            if (!rt->ops.frame_sprite ||
                !rt->ops.frame_sprite(rt->ops.ctx, o->res1, frame, &spr)) {
                ok = false;                            /* bad index: advance */
                break;
            }
            sprites[n++] = spr;
        }
        if (!ok) return 1;

        /* "Unchanged" = not dirty and the same count (0d3c), then write the
           pointers, counting the ones that were already equal. */
        bool unchanged = (!o->beh_dirty && o->part_count == n);
        for (uint8_t i = 0; i < n; i++) {
            if (!unchanged || o->part_sprite[i] != sprites[i]) {
                o->part_sprite[i] = sprites[i];
                unchanged = false;
            } else {
                same++;
            }
        }
        if (o->part_count != n) o->part_count = n;
        bool changed = (same == 0);
        (void)changed;

        o->visible = true;
        o->visual_dirty = true;
        beh_put8(o, off + 0xC, 1);                     /* evaluated */
        return 1;                                      /* evaluate then advance */
    }
    case 3: case 6:
        return 1;
    case 4:                                  /* draw + destroy: inert */
        rt->behaviour_inert++;
        return 1;
    case 5: {                                /* timed curve step (FUN_1000_1868) */
        /* Timer B, like kind 9: 1868 re-arms due_b by interval_b and steps
           the frame counter when it comes due. */
        uint16_t steps = beh_get16(o, off + 0x1C);
        if (steps == 0) return 1;
        if ((int32_t)(rt->now - o->due_b) < 0) return 0;
        if (o->interval_b) o->due_b = rt->now + o->interval_b;
        else               o->due_b = 0;
        uint16_t t = beh_get16(o, off + 0x1A);
        if (t < steps) t++;
        beh_put16(o, off + 0x1A, t);
        int16_t nx = jg_sprite_path_step(beh_geti16(o, off + 0xE),
                                         beh_geti16(o, off + 0x12),
                                         beh_geti16(o, off + 0x16), t, steps);
        int16_t ny = jg_sprite_path_step(beh_geti16(o, off + 0x10),
                                         beh_geti16(o, off + 0x14),
                                         beh_geti16(o, off + 0x18), t, steps);
        beh_move(o, false, nx, ny);
        o->beh_dirty = true;
        return t >= steps ? 1 : 0;
    }
    case 7:                                  /* mirror + optional move */
        beh_apply_mirror_move(rt, o, off);
        return 1;
    case 8:                                  /* S_025 deactivate */
        o->visible = false;
        o->visual_dirty = true;
        return 1;
    case 9: {                                /* timed linear step (FUN_1000_3f34) */
        /* 3f34 is **timer B** driven: it compares now against the deadline at
           obj+0x14/+0x16 (due_b) and rebases by interval_b at +0x1C. Timer A
           (+0x18/+0x20) is only a secondary repaint gated by obj+0x55 and
           never advances the step. The port used timer A, which is what
           S_036/kind 14 arms -- so a kind-14 record used to gate a following
           kind 9. That is backwards: script 113's card pairs kind 16 (S_041,
           timer B, 41 ms) with kind 9, and on the device the 13 steps take
           ~0.53 s. */
        uint16_t steps = beh_get16(o, off + 0x14);
        if (steps == 0) return 1;
        if ((int32_t)(rt->now - o->due_b) < 0) return 0;
        /* The engine re-arms one step per call (no catch-up), and a zero
           interval means every frame -- the same convention as the other
           timed kinds. */
        if (o->interval_b) o->due_b = rt->now + o->interval_b;
        else               o->due_b = 0;
        uint16_t t = beh_get16(o, off + 0x12);
        if (t < steps) t++;
        beh_put16(o, off + 0x12, t);
        int32_t p0x = beh_geti16(o, off + 0xA);
        int32_t p0y = beh_geti16(o, off + 0xC);
        /* int64 throughout: delta can reach 65535 and t up to `steps`, so the
           product exceeds INT32_MAX for large step counts (UBSan-trapped). */
        int64_t dx = (int64_t)beh_geti16(o, off + 0xE) - p0x;
        int64_t dy = (int64_t)beh_geti16(o, off + 0x10) - p0y;
        int64_t st = (int64_t)steps;
        int64_t sx = dx * (int64_t)t;
        int64_t sy = dy * (int64_t)t;
        sx = (sx >= 0 ? sx + st / 2 : sx - st / 2) / st;
        sy = (sy >= 0 ? sy + st / 2 : sy - st / 2) / st;
        beh_move(o, false, (int16_t)((int64_t)p0x + sx),
                 (int16_t)((int64_t)p0y + sy));
        o->beh_dirty = true;
        return t >= steps ? 1 : 0;
    }
    case 10:                                 /* timed relative step */
        if (!o->beh_animated || !due) return 0;
        if (o->interval_a) o->due_a = rt->now + o->interval_a;
        else               o->due_a = 0;
        beh_move(o, beh_get16(o, off + 2) != 0,
                 (int16_t)beh_resolve(rt, o, off + 4),
                 (int16_t)beh_resolve(rt, o, off + 6));
        o->beh_dirty = true;
        return 1;
    case 11:                                 /* arm-once delay */
        if (beh_get16(o, off + 4) == 0) {
            beh_put16(o, off + 4, 1);
            o->due_a = rt->now + beh_resolve(rt, o, off + 2);
            return 0;
        }
        return due ? 1 : 0;
    case 12:                                 /* immediate move */
        beh_move(o, beh_get8(o, off + 6) != 0,
                 (int16_t)beh_resolve(rt, o, off + 2),
                 (int16_t)beh_resolve(rt, o, off + 4));
        o->beh_dirty = true;
        return 1;
    case 13: case 14: case 15: case 16: case 17: case 18:
        return 1;                            /* no tick body */
    case 20: {                               /* 0x14 wrapper: command stream */
        /* FUN_1000_4b16 case 0x14 -> FUN_1000_43be(record[1], obj): the
           record's second word is its byte length, and the host callback
           (FUN_1008_c59e, JUNGLE 1008:c59e) dispatches a staged type word of
           0x14 to FUN_1008_c724 with the payload at record+4 -- i.e. the
           payload is a normal command stream (tag 0x01/0x05/0x18/... ) run
           through the record executor. FUN_1000_43be then advances the
           behaviour past the wrapper through FUN_1000_4164, which skips a
           0x14 record by its size; returning 1 here lets beh_next_record do
           exactly that.

           Shipped use: JUNGMAIN's res588 (bound when the menu rebinds object
           0x8D12 to res1004) is two wrappers -- one calls res12, the other
           rebinds the object to behaviour res589. The payload is copied
           first because a nested bind (tag 0x05) frees the block we are
           reading from. */
        uint16_t size = beh_get16(o, off + 2);
        if (size < 6 || (uint32_t)off + size > o->beh_size) return 1;
        size_t n = (size_t)size - 4u;
        if (n > JG_BEHAVIOUR_MAX) return 1;
        uint8_t *copy = malloc(n);
        if (copy) {
            memcpy(copy, o->beh_data + off + 4, n);
            jg_error e;
            memset(&e, 0, sizeof e);
            (void)jg_script_exec(rt, copy, n, NULL, &e);
            free(copy);
        }
        o->beh_dirty = true;
        return 1;
    }
    case 22: {
        /* FUN_1000_4d86 (file 0x55d6): case 0x16 of the tick table. The
           record is 12 bytes {22, uid@+2, 0@+4, sprite_off@+6, sprite_seg@+8,
           gate@+0x0A}; the body returns 0 (no advance) when the gate byte is
           0 or the far pointer is null, and otherwise binds that *preloaded
           sprite* to the object: stores the pointer at obj+0x28/+0x2A,
           computes the placement from its header (+2/+6) and hot spot, sets
           obj+0x52/+0x51/+0x4E, then repaints. Either way it returns 0, so the
           walker stays on the record. Shipped content has exactly one such
           record -- JUNGLE.BIN res87 `16 00 03 8b 00 00 00 00 00 00 00 00` --
           and it is gated off (byte +0x0A = 0, null pointer), i.e. a verified
           no-op, which is also the engine's behaviour. A record that does
           carry a pointer cannot be reproduced (the engine names sprites by
           resource index, not by a loaded-image far pointer), so that case is
           counted inert. */
        if (beh_get8(o, off + 0x0A) == 0 ||
            (beh_get16(o, off + 6) == 0 && beh_get16(o, off + 8) == 0))
            return 0;                        /* gated: no-op, no advance */
        rt->behaviour_inert++;
        return 0;
    }
    case 19:                                 /* host script callback */
        /* FUN_1000_43be stages the record at ctx+0xA84 and calls the ctx+0x0C
           callback with obj+0x3C. No shipped container holds a kind-19 record
           (census 2026-12-07: 18/19/21 = 0, 20 = 2339, 22 = 1), and the
           JUNGLE-side body for the staged 0x13 word is unidentified, so the
           port counts the record inert and advances rather than stalling on
           it. Kind 21 is ported (case 21 below). */
        rt->behaviour_inert++;
        return 1;                            /* skip rather than stall */
    case 21: {                               /* host script callback (43be/c4a6) */
        /* FUN_1000_4b16 cases 0x13/0x15 -> FUN_1000_43be(table[0x15] = 14,
           obj) when the ctx+0xA7F latch is clear: the record is staged and
           the host (JUNGLE 1008:c4a6) builds {uid = rec+2, count = rec+4,
           args = rec+6..} and runs that script through the tag-0x01 path,
           which resolves every argument word first. So param 0 is the script
           uid and param 1 the value the callee reads in slot 0. Returning 0
           keeps the walker on the record: it fires once per frame. */
        uint16_t fn_uid = beh_get16(o, off + 2);
        uint16_t count = beh_get16(o, off + 4);
        if (count > 4) count = 4;            /* 14-byte record: 4 params max */
        int32_t cargs[4];
        for (uint16_t k = 0; k < count; k++)
            cargs[k] = jg_runtime_var_get(
                rt, beh_get16(o, off + 6 + (uint16_t)(k * 2)));
        int32_t script = jg_runtime_var_get(rt, fn_uid);
        if (getenv("JG_TRACE_BEH"))
            fprintf(stderr, "beh kind21 obj=%#06x script=%d count=%u busy=%d\n",
                    (unsigned)o->handle, (int)script, (unsigned)count,
                    (int)rt->kind21_busy);
        if (!rt->kind21_busy && script != 0 && rt->ops.call_script) {
            rt->kind21_busy = true;
            if (count) jg_runtime_var_set(rt, LOCAL_BASE, cargs[0]);
            rt->ops.call_script(rt->ops.ctx, (uint16_t)script, cargs, count);
            rt->kind21_busy = false;
        }
        return 0;
    }
    default:
        rt->behaviour_inert++;
        return 1;                            /* kind > 22: advance */
    }
}

/* FUN_1000_5c90(record, obj): make the just-built record current and tick it
   once; a finished record unbinds the block (S_010). Builtin 90's relative
   constructors call this because they fill the record's runtime fields (start,
   target, t, steps) themselves instead of relying on the enter body. */
static void beh_start_at_record_and_tick(jg_runtime *rt, jg_object *o,
                                         uint16_t off) {
    if (!o->beh_data) return;
    o->beh_cursor = (uint16_t)(off + 1);
    if (beh_tick(rt, o)) beh_unbind(o);
}

/* Apply records until one stops chaining. Kinds 7 and 12 end in the
   original's tail: after their recursive 45b2 call returns, if nothing moved
   (obj+0x4F == 0) and a record is still current, the deadline is cleared and
   the current record is ticked once -- so a timed mover reached through 7/12
   takes its first step immediately instead of one interval later. */
static void beh_enter_chain(jg_runtime *rt, jg_object *o, int depth) {
    bool saw_tail_kind = false;
    o->beh_moved = false;
    for (uint32_t guard = 0; guard < BEH_CHAIN_LIMIT; guard++) {
        if (!o->beh_data) return;
        int r = beh_enter(rt, o);
        if (o->beh_kind == 7 || o->beh_kind == 12) saw_tail_kind = true;
        if (!r || !o->beh_data) break;
    }
    if (saw_tail_kind && !o->beh_moved && o->beh_data && o->beh_cursor &&
        depth < 8) {
        o->due_a = 0;
        if (beh_tick(rt, o)) beh_enter_chain(rt, o, depth + 1);
    }
}

/* S_039: copy the payload and run the first record. */
void jg_runtime_behaviour_bind(jg_runtime *rt, jg_object *o,
                                          const uint8_t *data, size_t len) {
    beh_unbind(o);
    if (!data || len == 0 || len > JG_BEHAVIOUR_MAX) return;
    o->beh_data = malloc(len);
    if (!o->beh_data) return;
    memcpy(o->beh_data, data, len);
    o->beh_size = (uint16_t)len;
    o->beh_cursor = 0;
    o->beh_kind = 0;
    /* JG_TRACE_BEH=1: log every bind (debug aid, like JG_TRACE_SCRIPTS in
       scene.c). Useful because a repeat-bind is the difference between "the
       hover handler ran twice" and "the block itself loops". */
    if (getenv("JG_TRACE_BEH"))
        fprintf(stderr, "beh bind t=%u obj=%#06x beh=%#06x len=%zu frame=%u\n",
                (unsigned)rt->now, (unsigned)o->handle,
                (unsigned)o->behaviour_res, len, (unsigned)o->frame);
    /* S_039 tail: 45b2 runs the first record and chains through the kinds
       that apply-and-continue (13/14/15/16 and the immediate movers). */
    beh_enter_chain(rt, o, 0);
}

size_t jg_runtime_behaviour_bound(const jg_runtime *rt) {
    size_t n = 0;
    for (size_t i = 0; i < rt->object_count; i++)
        if (rt->objects[i].beh_data) n++;
    return n;
}

size_t jg_runtime_behaviour_inert(const jg_runtime *rt) {
    return rt->behaviour_inert;
}

/* S_001's per-object loop: tick the current record, then advance/apply while
   the applied record chains. Returns how many anchors moved this pass. */
size_t jg_runtime_behaviour_tick(jg_runtime *rt, uint32_t now_ms) {
    rt->now = now_ms;
    /* NOT gated on rt->paused: builtin 109's pause (FUN_1008_e04a, 1008:e04a)
       sets DS:0x5A5E, and the only readers of that flag are the two *script
       timer* tables (FUN_1008_df36 at 1008:df36 and FUN_1008_dfca at
       1008:dfca) -- neither S_001's per-object loop nor its per-frame
       behaviour dispatch looks at it. Pausing therefore suspends tag-0x13
       timers and nothing else. Bug Drop proves it on the device: script 113
       calls 109(1) and then the card's slide and its kind-21 callback still
       run (findings/bugdrop_intro_timeline.md §9). */
    size_t moved = 0;
    for (size_t i = 0; i < rt->object_count; i++) {
        jg_object *o = &rt->objects[i];
        /* S_001 (JUNGS01 1000:0024) walks every object and skips it when
           obj+0x34 (the current record) is 0, obj+0x5B is clear, or obj+0x5C
           (hidden) is set. A block whose walk has not started therefore does
           nothing until a constructor enters it, and a hidden object does not
           animate. */
        if (!o->beh_data || !o->beh_cursor || !o->alive || o->hidden) continue;
        int16_t ox = o->x, oy = o->y;
        if (beh_tick(rt, o)) beh_enter_chain(rt, o, 0);
        if (o->x != ox || o->y != oy) moved++;
    }
    return moved;
}

size_t jg_runtime_object_count(const jg_runtime *rt) { return rt->object_count; }
const jg_object *jg_runtime_objects(const jg_runtime *rt) { return rt->objects; }
jg_object *jg_runtime_objects_mut(jg_runtime *rt) { return rt->objects; }

/* ---- timers and events --------------------------------------------- */

static void jg_runtime_set_timer(jg_runtime *rt, uint16_t idx, uint16_t val,
                                 uint32_t delay, uint8_t flags) {
    jg_timer *t = NULL;
    for (size_t i = 0; i < rt->timer_count; i++) {
        if (rt->timers[i].idx == idx) { t = &rt->timers[i]; break; }
    }
    if (!t) {
        if (rt->timer_count >= MAX_TIMERS) return;
        t = &rt->timers[rt->timer_count++];
    }
    t->idx = idx;
    t->val = val;
    t->delay = delay;
    t->deadline = rt->now + delay;
    t->flags = flags;
}

static void jg_runtime_set_event(jg_runtime *rt, uint16_t idx, uint16_t val,
                                 const uint8_t *sel) {
    if (idx >= EVENT_COUNT) return;
    jg_event_slot *e = &rt->events[idx];
    if (sel[2] != 0 || sel[3] != 0) {          /* record[8]/[9] -> flag byte */
        e->flag = sel[3] ? 1 : 0;
        return;
    }
    int slot = 0;                              /* record[6]/[7]/[10] -> slot */
    if (sel[0] != 0)      slot = 2;
    else if (sel[1] != 0) slot = 1;
    else if (sel[4] != 0) slot = 3;
    e->slot[slot] = val;
    e->flag = 0;
}

void jg_runtime_set_key(jg_runtime *rt, uint16_t vk, bool pressed) {
    rt->keys[vk & 0xFF] = pressed ? 1 : 0;
}

bool jg_runtime_key_down(const jg_runtime *rt, uint16_t vk) {
    return rt->keys[vk & 0xFF] != 0;
}

uint16_t jg_runtime_chord_word(const jg_runtime *rt, unsigned slot,
                               unsigned word) {
    if (!rt || slot >= JG_CHORD_SLOTS || word >= JG_CHORD_WORDS) return 0;
    return rt->chord[slot][word];
}

jg_input_device jg_runtime_input_device(const jg_runtime *rt, unsigned player) {
    if (rt && player < JG_INPUT_SLOTS) return rt->input_device[player];
    jg_input_device none = {0, 0, 0};
    return none;
}

void jg_runtime_input_set_device(jg_runtime *rt, unsigned player, uint8_t kind,
                                 uint8_t base) {
    if (!rt || player >= JG_INPUT_SLOTS) return;
    rt->input_device[player].type = kind;
    rt->input_device[player].base = base;
}

size_t jg_runtime_timer_count(const jg_runtime *rt) { return rt->timer_count; }
const jg_timer *jg_runtime_timers(const jg_runtime *rt) { return rt->timers; }
const jg_event_slot *jg_runtime_events(const jg_runtime *rt) { return rt->events; }
void jg_runtime_set_time(jg_runtime *rt, uint32_t now_ms) { rt->now = now_ms; }

void jg_runtime_refuse_create_once(jg_runtime *rt, uint16_t res_index) {
    rt->refuse_create_uid = res_index;
}

/* True (and clears the switch) when this create is the one the device loses.
   `handle` is the type-15 resource index (109 for the card paper), which is
   also the object's `handle` field; the uid form is handle + 0x8ACF. */
static bool refuse_this_create(jg_runtime *rt, uint16_t handle) {
    if (!rt->refuse_create_uid) return false;
    if (handle != rt->refuse_create_uid) return false;
    rt->refuse_create_uid = 0;
    return true;
}

void jg_runtime_set_paused(jg_runtime *rt, bool paused) {
    if (paused == rt->paused) return;
    if (paused) {
        rt->paused = true;
        rt->pause_base = rt->now;
        return;
    }
    /* Resume: shift every deadline by the paused duration, matching the
       original's compensation pass over its pending-timer tables. */
    uint32_t delta = rt->now - rt->pause_base;
    for (size_t i = 0; i < rt->timer_count; i++) rt->timers[i].deadline += delta;
    for (size_t i = 0; i < rt->object_count; i++) {
        if (rt->objects[i].due_a) rt->objects[i].due_a += delta;
        if (rt->objects[i].due_b) rt->objects[i].due_b += delta;
    }
    rt->paused = false;
}

bool jg_runtime_paused(const jg_runtime *rt) { return rt->paused; }

size_t jg_runtime_poll_timers(jg_runtime *rt, uint32_t now, uint16_t *fns,
                              size_t max) {
    rt->now = now;
    if (rt->paused) return 0;                             /* builtin 109 */
    size_t out = 0;
    size_t n = rt->timer_count;
    for (size_t i = 0; i < n; i++) {
        jg_timer *t = &rt->timers[i];
        if ((int32_t)(now - t->deadline) < 0) continue;   /* not yet */
        if (out < max && fns) fns[out] = t->val;
        out++;
        if (t->flags == 0) {
            /* one-shot: remove by shifting the table */
            for (size_t j = i; j + 1 < n; j++) rt->timers[j] = rt->timers[j + 1];
            rt->timer_count--;
            n--; i--;
        } else {
            t->deadline = now + t->delay;   /* periodic re-arm */
        }
    }
    return out;
}

/* ---- script function calls ------------------------------------------ */

/* Expression token 0x0D (JUNGLE.EXE FUN_1008_1b5e, reached from the case at
   1008:1bf2+0x160). Disassembly of that handler:

       frame = word0; argc = word1;
       if (argc) {
           BX = DS:0x10AC - 2*(frame + argc) + 2;   -- lowest argument slot
           do { *BX = pop(); BX += 2; } while (--argc);
       }
       DS:0x10AC -= 2*frame;

   and the uid resolver maps uid 0x13FE+k to DS:0x10AC - 2*k, so the popped
   arguments (last-popped = argument 0 first) fill descending addresses
   ending at the new base: argument k lands on uid 0x13FE+k. The frame is
   exactly as wide as `frame`, so a callee that uses more slots than that
   overlaps the caller's frame from slot (frame_size) upward -- which is the
   original's behaviour and is relied on by shipped content (JUNGHIPP res2432
   passes frame=1,argc=2 and its loop counter is the caller's slot 0).
   The argument copy does NOT depend on frame_size: shipped streams pass
   frame=0,argc=1 and the callee still reads its parameter (JUNGBURP
   res1130 -> res1131). */
static int32_t call_script_cb(void *ctx, uint16_t fn, const int32_t *args,
                              uint16_t argc, uint16_t frame_size) {
    jg_runtime *rt = ctx;
    int32_t newfp = rt->fp - (int32_t)frame_size;
    int32_t lowest = newfp - (int32_t)(argc ? argc - 1u : 0u);
    if (frame_size > LOCAL_RANGE || argc > LOCAL_RANGE || lowest < 0) {
        rt->frame_faults++;
        return 0;
    }

    rt->fp = newfp;
    for (uint16_t k = 0; k < argc; k++)
        rt->locals[local_slot(rt, (uint16_t)(LOCAL_BASE + k))] = args[k];
    jg_runtime_global_set(rt, 0x40AE, 0);   /* zero the return register */
    if (rt->ops.call_script)
        rt->ops.call_script(rt->ops.ctx, fn, args, argc);
    int32_t result = jg_runtime_global_get(rt, 0x40AE);

    rt->fp += (int32_t)frame_size;
    return result;
}

/* ---- globals --------------------------------------------------------- */

void jg_runtime_enable_tag20(jg_runtime *rt, bool on) { rt->tag20_enabled = on; }
bool jg_runtime_tag20_enabled(const jg_runtime *rt) { return rt->tag20_enabled; }

void jg_runtime_global_set(jg_runtime *rt, uint16_t addr, int32_t val) {
    rt->globals[addr] = (int16_t)val;
}

int32_t jg_runtime_global_get(const jg_runtime *rt, uint16_t addr) {
    return rt->globals[addr];
}

/* ---- builtins -------------------------------------------------------- */

/* Store the decoded post-type param block (21-case behaviors). builtin 90
   (relative) keeps raw words; builtin 91 (absolute) converts uid handles by
   subtracting 0x7531, matching the constructors. */
static void store_bparams(jg_object *o, uint16_t fn, const int32_t *args,
                          uint16_t argc) {
    o->bparam_count = (uint8_t)((argc > 2) ? (argc - 2) : 0);
    if (o->bparam_count > 6) o->bparam_count = 6;
    for (uint8_t k = 0; k < o->bparam_count; k++) {
        int32_t v = args[2 + k];
        o->bparam[k] = (fn == 90) ? (int16_t)v : (int16_t)(v - 0x7531);
    }
}

/* ---- math builtins (JUNGU01 x87 helpers) ----------------------------- */

/* JUNGU01 represents angles as degrees * 10 (a full circle is 3600) and
   cos/sin as fixed-point * 10000 (so 1.0 == 10000). The 49/65/66/126/128/133
   helpers below use the host libm with exact pi (llround); builtin 124 needs
   the DLL's own 16-bit table and four-digit pi instead (see the COLLIDE block
   and findings/collide.md section 4: DGROUP 0x38 holds 901 int16 entries,
   T[i] = floor(10000*sin(i*3.1415/1800)+0.5), not a 32-bit cosine table at
   seg1 0x7C10 -- that was a file-offset misreading). A follow-up may repoint
   these helpers at the table; until then the two rounding models coexist. */
static int32_t jg_cos_deg10(int32_t angle) {
    double rad = angle * (3.14159265358979323846 / 1800.0);
    return (int32_t)llround(cos(rad) * 10000.0);
}

static int32_t jg_sin_deg10(int32_t angle) {
    double rad = angle * (3.14159265358979323846 / 1800.0);
    return (int32_t)llround(sin(rad) * 10000.0);
}

/* atan2(dy, dx) normalized to [0, 3600) degrees*10 (GETANGLE adds 3600 when
   the FPATAN result is negative). */
static int32_t jg_atan2_deg10(int32_t dy, int32_t dx) {
    double ang = atan2((double)dy, (double)dx) * (1800.0 / 3.14159265358979323846);
    int64_t r = llround(ang);
    r %= 3600;
    if (r < 0) r += 3600;
    return (int32_t)r;
}

static int32_t jg_isqrt(int32_t x) {
    if (x <= 0) return 0;
    return (int32_t)llround(sqrt((double)x));
}

/* ---- COLLIDE (124) trig: JUNGU01's own table and rounding ------------- */

/* The DLL's sine table (DGROUP:0x38, 901 x int16) is
   floor(10000*sin(i*3.1415/1800) + 0.5) and its angle scale
   (DGROUP:0x26a8 == 0x26b0) is the matching 1800/3.1415 -- the original uses
   the four-digit pi everywhere, so the helpers below do too (exact pi moves
   entries and angle results). Values: T[1] = 17, T[450] = 7071, T[900] =
   10000. */
#define JG_PI_7L 3.1415

static int16_t jg_sine_tbl[901];
static bool jg_sine_tbl_ready;

static void jg_sine_tbl_build(void) {
    if (jg_sine_tbl_ready) return;
    for (int i = 0; i <= 900; i++)
        jg_sine_tbl[i] = (int16_t)floor(
            10000.0 * sin((double)i * JG_PI_7L / 1800.0) + 0.5);
    jg_sine_tbl_ready = true;
}

/* NORMALIZEANGLE (seg1 0x159c): C remainder, then one +3600 correction. */
static int32_t jg_norm3600(int32_t a) {
    a %= 3600;
    return a < 0 ? a + 3600 : a;
}

/* COSINE (seg1 0x14c8) / SINE (seg1 0x15c2): table lookup, no interpolation,
   signed 10000 scale. cos is sine shifted by 900 = 90 degrees. */
static int32_t jg_cos_tbl(int32_t angle) {
    jg_sine_tbl_build();
    int32_t a = jg_norm3600(angle - 900);
    int32_t r = a % 900;
    bool neg = a < 1800;
    if (!neg) a -= 1800;
    if (a >= 900) r = 900 - r;
    int32_t v = jg_sine_tbl[r];
    return neg ? -v : v;
}

static int32_t jg_sin_tbl(int32_t angle) {
    jg_sine_tbl_build();
    int32_t a = jg_norm3600(angle);
    bool neg = a >= 1800;
    if (neg) a -= 1800;
    int32_t r = a % 900;
    if (a >= 900) r = 900 - r;
    int32_t v = jg_sine_tbl[r];
    return neg ? -v : v;
}

/* GETANGLE (seg1 0x1526): FPATAN * 1800/3.1415 with the FPU set to truncate.
   No wrapping here -- the caller normalises; atan2(0,0) is 0, as on the FPU. */
static int32_t jg_atan2_deg10_trunc(int32_t dy, int32_t dx) {
    return (int32_t)(atan2((double)dy, (double)dx) * (1800.0 / JG_PI_7L));
}

/* FSQRT + FISTPL with RC=truncate (seg1 0x1b84/0x1bb6). The argument is the
   original's 32-bit wrapping sum, taken unsigned so C cannot overflow it; a
   sum the original sees as negative makes FSQRT invalid and FISTPL store
   0x80000000, whose low word -- the value stored -- is 0. */
static int32_t jg_sqrt_trunc(uint32_t x) {
    if (x > 0x7FFFFFFFu) return 0;
    return (int32_t)sqrt((double)x);
}

/* COLLIDE (JUNGU01 ord 36, seg1 0x0ebc; wrapper JUNGLE.EXE 1008:16fe). An
   equal-mass elastic exchange of the two bodies' normal velocity components
   in the frame rotated by the collision angle; see findings/collide.md.
   args are (x1, y1, x2, y2, &m1, &a1, &m2, &a2): the scalars are script
   values, word-truncated here as the wrapper's 16-bit pushes are, and the
   four pointers are uid-space words -- the expression VM's push.addr pushes
   the uid and idx.addr adds 2*idx, so the uid store is the address space the
   original dereferences (as for 121/122/123). m is the speed (magnitude), a
   the heading in degrees*10. Nothing here resolves an object handle or
   touches a descriptor: the pointers are the script's own
   position/speed/angle arrays. Documented uid-store divergences (collide.md
   section 6): a pointer >= 0x159F is dropped on write and synthesised on
   read (handle space), and an index crossing 0x13FE lands in the local
   window; no shipped site does either. */
static int32_t collide(jg_runtime *rt, const int32_t *args) {
    int16_t x1 = (int16_t)args[0], y1 = (int16_t)args[1];
    int16_t x2 = (int16_t)args[2], y2 = (int16_t)args[3];
    uint16_t aA = (uint16_t)args[4], aB = (uint16_t)args[5];
    uint16_t aC = (uint16_t)args[6], aD = (uint16_t)args[7];

    /* 0ec8: *m1 == 0 AND *m2 == 0 leaves every field untouched. */
    if ((int16_t)jg_runtime_var_get(rt, aA) == 0 &&
        (int16_t)jg_runtime_var_get(rt, aC) == 0)
        return 0;                 /* the original returns its DS selector here */

    /* 0edd: y1 == 30000 means the caller supplies the collision angle in x1
       directly; it is used verbatim, not normalised, and x2/y2 go unread. */
    int16_t base;
    if (y1 == 30000) {
        base = x1;
    } else {
        int16_t dx = (int16_t)(x2 - x1);      /* 16-bit wrapping deltas */
        int16_t dy = (int16_t)(y2 - y1);
        base = (int16_t)jg_norm3600(jg_atan2_deg10_trunc(dy, dx));
    }

    /* 0f06/0f0c: the angle fields are decremented in place and only then
       read, so an aliased aB == aD is decremented twice. */
    jg_runtime_var_set(rt, aB,
        (int16_t)((int16_t)jg_runtime_var_get(rt, aB) - base));
    jg_runtime_var_set(rt, aD,
        (int16_t)((int16_t)jg_runtime_var_get(rt, aD) - base));
    int16_t r1 = (int16_t)jg_runtime_var_get(rt, aB);
    int16_t r2 = (int16_t)jg_runtime_var_get(rt, aD);
    int16_t m1 = (int16_t)jg_runtime_var_get(rt, aA);
    int16_t m2 = (int16_t)jg_runtime_var_get(rt, aC);

    /* 0f12..0f9a: the four components, (magnitude * cos-or-sin)/10000 with the
       DLL's truncating 32-bit divide. */
    int32_t cA = ((int32_t)m1 * jg_cos_tbl(r1)) / 10000;
    int32_t sA = ((int32_t)m1 * jg_sin_tbl(r1)) / 10000;
    int32_t cC = ((int32_t)m2 * jg_cos_tbl(r2)) / 10000;
    int32_t sC = ((int32_t)m2 * jg_sin_tbl(r2)) / 10000;

    /* 0f9e..1023: cross pairing -- each body keeps its own tangential
       component and takes the other's normal one -- then the truncated
       square roots. */
    int32_t n1 = jg_sqrt_trunc((uint32_t)(cC * cC) + (uint32_t)(sA * sA));
    int32_t n2 = jg_sqrt_trunc((uint32_t)(sC * sC) + (uint32_t)(cA * cA));

    /* 1026..1069: rotate the new vectors back into the world frame. The
       original adds the base with a 16-bit `add`, so wrap before normalising
       (only reachable through the y1==30000 sentinel with |x1| near 32000;
       shipped sites pass small angles). */
    int32_t ang1 = jg_norm3600((int16_t)(base + jg_atan2_deg10_trunc(sA, cC)));
    int32_t ang2 = jg_norm3600((int16_t)(base + jg_atan2_deg10_trunc(sC, cA)));

    /* Store order is the original's (0fdf, 1023, 1049, 106f): the second
       magnitude lands last, so a site that passes one address for both
       magnitudes -- five of the eight shipped sites do -- keeps n2. */
    jg_runtime_var_set(rt, aA, n1);
    jg_runtime_var_set(rt, aC, n2);
    jg_runtime_var_set(rt, aB, ang1);
    jg_runtime_var_set(rt, aD, ang2);
    return (int16_t)ang2;         /* the original returns *a2 (last normalise) */
}

/* ---- fixed-point x10000 pair builtins (121/122/123) ------------------ */

/* All three take (a, b, &pi, &pf): a/b are the two halves of one operand
   (`A = a*10000 + b`), and pi/pf point at the base-10000 number
   `Q = *pi*10000 + *pf`, which is both the other operand and the
   destination. Arithmetic is 32-bit signed and wraps (the original's `long`
   math), and the result is split back with quotient/remainder by 10000.
   Decoded from JUNGLE.EXE 1008:1584 (121), 1008:161e (122), 1008:1696
   (123), which share the split tail at 1008:1600 and call 1018:05e6 (long
   multiply), 1018:054c (quotient) and 1018:0618 (remainder) -- both
   truncate toward zero. Note `A` is not encoded at the same scale as `Q`
   (every shipped site passes a == 0); reproduce the machine, see
   findings/builtin_port_status.md.

   Pointers reach the engine as uid-space words: the expression VM's
   push.addr pushes the uid and idx.addr scales by the element size, so the
   uid store is exactly the address space the original dereferences. */
static uint32_t pair_at(jg_runtime *rt, const int32_t *args) {
    return (uint32_t)(int32_t)(int16_t)jg_runtime_var_get(rt, (uint16_t)args[2])
             * 10000u
         + (uint32_t)(int32_t)(int16_t)jg_runtime_var_get(rt, (uint16_t)args[3]);
}

static uint32_t pair_arg(const int32_t *args) {
    return (uint32_t)(int32_t)(int16_t)args[0] * 10000u
         + (uint32_t)(int32_t)(int16_t)args[1];
}

static void pair_split(jg_runtime *rt, const int32_t *args, uint32_t t) {
    int32_t s = (int32_t)t;
    jg_runtime_var_set(rt, (uint16_t)args[2], (int16_t)(s / 10000));
    jg_runtime_var_set(rt, (uint16_t)args[3], (int16_t)(s % 10000));
}

/* ---- deferred script events (DS:0x5771 + DS:0x40B2) ------------------ */

/* FUN_1008_ea92: append one record. The original raises fatal error 0x70 when
   the 40-record queue is full; the engine drops the record instead (bounded
   drop, no fatal path) -- a documented divergence shared by both posters. */
static void event_append(jg_runtime *rt, uint16_t target, uint16_t arg1,
                         uint16_t arg2) {
    if (rt->event_queue_count >= EVENT_QUEUE_MAX) return;
    jg_script_event *ev = &rt->event_queue[rt->event_queue_count++];
    ev->target = target;
    ev->arg1 = arg1;
    ev->arg2 = arg2;
}

/* Tag 0x1E poster: FUN_1008_ea92(resolve(+6), resolve(+4), resolve(+2) -
   0x7531). The record's three words are uid-space, so each is read through
   the variable store: the handler arrives as a handle and is stored back as a
   uid (the original keeps DS:0x5771 records in uid form and resolves them
   again at drain time), which also covers a handler held in a local or a
   static global. */
/* ---- P3 key-action layer ------------------------------------------------ */

/* DS:0x54: 16-byte mask -> direction-code table, verbatim from the image.
   0x88 suppresses the event (opposite keys, or three-plus directions). */
static const uint8_t k_mask_code[16] = {
    0x00, 0x03, 0x05, 0x88, 0x07, 0x0A, 0x0C, 0x88,
    0x06, 0x09, 0x0B, 0x88, 0x88, 0x88, 0x88, 0x88
};
/* DS:0x3C pair state bytes (record order): up, down, left, right, button1,
   button2. Builtin 107 rewrites only the vk byte of each pair. */
static const uint8_t k_chord_state[6] = { 0x10, 0x20, 0x80, 0x40, 0x01, 0x02 };

/* FUN_1008_3fe4(code, action+1): the per-player direction/button machine. */
static void input_player_dispatch(jg_runtime *rt, uint8_t code,
                                  uint8_t action_plus_1) {
    if (action_plus_1 == 0) return;
    unsigned p = rt->input_owner[action_plus_1];
    if (p >= JG_INPUT_PLAYERS) p = 0;
    jg_input_player *pl = &rt->input_player[p];
    switch (code) {
    case 0x00: pl->current = 0; break;
    case 0x01: case 0x02: case 0x04: case 0x08: pl->buttons |= code; break;
    case 0xF7: case 0xFB: case 0xFC: case 0xFD: case 0xFE:
        pl->buttons &= code; break;
    default:
        pl->current = code;
        if (pl->remap) code = (uint8_t)jg_runtime_global_get(rt, code + 0x1C);
        break;
    }
    if (pl->script)
        /* The original posts raw uid words (player+0x8ACF, code+0x8ACF);
           the drain resolves them to the values below. */
        event_append(rt, (uint16_t)(pl->script + 0x8ACF),
                     (uint16_t)p, (uint16_t)code);
    if (pl->history == 0) {
        /* FUN_1008_debe arms the auto-repeat timer (callback 0x3EA2, delay
           DS:0x48F7 -- zero in the shipped image). The port keeps only the
           history nibble; auto-repeat is not modelled (documented). */
    }
    pl->history = (uint16_t)(pl->history * 16 + code);
    pl->remap = 0;  /* block+1 is cleared by the original */
}

static void input_timer_group(jg_runtime *rt, uint8_t action) {
    if (rt->ops.input_timer_group)
        rt->ops.input_timer_group(rt->ops.ctx, action);
}

void jg_runtime_input_bind(jg_runtime *rt, uint8_t handler, uint8_t action) {
    if (!rt) return;
    /* The engine's chord table holds the two shipped player slots (builtin
       107 rejects anything else). A script whose device base is still 0
       (137 before any device open -- every shipped site) dispatches with
       action = base - 1 = 0xFF, which the original reads out of its DS table
       and the port must not index here. */
    if (action >= JG_CHORD_SLOTS) return;
    for (unsigned vk = 0; vk < JG_INPUT_ACTIONS; vk++)
        if (rt->keyact[vk].action == action) {
            rt->keyact[vk].latch = 0;
            rt->keyact[vk].state = 0;
        }
    if (handler == 0) return;
    rt->action_mask[action] = 0;
    for (unsigned i = 0; i < JG_CHORD_WORDS; i++) {
        uint16_t vk = rt->chord[action][i];
        if (vk == 0 || vk >= JG_INPUT_ACTIONS) continue;  /* unbound slot */
        rt->keyact[vk].action = action;
        rt->keyact[vk].latch = handler;
        rt->keyact[vk].state = k_chord_state[i];
        if (rt->ops.key_is_down && rt->ops.key_is_down(rt->ops.ctx, vk))
            jg_runtime_input_key_down(rt, vk);
    }
}

int jg_runtime_input_key_down(jg_runtime *rt, uint16_t vk) {
    if (!rt || rt->input_disabled) return 1;
    if (vk > 0xFF) return 1;      /* the original accepts 0x100 and writes
                                     into the device block; we reject it */
    jg_keyact *e = &rt->keyact[vk];
    if (e->latch == 0) return 1;  /* consumed, or not bound */
    e->latch = 0;
    uint8_t state = e->state, action = e->action;
    if (state == 0x10 || state == 0x20 || state == 0x40 || state == 0x80) {
        rt->action_mask[action] |= (uint8_t)(state >> 4);
        input_timer_group(rt, action);
        state = k_mask_code[rt->action_mask[action]];
        if (state == 0x88) return 0;
    }
    input_player_dispatch(rt, state, (uint8_t)(action + 1));
    return 0;
}

int jg_runtime_input_key_up(jg_runtime *rt, uint16_t vk) {
    if (!rt) return 1;
    if (vk > 0xFF) return 1;
    jg_keyact *e = &rt->keyact[vk];
    if (e->state == 0) return 1;
    e->latch = 1;                 /* re-arm */
    uint8_t state = e->state, action = e->action;
    if (state == 0x10 || state == 0x20 || state == 0x40 || state == 0x80) {
        rt->action_mask[action] &= (uint8_t)~(state >> 4);
        if (rt->action_mask[action] != 0) {
            /* FUN_1008_debe: 0xC8 units, callback 1008:3dce. */
            for (size_t i = 0; i < JG_INPUT_SETTLE; i++)
                if (!rt->input_settle[i].live) {
                    rt->input_settle[i].live = true;
                    rt->input_settle[i].action = action;
                    rt->input_settle[i].due = rt->now + 200;
                    break;
                }
        }
        input_timer_group(rt, action);
        state = k_mask_code[rt->action_mask[action]];
    } else {
        state = (uint8_t)~state;  /* non-modifier release dispatches ~state */
    }
    if (state != 0x88)
        input_player_dispatch(rt, state, (uint8_t)(action + 1));
    return 0;
}

void jg_runtime_input_tick(jg_runtime *rt, uint32_t now_ms) {
    if (!rt) return;
    for (size_t i = 0; i < JG_INPUT_SETTLE; i++) {
        if (!rt->input_settle[i].live) continue;
        if ((int32_t)(now_ms - rt->input_settle[i].due) < 0) continue;
        rt->input_settle[i].live = false;
        uint8_t action = rt->input_settle[i].action;
        uint8_t state = k_mask_code[rt->action_mask[action]];
        if (state != 0x88)
            input_player_dispatch(rt, state, (uint8_t)(action + 1));
    }
}

void jg_runtime_input_set_disabled(jg_runtime *rt, bool disabled) {
    if (rt) rt->input_disabled = disabled;
}
void jg_runtime_input_set_script(jg_runtime *rt, unsigned player,
                                 uint16_t script) {
    if (rt && player < JG_INPUT_PLAYERS) rt->input_player[player].script = script;
}
void jg_runtime_input_set_owner(jg_runtime *rt, uint8_t action_plus_1,
                                uint8_t player) {
    if (rt) rt->input_owner[action_plus_1] = player;
}
uint16_t jg_runtime_input_state(const jg_runtime *rt, unsigned player) {
    return (rt && player < JG_INPUT_PLAYERS) ? rt->input_player[player].current : 0;
}
uint16_t jg_runtime_input_buttons(const jg_runtime *rt, unsigned player) {
    return (rt && player < JG_INPUT_PLAYERS) ? rt->input_player[player].buttons : 0;
}
uint16_t jg_runtime_input_history(const jg_runtime *rt, unsigned player) {
    return (rt && player < JG_INPUT_PLAYERS) ? rt->input_player[player].history : 0;
}

void jg_runtime_post_event(jg_runtime *rt, uint16_t target_word,
                           uint16_t arg1_word, uint16_t arg2_word) {
    uint16_t target =
        (uint16_t)((uint16_t)jg_runtime_var_get(rt, target_word) - 0x7531);
    if (target == 0) return;    /* uid 0 names no script (the leave handle) */
    event_append(rt, target, (uint16_t)jg_runtime_var_get(rt, arg1_word),
                 (uint16_t)jg_runtime_var_get(rt, arg2_word));
}

/* FUN_1008_35de: run every queued event. The count is read live and cleared
   only afterwards, so a handler that posts during the drain appends to this
   same pass and nothing pending is lost or run twice. */
size_t jg_runtime_event_dispatch(jg_runtime *rt) {
    size_t n = 0;
    for (size_t i = 0; i < rt->event_queue_count; i++) {
        const jg_script_event *ev = &rt->event_queue[i];
        /* uid -> handle; 0 names no script (a hover leave with no registered
           handler is uid 0x8ACF, which resolves to handle 0). */
        int32_t fn = jg_runtime_var_get(rt, ev->target);
        if (fn == 0) continue;
        /* FUN_1008_c63e parks the resolved arguments at DS:0x10AC and one word
           below it, i.e. frame slots 0 and 1, and then runs the stream with no
           frame of its own (cfe2 -> c418). Shipped handlers read them there:
           JUNGMAIN res0064 tests v13ff and forwards v13fe. */
        int32_t args[2];
        args[0] = (int32_t)ev->arg1;
        args[1] = (int32_t)ev->arg2;
        jg_runtime_var_set(rt, LOCAL_BASE, args[0]);
        jg_runtime_var_set(rt, (uint16_t)(LOCAL_BASE + 1), args[1]);
        if (rt->ops.call_script)
            rt->ops.call_script(rt->ops.ctx, (uint16_t)fn, args, 2);
        n++;
    }
    rt->event_queue_count = 0;
    return n;
}

/* ---- mouse-over handler (builtin 111) -------------------------------- */

/* The mouse bridge into that queue. The registration is a handle H and the
   queue stores handler uids, so post H + 0x8ACF (the uid of handle 0 is
   0x8ACF = 0x10000 - 0x7531): var_get turns that back into H. */
static void cursor_post(jg_runtime *rt, uint16_t target, uint16_t object,
                        bool enter) {
    event_append(rt, (uint16_t)(target + 0x8ACF), object, enter ? 1 : 0);
}

/* FUN_1008_2278: report the object leaving and forget it. The registration
   itself is untouched (only 3604 replaces it). */
static void cursor_leave(jg_runtime *rt) {
    cursor_post(rt, rt->cursor_script, rt->cursor_hover, false);
    rt->cursor_hover = 0;
}

/* FUN_1008_23c8: hit-test the point and report a change of the object under
   the pointer: leave the old one, then enter the new one. */
static void cursor_track(jg_runtime *rt, int16_t x, int16_t y) {
    uint16_t hit = 0;
    if (rt->ops.hit_test) hit = rt->ops.hit_test(rt->ops.ctx, x, y);
    if (hit == rt->cursor_hover) return;
    if (rt->cursor_hover) cursor_leave(rt);
    if (hit) {
        rt->cursor_hover = hit;
        cursor_post(rt, rt->cursor_script, hit, true);
    }
}

/* FUN_1008_3604: replace the registration. A pending hover is reported as a
   leave *before* the swap, so the leave names the old handler; a non-zero
   handler then re-tests the pointer position, which is how a freshly
   installed handler gets its first enter. The original always re-tests from
   GetCursorPos; the engine can only do that once the platform has reported a
   position (before then there is nothing meaningful to hit-test). */
static void cursor_attach(jg_runtime *rt, uint16_t handle) {
    if (rt->cursor_script && rt->cursor_hover) cursor_leave(rt);
    rt->cursor_script = handle;
    if (handle && rt->mouse_valid) cursor_track(rt, rt->mouse_x, rt->mouse_y);
}

void jg_runtime_set_mouse(jg_runtime *rt, int16_t x, int16_t y) {
    rt->mouse_x = x;
    rt->mouse_y = y;
    rt->mouse_valid = true;
    if (!rt->cursor_script) return;    /* FUN_1008_30ae gates on DS:0x1518 */
    if (rt->paused) return;            /* 30ae also gates on DS:0x5A54/0x5A62 */
    cursor_track(rt, x, y);
}

uint16_t jg_runtime_cursor_script(const jg_runtime *rt) {
    return rt->cursor_script;
}

uint16_t jg_runtime_cursor_hover(const jg_runtime *rt) {
    return rt->cursor_hover;
}

int16_t jg_runtime_mouse_x(const jg_runtime *rt) {
    return rt ? rt->mouse_x : 0;
}

int16_t jg_runtime_mouse_y(const jg_runtime *rt) {
    return rt ? rt->mouse_y : 0;
}

/* ---- tag 0x04 click regions + the click event (DS:0x55D9) ------------- */

const jg_hot_group *jg_runtime_hot_groups(const jg_runtime *rt, size_t *count) {
    if (count) *count = rt ? rt->hot_count : 0;
    return rt ? rt->hot_groups : NULL;
}

static jg_click_slot *click_slot(jg_runtime *rt, uint16_t handle, bool create) {
    for (size_t i = 0; i < rt->click_count; i++)
        if (rt->click_slots[i].handle == handle) return &rt->click_slots[i];
    if (!create || rt->click_count >= JG_MAX_CLICK_SLOTS) return NULL;
    jg_click_slot *s = &rt->click_slots[rt->click_count++];
    s->handle = handle;
    s->script = 0;
    s->state = -1;
    return s;
}

/* Payload byte +0x0E as the click scan reads it: a set slot overrides the
   global disable the 0x3788 pass materialised into every payload. */
static bool click_is_disabled(const jg_runtime *rt, uint16_t handle) {
    for (size_t i = 0; i < rt->click_count; i++)
        if (rt->click_slots[i].handle == handle)
            return rt->click_slots[i].state == 1;
    return rt->click_all_disabled;
}

uint16_t jg_runtime_click_script(const jg_runtime *rt, uint16_t handle,
                                 bool *disabled) {
    if (disabled) *disabled = rt ? click_is_disabled(rt, handle) : true;
    if (!rt) return 0;
    for (size_t i = 0; i < rt->click_count; i++)
        if (rt->click_slots[i].handle == handle)
            return rt->click_slots[i].script;
    return 0;
}

/* FUN_1008_2dc0 (flat 0x3fa0 -> 0x39c0 / 0x3788 / 0x346e): apply one 18-byte
   tag-0x04 record. See runtime.h for the branch table. */
static void hot_apply(jg_runtime *rt, const uint8_t *rec, uint16_t len) {
    if (len < 18) return;
    uint16_t uid_a = rd16(rec, 2), uid_b = rd16(rec, 4);
    uint8_t f14 = rec[0x0E], f15 = rec[0x0F], f16 = rec[0x10];

    if (f14) {                       /* control: every region / object */
        if (!f15 && !f16 && uid_b == 0) {   /* 0x346e(0): drop the table */
            rt->hot_count = 0;
            return;
        }
        for (size_t i = 0; i < rt->hot_count; i++) {
            if (f15 || f16) {
                rt->hot_groups[i].disabled = (f15 != 0);
            } else {
                rt->hot_groups[i].script = uid_b;   /* 0x346e(uid_b) */
                rt->hot_groups[i].disabled = false;
            }
        }
        if (f15 || f16) {
            /* 0x3788 walks every type-15 resource and writes its payload
               +0x0E; the engine cannot enumerate payload slots, so the flag
               is stored whole and every registered slot is stamped. */
            rt->click_all_disabled = (f15 != 0);
            for (size_t i = 0; i < rt->click_count; i++)
                rt->click_slots[i].state = f15 ? 1 : 0;
        }
        return;
    }

    if (uid_a == 0) {                /* register/refresh a rectangle */
        /* The record's coordinates are *world* coordinates (res129's
           full-screen region is (-400,-300)-(400,300)); shift them into the
           screen space the mouse point and the object rects use. */
        int16_t ox = 0, oy = 0;
        if (rt->ops.view_origin)
            rt->ops.view_origin(rt->ops.ctx, &ox, &oy);
        int16_t rect[4];
        for (int i = 0; i < 4; i++) {
            int16_t v = (int16_t)resolve_word(rt, rd16(rec, 6 + 2 * i));
            rect[i] = (int16_t)(v + ((i & 1) ? oy : ox));
        }
        jg_hot_group *g = NULL;
        for (size_t i = 0; i < rt->hot_count; i++)
            if (memcmp(rt->hot_groups[i].rect, rect, sizeof rect) == 0) {
                g = &rt->hot_groups[i];
                break;
            }
        if (!g) {
            if (rt->hot_count >= JG_MAX_HOT_GROUPS) return;
            g = &rt->hot_groups[rt->hot_count++];
        }
        memcpy(g->rect, rect, sizeof rect);
        /* 0x39c0 stores resolve(+4) - 0x7531, i.e. the uid form; a literal
           uid is unchanged by that round trip, and +4 == 0 clears it. */
        g->script = uid_b ? (uint16_t)(resolve_word(rt, uid_b) - 0x7531) : 0;
        g->disabled = false;
        return;
    }

    /* 0x2dc0 -> resolve(uid_a) -> 0x784a -> the loaded payload. The engine
       resolves through the variable store and keeps the slot by handle; no
       object is created or needed (creating one here would change the object
       table -- JUNGMAIN's fixed corpus count caught exactly that). */
    uint16_t handle = resolve_word(rt, uid_a);
    if (handle == 0) return;
    jg_click_slot *s = click_slot(rt, handle, true);
    if (!s) return;
    s->state = 0;                    /* payload +0x0E = 0 first (0x403a) */
    if (f16) { s->state = 1; return; }
    if (f15) return;                 /* explicitly clickable, script kept */
    s->script = uid_b;               /* raw word, as 0x406c stores it */
}

size_t jg_runtime_mouse_button(jg_runtime *rt, int16_t x, int16_t y,
                               uint8_t button, bool down) {
    if (!rt) return 0;
    /* 2b04 sets DS:0x5A59/0x5A61 and 2d2a clears them; neither a release nor
       the middle button posts anything, and the drag tail (0x2628) is not
       modelled -- no shipped script reads the drag state. */
    if (!down) return 0;
    if (button != JG_MOUSE_LEFT && button != JG_MOUSE_RIGHT) return 0;

    uint16_t target = 0, arg0 = 0;
    uint16_t hit = rt->ops.hit_test ? rt->ops.hit_test(rt->ops.ctx, x, y) : 0;
    if (hit && !click_is_disabled(rt, hit)) {
        uint16_t script = 0;
        for (size_t i = 0; i < rt->click_count; i++)
            if (rt->click_slots[i].handle == hit) {
                script = rt->click_slots[i].script;
                break;
            }
        if (script) {
            /* The object's uid is the word the script sees as argument 0. */
            target = script;
            arg0 = (uint16_t)(hit - 0x7531);
        }
    }
    if (!target) {                   /* 0x3e66: no object script -> scan */
        arg0 = 0;                    /* 0x3e64 discards the object uid */
        for (size_t i = rt->hot_count; i-- > 0; ) {
            const jg_hot_group *g = &rt->hot_groups[i];
            if (g->disabled || !g->script) continue;
            if (x < g->rect[0] || x >= g->rect[2]) continue;
            if (y < g->rect[1] || y >= g->rect[3]) continue;
            target = g->script;
            break;
        }
    }
    if (!target) return 0;
    event_append(rt, target, arg0, 0);
    return 1;
}

size_t jg_runtime_cursor_dispatch(jg_runtime *rt) {
    /* Hover notifications share the 1008:35de queue with tag-0x1E posts; this
       entry point stays for callers that only know about cursor traffic. */
    return jg_runtime_event_dispatch(rt);
}

/* Builtin 57's comparison: case-sensitive, unsigned bytes, stops at the
   first difference or a NUL, and returns the raw first-difference value
   (C strcmp / Win16 LSTRCMP shape -- 1008:0c52 stores AX straight into the
   result slot, so it is not normalised to -1/0/1). Shipped scripts only
   test its sign. */
static int32_t jg_strcmp(const char *a, const char *b) {
    for (;; a++, b++) {
        unsigned char ca = (unsigned char)*a, cb = (unsigned char)*b;
        if (ca != cb) return (int32_t)ca - (int32_t)cb;
        if (ca == 0)  return 0;
    }
}

static int32_t builtin_cb(void *ctx, uint16_t fn, const int32_t *args,
                          uint16_t argc) {
    jg_runtime *rt = ctx;
    int32_t out = 0;
    /* JG_TRACE_BUILTINS=1: log every engine-builtin call with its arguments
       (debug aid, like JG_TRACE_SCRIPTS/JG_TRACE_TAGS/JG_TRACE_BEH). Needed
       when a script's effect is a chain of builtins rather than records --
       e.g. JUNGBUGD res113's card animation. */
    if (getenv("JG_TRACE_BUILTINS")) {
        fprintf(stderr, "builtin fn=%u argc=%u", (unsigned)fn, (unsigned)argc);
        for (uint16_t k = 0; k < argc && k < 6; k++)
            fprintf(stderr, " arg%u=%d", (unsigned)k, (int)args[k]);
        fputc('\n', stderr);
    }
    if (rt->ops.builtin && rt->ops.builtin(rt->ops.ctx, fn, args, argc, &out))
        return out;

    switch (fn) {
    case 57: {                       /* strcmp(a,b) -- USER.430 LSTRCMP */
        if (argc < 2) return 0;
        const char *a = jg_runtime_string_resolve(rt, (uint16_t)args[0]);
        const char *b = jg_runtime_string_resolve(rt, (uint16_t)args[1]);
        /* A null handle (resolve -> NULL) compares as "": 1008:0c52 leaves
           the result slot unwritten when either side is null, which a
           16-bit builtin return cannot express. No shipped site passes 0. */
        return jg_strcmp(a ? a : "", b ? b : "");
    }
    case 58:                          /* stricmp(a,b) -- USER.471 LSTRCMPI.
                                         Zero shipped call sites. When it is
                                         ported, resolve both handles with
                                         jg_runtime_string_resolve exactly as
                                         case 57 does and fold the case. */
        return 0;
    case 46: {                       /* random(min,max) */
        if (argc < 2) return 0;
        int32_t lo = args[0] < args[1] ? args[0] : args[1];
        int32_t hi = args[0] < args[1] ? args[1] : args[0];
        uint32_t span = (uint32_t)(hi - lo) + 1u;
        rt->rng = rt->rng * 1103515245u + 12345u;
        return lo + (int32_t)(((rt->rng >> 16) & 0x7FFFu) % span);
    }
    case 47:                          /* iskeydown(vk) */
        return (argc >= 1 && jg_runtime_key_down(rt, (uint16_t)args[0])) ? 1 : 0;
    case 49:                          /* angle(x1,y1,x2,y2) -> atan2 deg*10 */
        if (argc < 4) return 0;
        return jg_atan2_deg10(args[3] - args[1], args[2] - args[0]);
    case 65:                          /* cos(angle deg*10) -> *10000 */
        return argc ? jg_cos_deg10(args[0]) : 10000;
    case 66:                          /* sin(angle deg*10) -> *10000 */
        return argc ? jg_sin_deg10(args[0]) : 0;
    case 126: {                       /* distance(x1,y1,x2,y2) */
        if (argc < 4) return 0;
        int64_t dx = args[0] - args[2];
        int64_t dy = args[1] - args[3];
        return jg_isqrt((int32_t)(dx * dx + dy * dy));
    }
    case 128:                         /* sqrt(x) integer */
        return argc ? jg_isqrt(args[0]) : 0;
    case 133: {                       /* quadrant(angle deg*10) -> 0..3 */
        if (argc < 1) return 0;
        /* No normalization: the original compares the raw 16-bit angle
           against 900/1800/2700, so negatives -> 0 and >2700 -> 3. */
        int32_t a = args[0];
        if (a < 900)  return 0;
        if (a < 1800) return 1;
        if (a < 2700) return 2;
        return 3;
    }
    case 127: {                       /* reflect(angle, normal) -> 2*n - a */
        if (argc < 2) return 0;
        /* REFLECTANGLE: (arg1*2 - arg0) reduced to [0, 3600) degrees*10. */
        int32_t r = 2 * args[1] - args[0];
        r %= 3600;
        if (r < 0) r += 3600;
        return r;
    }
    case 98:                          /* abs(x) */
        return argc ? (args[0] < 0 ? -args[0] : args[0]) : 0;
    case 121: {                       /* fixed add: {int,frac} += (a, b) */
        if (argc < 4) return 0;
        uint32_t t = ((uint32_t)(int32_t)(int16_t)args[0]
                      + (uint32_t)(int32_t)(int16_t)
                            jg_runtime_var_get(rt, (uint16_t)args[2]))
                         * 10000u
                   + (uint32_t)(int32_t)(int16_t)
                         jg_runtime_var_get(rt, (uint16_t)args[3])
                   + (uint32_t)(int32_t)(int16_t)args[1];
        pair_split(rt, args, t);
        return 0;
    }
    case 122:                         /* fixed multiply: {int,frac} *= (a, b) */
        if (argc < 4) return 0;
        pair_split(rt, args, pair_arg(args) * pair_at(rt, args));
        return 0;
    case 123: {                       /* fixed divide: {int,frac} /= (a, b) */
        if (argc < 4) return 0;
        int32_t den = (int32_t)pair_arg(args);
        int32_t num = (int32_t)pair_at(rt, args);
        if (den == 0) return 0;       /* the original traps on DIV by zero */
        if (den == -1) {              /* negation, wraps like the original */
            pair_split(rt, args, 0u - (uint32_t)num);
            return 0;
        }
        pair_split(rt, args, (uint32_t)(int32_t)(num / den));
        return 0;
    }
    case 131: {                       /* S_078: get object scratch word +0x3E */
        if (argc < 1) return 0;
        jg_object *o = object_by_handle(rt, (uint16_t)args[0]);
        if (!o || o->res1_type != 15) return 0;   /* 6782(0xF, ...) gate */
        return (int16_t)o->attr3e;
    }
    case 132: {                       /* S_079: set object scratch word +0x3E */
        if (argc < 2) return 0;
        jg_object *o = object_by_handle(rt, (uint16_t)args[0]);
        if (!o || o->res1_type != 15) return 0;
        o->attr3e = (uint16_t)args[1];
        return 0;
    }
    case 124:                         /* COLLIDE(x1,y1,x2,y2,&m1,&a1,&m2,&a2) */
        if (argc < 8) return 0;
        return collide(rt, args);
    case 115: {                       /* S_075 -> FUN_1000_1754: one path step
                                         per axis, written through two near
                                         pointers. Script args are
                                         (outX, outY, y2, x2, y1, x1, y0, x0,
                                         max, frame): the coordinates are
                                         interleaved (y,x). Proven from the
                                         wrapper (1008:138c): it pops the ten
                                         words into locals and pushes them to
                                         FUN_1754 in the order args[2]..args[9]
                                         (push -0xc, -0xa, -0x8, -0x6, -0x4,
                                         -0x2, di, si). FUN_1754 takes its
                                         first three pushed words as the AX
                                         block and the next three as the DX
                                         block, so for the pushes
                                         [y2,x2,y1,x1,y0,x0] the AX block is
                                         x2,x1,x0 and the DX block y2,y1,y0.
                                         The wrapper stores AX through args[0]
                                         and DX through args[1]; the shared
                                         exit pushes AX, i.e. the x result. */
        if (argc < 10) return 0;
        uint16_t out_x = (uint16_t)args[0];
        uint16_t out_y = (uint16_t)args[1];
        int16_t y2 = (int16_t)args[2], x2 = (int16_t)args[3];
        int16_t y1 = (int16_t)args[4], x1 = (int16_t)args[5];
        int16_t y0 = (int16_t)args[6], x0 = (int16_t)args[7];
        uint16_t max = (uint16_t)args[8], frame = (uint16_t)args[9];
        int16_t x = jg_sprite_path_step(x0, x1, x2, frame, max);
        int16_t y = jg_sprite_path_step(y0, y1, y2, frame, max);
        jg_runtime_var_set(rt, out_x, x);
        jg_runtime_var_set(rt, out_y, y);
        return x;
    }
    case 135:                         /* min(a,b) */
        return argc >= 2 ? (args[0] < args[1] ? args[0] : args[1]) : 0;
    case 136:                         /* max(a,b) */
        return argc >= 2 ? (args[0] > args[1] ? args[0] : args[1]) : 0;
    case 129:                         /* get current object global [0x14E2] */
        return jg_runtime_global_get(rt, 0x14E2);
    case 139:                         /* CD drive index [0x14D8] */
        return jg_runtime_global_get(rt, 0x14D8);
    case 140:                         /* function/object handle [0x10C4] */
        return jg_runtime_global_get(rt, 0x10C4);
    case 105: {                       /* swap current-X global, return old */
        int32_t old = jg_runtime_global_get(rt, 0x14E4);
        jg_runtime_global_set(rt, 0x14E4, argc ? args[0] : 0);
        return old;
    }
    case 110:                         /* set bool global 0x5A57 */
        jg_runtime_global_set(rt, 0x5A57, (argc && args[0] >= 1) ? 1 : 0);
        return 0;
    case 130:                         /* set bool global 0x5A58 */
        jg_runtime_global_set(rt, 0x5A58, (argc && args[0] != 0) ? 1 : 0);
        return 0;
    case 68: {                        /* S_063: get object status (visible) */
        if (argc < 1) return 0;
        jg_object *o = object_by_handle(rt, (uint16_t)args[0]);
        return o ? (o->visible ? 1 : 0) : 0;
    }
    case 108: {                       /* S_072: hide/show (handle, hide); 0 = all */
        uint16_t handle = (argc >= 1) ? (uint16_t)args[0] : 0;
        /* S_072's operand is the HIDE flag: +0x5C == 1 makes the per-frame
           loop skip the object (FUN_1000_60f0). 108(uid, 1) hides. */
        bool hide = (argc >= 2) ? args[1] != 0 : false;
        if (handle == 0) {
            for (size_t i = 0; i < rt->object_count; i++)
                rt->objects[i].hidden = hide;
        } else {
            jg_object *o = object_by_handle(rt, handle);
            if (o) o->hidden = hide;
        }
        return 0;
    }
    case 109:                         /* pause/resume the clock (0xE04A) */
        jg_runtime_set_paused(rt, argc >= 1 && args[0] != 0);
        return 0;
    case 90:
    case 91: {                       /* S_067/S_069: build a behaviour record.
                                        The DLL's constructors (FUN_1000_57d6's
                                        21-case table) each append one record
                                        to the object's behaviour array via
                                        FUN_1000_52c6 -> FUN_1000_5d06.
                                        Builtin 90 (S_067, flag=1) first calls
                                        FUN_1000_5324 to rewind the array, so
                                        it REPLACES the block; builtin 91
                                        (S_069, flag=0) appends. Kinds 1, 9,
                                        16 and 21 are ported as records here;
                                        the remaining constructors still feed
                                        the port's decoded field model.
                                        findings/bugdrop_intro_timeline.md
                                        section 10 has the traced sequence. */
        if (argc < 2) return 0;
        jg_object *o = object_find_or_create_behavior(rt, (uint16_t)args[0]);
        if (!o) return 0;
        uint16_t type = (uint16_t)args[1];
        /* The constructors encode every absolute argument with the same wrap
           (builtin 91's `word - 0x7531`, builtin 90's `word + 0x8ACF`; the
           two are the same modulo 65536). The record interpreter resolves it
           back with FUN_1000_45b2's remap-table lookup. */
        uint8_t rec[30];      /* the largest record any constructor builds */
        uint16_t len = 0;

        if (type == 1) {                 /* FUN_1000_5344, 10-byte record */
            len = 10;
            memset(rec, 0, len);
            rec[0] = 1;
            if (fn == 90) {
                /* Relative: raw frame numbers, no remap. 5344 runs 6364 with
                   the record's own words, then FUN_1000_5c90 ticks it once. */
                beh_rewind(o);
                uint16_t first = (uint16_t)(argc > 2 ? args[2] : 0);
                uint16_t last  = (uint16_t)(argc > 3 ? args[3] : 0);
                uint16_t iv    = (uint16_t)(argc > 4 ? args[4] : 0);
                rec[2] = (uint8_t)first;  rec[3] = (uint8_t)(first >> 8);
                rec[4] = (uint8_t)last;   rec[5] = (uint8_t)(last >> 8);
                rec[8] = (uint8_t)iv;     rec[9] = (uint8_t)(iv >> 8);
                if (!beh_append(o, rec, len)) return 0;
                uint16_t count = beh_frame_window(rt, o, first, last, first);
                beh_put16(o, 6, count);
                beh_start_at_record_and_tick(rt, o, 0);
            } else {
                /* Absolute: the words are uid references; the enter body
                   (45b2 case 1) resolves them and computes the count. */
                uint16_t w2 = beh_enc(argc > 2 ? args[2] : 0);
                uint16_t w4 = beh_enc(argc > 3 ? args[3] : 0);
                uint16_t w8 = beh_enc(argc > 4 ? args[4] : 0);
                rec[2] = (uint8_t)w2; rec[3] = (uint8_t)(w2 >> 8);
                rec[4] = (uint8_t)w4; rec[5] = (uint8_t)(w4 >> 8);
                rec[8] = (uint8_t)w8; rec[9] = (uint8_t)(w8 >> 8);
                if (!beh_append(o, rec, len)) return 0;
                if (!o->beh_cursor) beh_enter_chain(rt, o, 0);
            }
            o->beh_owned = true;
            return 0;
        }

        if (type == 9) {                 /* FUN_1000_56c8, 22-byte record */
            len = 22;
            memset(rec, 0, len);
            rec[0] = 9;
            int32_t p0 = argc > 2 ? args[2] : 0;   /* target x   */
            int32_t p1 = argc > 3 ? args[3] : 0;   /* target y   */
            int32_t p2 = argc > 4 ? args[4] : 0;   /* speed/steps */
            if (fn == 91) {
                /* Absolute: {9, steps, arms44e8, rel, tx, ty}. arg 6 is the
                   relative flag (record +5); arg 5 arms FUN_1000_44e8, which
                   turns the speed in +0x14 into a step count from the
                   distance (script 113 passes 32 for a 394-row slide). */
                uint16_t v2 = beh_enc(p2), v6 = beh_enc(p0), v8 = beh_enc(p1);
                rec[2] = (uint8_t)v2; rec[3] = (uint8_t)(v2 >> 8);
                /* `1 - (param == 0)`, i.e. the flag itself. +4 arms 44e8
                   (the speed -> step count); +5 means the target is
                   relative to the object's position. */
                rec[4] = (uint8_t)((argc > 5 && args[5] != 0) ? 1 : 0);
                rec[5] = (uint8_t)((argc > 6 && args[6] != 0) ? 1 : 0);
                rec[6] = (uint8_t)v6; rec[7] = (uint8_t)(v6 >> 8);
                rec[8] = (uint8_t)v8; rec[9] = (uint8_t)(v8 >> 8);
                if (!beh_append(o, rec, len)) return 0;
                if (!o->beh_cursor) beh_enter_chain(rt, o, 0);
            } else {
                /* Relative: the constructor fills the runtime fields itself
                   (+0x0A/+0x0C start, +0x0E/+0x10 target, +0x12 t = 0,
                   +0x14 speed), applies the arg-6 offset and ticks once.
                   +4/+5 stay 0, so the enter body would treat the stored
                   target as absolute -- which it already is. */
                beh_rewind(o);
                int16_t tx = (int16_t)p0, ty = (int16_t)p1;
                if (argc > 6 && args[6] != 0) { tx += o->x; ty += o->y; }
                rec[2] = (uint8_t)p2; rec[3] = (uint8_t)((uint32_t)p2 >> 8);
                rec[10] = (uint8_t)o->x; rec[11] = (uint8_t)((uint16_t)o->x >> 8);
                rec[12] = (uint8_t)o->y; rec[13] = (uint8_t)((uint16_t)o->y >> 8);
                rec[14] = (uint8_t)tx; rec[15] = (uint8_t)((uint16_t)tx >> 8);
                rec[16] = (uint8_t)ty; rec[17] = (uint8_t)((uint16_t)ty >> 8);
                rec[18] = 0; rec[19] = 0;
                rec[20] = (uint8_t)p2; rec[21] = (uint8_t)((uint32_t)p2 >> 8);
                if (!beh_append(o, rec, len)) return 0;
                if (argc > 5 && args[5] != 0) beh_steps_from_speed(o, 0);
                beh_start_at_record_and_tick(rt, o, 0);
            }
            o->beh_owned = true;
            return 0;
        }

        if (type == 16) {                /* FUN_1000_5bec */
            if (fn == 91) {
                /* Absolute: a 6-byte {16, interval, optional interval2}
                   record. 5bec never starts the walk, so the record is only
                   reached when a later constructor enters the block. */
                len = 6;
                memset(rec, 0, len);
                rec[0] = 16;
                uint16_t v2 = beh_enc(argc > 2 ? args[2] : 0);
                uint16_t v4 = beh_enc(argc > 3 ? args[3] : 0);
                rec[2] = (uint8_t)v2; rec[3] = (uint8_t)(v2 >> 8);
                rec[4] = (uint8_t)v4; rec[5] = (uint8_t)(v4 >> 8);
                if (!beh_append(o, rec, len)) return 0;
            } else {
                /* Relative: no record at all -- 5bec rewinds the block and
                   arms the timers directly (S_041 for timer B, S_036 through
                   5b78 for an optional second interval). */
                beh_rewind(o);
                uint16_t ms = (uint16_t)(argc > 2 ? args[2] : 0);
                if (!o->beh_data) {                  /* obj+0x32 == 0 */
                    o->interval_b = ms;
                    o->due_b = rt->now + ms;
                    o->due_a = rt->now + o->interval_a;
                } else {
                    o->due_b = (uint32_t)((int32_t)o->due_b
                                          - (int32_t)o->interval_b
                                          + (int32_t)ms);
                    o->interval_b = ms;
                }
                if (argc > 3) {
                    uint16_t ms2 = (uint16_t)args[3];
                    o->interval_a = ms2;
                    o->due_b = rt->now + o->interval_b;
                    o->due_a = rt->now + ms2;
                }
            }
            o->beh_owned = true;
            return 0;
        }

        if (type == 21) {                /* FUN_1000_592e, 14-byte record */
            /* {21, script uid, argc, params...}. 592e subtracts 0x7531 from
               the script word and from every parameter, and the host path
               (1008:c4a6 -> c63e) resolves each one, so the callee reads the
               parameter's VALUE in slot 0. */
            if (fn == 90) beh_rewind(o);
            uint16_t count = (uint16_t)(argc > 3 ? argc - 3 : 0);
            if (count > 4) count = 4;
            len = 14;
            memset(rec, 0, len);
            rec[0] = 21;
            uint16_t uidw = beh_enc(argc > 2 ? args[2] : 0);
            rec[2] = (uint8_t)uidw; rec[3] = (uint8_t)(uidw >> 8);
            rec[4] = (uint8_t)count; rec[5] = (uint8_t)(count >> 8);
            for (uint16_t k = 0; k < count; k++) {
                uint16_t w = beh_enc(args[3 + k]);
                rec[6 + k * 2] = (uint8_t)w;
                rec[7 + k * 2] = (uint8_t)(w >> 8);
            }
            if (!beh_append(o, rec, len)) return 0;
            if (!o->beh_cursor) beh_enter_chain(rt, o, 0);
            o->beh_owned = true;
            return 0;
        }
        /* Types whose constructors are not ported yet keep the decoded param
           block so the field model in scene.c can drive them. */
        o->behavior = type;
        if (type == 5) {
            /* Param block: {type, ctrl_x, ctrl_y, end_x, end_y, max, rel}.
               builtin 90 (S_067, relative) passes raw values; builtin 91
               (S_069, absolute) passes ctrl/end/max as uid handles. */
            o->frame = 0;
            o->px0 = o->x;
            o->py0 = o->y;
            if (fn == 90) {
                o->path_dynamic = false;
                o->px1 = (int16_t)(argc > 2 ? args[2] : 0);
                o->py1 = (int16_t)(argc > 3 ? args[3] : 0);
                o->px2 = (int16_t)(argc > 4 ? args[4] : 0);
                o->py2 = (int16_t)(argc > 5 ? args[5] : 0);
                o->path_max = (uint16_t)(argc > 6 ? args[6] : 0);
                if (argc > 7 && args[7] != 0) {
                    o->px1 += o->px0;
                    o->py1 += o->py0;
                    o->px2 += o->px0;
                    o->py2 += o->py0;
                }
            } else {
                o->path_dynamic = true;
                o->ux1 = (uint16_t)(argc > 2 ? (int32_t)args[2] - 0x7531 : 0);
                o->uy1 = (uint16_t)(argc > 3 ? (int32_t)args[3] - 0x7531 : 0);
                o->ux2 = (uint16_t)(argc > 4 ? (int32_t)args[4] - 0x7531 : 0);
                o->uy2 = (uint16_t)(argc > 5 ? (int32_t)args[5] - 0x7531 : 0);
                o->max_uid = (uint16_t)(argc > 6 ? (int32_t)args[6] - 0x7531 : 0);
                o->path_rel = (argc > 7 && args[7] >= 1) ? 1 : 0;
            }
        } else if (type == 8) {
            /* S_025 stop/hide: set the status byte (visible) off. */
            o->visible = false;
        } else {
            /* Other 21-case behaviors: preserve the decoded param block so a
               future per-frame port can consume it. */
            store_bparams(o, fn, args, argc);
        }
        return 0;
    }
    case 95: {                        /* set current type-15 object (0x14DC) */
        if (argc < 1) return 0;
        uint16_t handle = (uint16_t)args[0];
        uint16_t uid = (uint16_t)(handle - 0x7531);
        /* dispatch-check(uid, 15): the uid's resource must be type 15. */
        if (rt->ops.res_type && rt->ops.res_type(rt->ops.ctx, uid) != 15)
            return 0;
        jg_runtime_global_set(rt, 0x14DC, (int16_t)uid);
        return 1;
    }
    case 101: {                       /* create type-15 script object by uid */
        if (argc < 1) return 0;
        uint16_t handle = (uint16_t)args[0];
        uint16_t uid = (uint16_t)(handle - 0x7531);
        if (rt->ops.res_type && rt->ops.res_type(rt->ops.ctx, uid) != 15)
            return 0;
        if (refuse_this_create(rt, handle)) return 0;
        jg_object *o = object_find_or_create_behavior(rt, handle);
        /* 1278 again: a script-created object resolves its first frame now,
           not on its first draw. */
        if (o && !o->frame_cache_n) object_acquire_frames(rt, o, handle);
        return o ? (int16_t)handle : 0;
    }
    case 102: {                       /* destroy type-15 script object */
        if (argc < 1) return 0;
        uint16_t handle = (uint16_t)args[0];
        jg_object *o = object_by_handle(rt, handle);
        if (o) {
            o->alive = false;
            o->visible = false;
            o->visual_dirty = true;
            beh_unbind(o);
            jg_runtime_frame_release_all(rt, o);
        }
        return o ? 1 : 0;
    }
    case 111: {                       /* 0x6F: install the mouse-over handler.
                                         FUN_1008_3604: a handle whose resource
                                         is not type 14 is ignored and leaves
                                         the registration alone; the pushed
                                         result is the *previous* handler's
                                         handle (id2handle(DS:0x1518)). */
        int32_t prev = (int32_t)rt->cursor_script;
        if (argc < 1) return prev;   /* the original always pops one operand */
        uint16_t handle = (uint16_t)args[0];
        if (handle != 0 && rt->ops.res_type &&
            rt->ops.res_type(rt->ops.ctx, (uint16_t)(handle - 0x7531)) != 14)
            return prev;
        cursor_attach(rt, handle);
        return prev;
    }
    case 107: {                       /* FUN_1008_5066(value, position, slot):
                                         write one word of the action chord at
                                         DS:0x3C + slot*12, six u16 VK codes.
                                         The wrapper pushes (slot, field, vk),
                                         i.e. slot is the first argument and
                                         the value the last. The position ->
                                         record-word map is the helper's
                                         if-chain, 3/5/7/6/1/2 ->
                                         +0/+2/+4/+6/+8/+10; position 4 and
                                         any other value write nothing (the
                                         original falls out silently, it has
                                         no error path). All 60 shipped sites
                                         are statement position and discard
                                         the result. The original indexes the
                                         record with the 8-bit slot; only slots
                                         0/1 are the shipped player chords, so
                                         the engine ignores the rest rather
                                         than writing outside its table. */
        if (argc < 3) return 0;
        uint16_t slot = (uint16_t)args[0];
        uint16_t field = (uint16_t)args[1];
        if (slot > 1) return 0;
        unsigned word;
        switch (field) {
        case 3:  word = 0; break;
        case 5:  word = 1; break;
        case 7:  word = 2; break;
        case 6:  word = 3; break;
        case 1:  word = 4; break;
        case 2:  word = 5; break;
        default: return 0;            /* field 4 is unused by the original */
        }
        rt->chord[slot][word] = (uint16_t)args[2];
        return 0;                     /* the helper returns nothing */
    }
    case 137: {                       /* 1008:1a3a, wrapper case 0x89 ->
                                         FUN_1008_488e(mode, player). The
                                         script pushes (player, mode); the
                                         helper swaps them, so args[0] is the
                                         player and args[1] the mode. Decoded
                                         from the body (flat 0x5a6e):

                                           si   = 0x44BA + player*0x200
                                           base = si[+0x1FF]            (byte)
                                           owner[base] = player        (DS:0x48CB)
                                           if (mode == 0) -> own dispatch
                                           other = (player+1) & 1
                                           if (other[+0x1FF] && owner[other[+0x1FF]] == other)
                                               dispatch on other[+0x1FB] kind:
                                                 1 -> 3d06(0, obase-3)
                                                 2 -> 4fde(0, obase-1)   << unbind
                                                 5 -> 73fe(0, obase-5), +0x5A54 = (base==5)
                                           own dispatch on si[+0x1FB] kind:
                                                 1 -> 3d06(1, base-3)
                                                 2 -> 4fde(1, base-1)    << bind
                                                 5 -> 73fe(1, base-5), +0x5A54 = 1

                                         Only the keyboard binder (4fde) is
                                         modelled; 3d06/73fe are the joystick
                                         paths and stay stubs. The shipped
                                         sites are all `137 v13fe 1`, i.e. an
                                         attach with no device opened, so base
                                         is 0 until the platform seam sets it
                                         (the WIN.INI InputMethod1/2 profile
                                         path the original uses is not
                                         ported). */
        if (argc < 2) return 0;
        uint16_t player = (uint16_t)args[0];
        if (player > 1) return 0;
        jg_input_device *d = &rt->input_device[player];
        uint8_t base = d->base;
        uint8_t kind = d->type;                      /* the +0x1FB byte */
        rt->input_owner[base] = (uint8_t)player;     /* always, both modes */
        if (args[1] != 0) {
            /* Attach: release the other player's binding if that slot still
               owns it (the stale-binding bug), then record the keyboard stub
               kind -- 488e itself never writes +0x1FB; the engine has no
               device-open path, so the attach stands in for it, and the
               dispatch below uses the kind the slot had on entry. */
            d->status = 1;
            unsigned other = (unsigned)((player + 1) & 1);
            const jg_input_device *o = &rt->input_device[other];
            if (o->base != 0 && rt->input_owner[o->base] == (uint8_t)other) {
                switch (o->type) {
                case JG_INPUT_KIND_KEYBOARD:
                    jg_runtime_input_bind(rt, 0, (uint8_t)(o->base - 1));
                    break;
                case JG_INPUT_KIND_JOY1:
                case JG_INPUT_KIND_JOY5:
                default:
                    break;   /* 3d06 / 73fe: joystick binders, not modelled */
                }
            }
        } else {
            d->status = 0;                            /* mode 0: release only */
        }
        switch (kind) {                               /* own dispatch tail */
        case JG_INPUT_KIND_KEYBOARD:
            jg_runtime_input_bind(rt, 1, (uint8_t)(base - 1));
            break;
        default:
            break;                                    /* 3d06 / 73fe stubs */
        }
        if (args[1] != 0) d->type = JG_INPUT_TYPE_KEYBOARD;  /* stub */
        return 0;
    }
    case 120: {                       /* 1008:155a -> JUNGS01 S_076 (ordinal
                                         77): a whole-window scroll, not a
                                         dialog. The wrapper pushes the
                                         module hwnd (DS:0x0E1E), then the two
                                         script words, and returns the
                                         callee's AX, which S_076 (`lret 6`,
                                         JUNGS01 seg1 0x6df8 / file 0x7648)
                                         never sets -- so the result is
                                         undefined; all 5 shipped sites are
                                         statement position and discard it.
                                         The body stores the sprite object in
                                         the module global, GETCLIENTRECTs,
                                         derives the exposed strips from the
                                         object's +0x862..+0x868 rect/scroll
                                         fields, COPYRECTs, SCROLLDC x3,
                                         VALIDATERECTs and redraws the exposed
                                         borders through S_028. The engine has
                                         no window or DC and composites whole
                                         frames every tick, so a scroll has no
                                         observable effect: modelled as a
                                         no-op with a 0-based return rather
                                         than guessing a message box. Sites:
                                         JUNGBUGD res0994/res1022 `120 0 8`
                                         (player-out presentation) and
                                         JUNGPINB res0607 `120 2 0` (the
                                         milestone branch), all argc 2. See
                                         findings/input_path.md section 6. */
        if (argc < 2) return 0;
        return 0;
    }
    case 112:                         /* A_025: audio play; not wired yet */
        return 0;
    default:
        return 0;                     /* return-only stubs and not-yet-wired */
    }
}

/* ---- 0x26 comparator ------------------------------------------------- */

static int32_t compare_cb(void *ctx, int32_t b, int32_t a, uint8_t op) {
    jg_runtime *rt = ctx;
    int32_t out;
    if (rt->ops.compare && rt->ops.compare(rt->ops.ctx, b, a, op, &out))
        return out;

    /* Best-effort op encoding (see research notes): the low bits are condition
       flags (1=less, 2=equal, 4=greater) and 0x80 negates. Verified common ops
       in shipped streams are 0,1,2,4 and 0x81,0x82,0x84 -- consistent with
       this reading. Override via jg_runtime_ops.compare if it is ever wrong. */
    uint8_t base = op & 0x7F;
    int r = 0;
    if (base & 1)      r = (b < a);
    else if (base & 2) r = (b == a);
    else if (base & 4) r = (b > a);
    if (op & 0x80) r = !r;
    return r;
}

/* ---- lifecycle ------------------------------------------------------- */

jg_runtime *jg_runtime_create(const jg_runtime_ops *ops) {
    jg_runtime *rt = calloc(1, sizeof *rt);
    if (!rt) return NULL;
    rt->vars = calloc(GLOBAL_VARS, sizeof *rt->vars);
    rt->globals = calloc(GLOBAL_COUNT, sizeof *rt->globals);
    if (!rt->vars || !rt->globals) {
        free(rt->vars); free(rt->globals); free(rt);
        return NULL;
    }
    rt->fp = (int32_t)LOCALS_CAP - 1;   /* locals descend; see the struct */
    rt->rng = 0x12345678u;
    if (ops) rt->ops = *ops;

    rt->env.var_read     = jg_runtime_var_read_cb;
    rt->env.var_write    = jg_runtime_var_write_cb;
    rt->env.call_builtin = builtin_cb;
    rt->env.call_script  = call_script_cb;
    rt->env.ctx          = rt;
    return rt;
}

void jg_runtime_destroy(jg_runtime *rt) {
    if (!rt) return;
    for (size_t i = 0; i < rt->object_count; i++)
        free(rt->objects[i].beh_data);
    free(rt->vars);
    free(rt->globals);
    free(rt);
}

const jg_expr_env *jg_runtime_env(jg_runtime *rt) { return &rt->env; }

/* ---- tag 0x4E switch blocks ------------------------------------------ */

/* RPN run length including the 0x00 terminator, or 0 when unframeable. Mirrors
   expr.c's operand sizes. Used to frame the guard expression of a 0x4E block,
   which sits between the 10-byte header and the code/table. */
static size_t rpn_run_len(const uint8_t *b, size_t len) {
    size_t i = 0;
    while (i < len) {
        uint8_t t = b[i++];
        switch (t) {
        case 0x00:
            return i;
        case 0x01: case 0x02: case 0x04: case 0x25: case 0x26:
            if (i + 2 > len) return 0;
            i += 2;
            break;
        case 0x0C: case 0x0D:
            if (i + 4 > len) return 0;
            i += 4;
            break;
        default:
            break;
        }
    }
    return 0;
}

/* A tag-0x4E block is the scene-link table when every case body is a
   `0x12 <name[14]> 1` filename record (JUNGMAIN res32). Those cases are data,
   not code: scene.c's tag-0x4E handler parses the names and the block falls
   through. Every other 0x4E block carries executable case bodies selected by
   the guard expression -- the shape the port used to skip entirely. */
static bool is_link_name_table(const uint8_t *b, size_t len, size_t pos,
                               uint16_t size) {
    if (pos + 14 > len || size < 36) return false;
    uint16_t count = rd16(b, pos + 8);
    if (count == 0 || count > 8) return false;
    if (pos + 14 + (size_t)22 * count > len) return false;
    for (uint16_t k = 0; k < count; k++) {
        const uint8_t *e = b + pos + 14 + (size_t)22 * k;
        if (rd16(e, 0) != 0x12) return false;
        size_t n = 0;
        while (n < 14 && e[2 + n]) n++;
        if (n < 5 || n > 13) return false;
        if (memcmp(e + 2 + n - 4, ".bin", 4) != 0) return false;
        for (size_t j = 0; j < n; j++)
            if (e[2 + j] < 0x20 || e[2 + j] > 0x7E) return false;
    }
    return true;
}

/* ---- executor -------------------------------------------------------- */

static jg_status fail(jg_error *e, const char *fmt, ...);

jg_status jg_script_exec(jg_runtime *rt, const uint8_t *buf, size_t len,
                         int32_t *retval, jg_error *e) {
    size_t pos = 0;
    uint32_t steps = 0;
    int32_t rv = 0;

    while (pos + 2 <= len) {
        if (++steps > MAX_STEPS) {
            jg_error_set(e, "script: step limit (%u) exceeded", MAX_STEPS);
            return JG_ERR;
        }
        uint16_t tag = rd16(buf, pos);

        if (tag == 0x25) {                               /* jmp */
            if (pos + 4 > len) return fail(e, "script: jmp truncated at %zu", pos);
            int32_t t = (int32_t)pos + rds16(buf, pos + 2);
            if (t < 0) return fail(e, "script: jmp to negative at %zu", pos);
            pos = (size_t)t;
            if (pos >= len) break;                       /* goto end */
            continue;
        }

        if (tag == 0x4D || tag == 0x4F) {                /* if / if2 */
            if (pos + 6 > len) return fail(e, "script: if truncated at %zu", pos);
            int32_t  skip = rds16(buf, pos + 2);
            uint16_t size = rd16(buf, pos + 4);
            if (size < 6 || pos + size > len)
                return fail(e, "script: if size %u at %zu", size, pos);
            int32_t cond;
            jg_status s = jg_expr_eval(buf + pos + 6, size - 6, &rt->env,
                                       &cond, e);
            if (s != JG_OK) return s;
            if (cond) pos += size;
            else {
                int32_t t = (int32_t)pos + skip;
                if (t < 0) return fail(e, "script: if branch negative at %zu", pos);
                pos = (size_t)t;
                if (pos >= len) break;
            }
            continue;
        }

        if (tag == 0x26) {                               /* if-compare */
            if (pos + 10 > len) return fail(e, "script: ifcmp truncated at %zu", pos);
            int32_t  else_d = rds16(buf, pos + 2);
            uint16_t ua = rd16(buf, pos + 4);
            uint16_t ub = rd16(buf, pos + 6);
            uint8_t  op = buf[pos + 8];
            int32_t va = jg_runtime_var_get(rt, ua);
            int32_t vb = jg_runtime_var_get(rt, ub);
            int32_t cond = compare_cb(rt, vb, va, op);
            if (cond) pos += 10;
            else {
                int32_t t = (int32_t)pos + else_d;
                if (t < 0) return fail(e, "script: ifcmp branch negative at %zu", pos);
                pos = (size_t)t;
                if (pos >= len) break;
            }
            continue;
        }

        if (tag == 0x2B) {                               /* switch-on-uid */
            if (pos + 10 > len) return fail(e, "script: switch truncated at %zu", pos);
            uint16_t uid  = rd16(buf, pos + 2);
            uint16_t tbl  = rd16(buf, pos + 4);
            int32_t  dflt = rds16(buf, pos + 6);
            uint8_t  cnt  = buf[pos + 8];
            if (pos + tbl + (size_t)6 * cnt > len)
                return fail(e, "script: switch table overrun at %zu", pos);
            int32_t v = jg_runtime_var_get(rt, uid);
            int32_t dist = dflt;
            for (uint8_t k = 0; k < cnt; k++) {
                size_t p = pos + tbl + (size_t)6 * k;
                if (rd16(buf, p) == 0x71 && rd16(buf, p + 2) == (uint16_t)v) {
                    dist = rds16(buf, p + 4);
                    break;
                }
            }
            int32_t t = (int32_t)pos + dist;
            if (t < 0) return fail(e, "script: switch branch negative at %zu", pos);
            pos = (size_t)t;
            if (pos >= len) break;
            continue;
        }

        if (tag == 0x4E) {   /* link block: a switch, or the scene name table */
            /* Header {u16 0x4E, u16 0, u16 tbl, u16 size, u16 count, RPN guard}:
               `count` 6-byte 0x71 entries at +tbl map a guard value to a signed
               branch distance (from the record start); the default is +size,
               i.e. the byte after the block's code. The table does not have to
               lie inside the record: res116 puts it at +0x54 with size 0x48 and
               a two-record stub at +0x48 that jumps past it. Every shipped 0x4E
               record frames this way (322 of them, 13 of which are the
               scene-link name tables) -- the port used to treat them all as
               inert, which silently dropped whole script branches
               (findings/bugdrop_intro.md: BUGD res559's 5-way dispatch on its
               first argument). */
            if (pos + 10 > len)
                return fail(e, "script: link block truncated at %zu", pos);
            uint16_t tbl   = rd16(buf, pos + 4);
            uint16_t size  = rd16(buf, pos + 6);
            uint16_t count = rd16(buf, pos + 8);
            if (size < 14 || pos + size > len)
                return fail(e, "script: link block size %u at %zu",
                            (unsigned)size, pos);
            bool names = is_link_name_table(buf, len, pos, size);
            /* The scene link handler parses a name table and records the
               request; for every other block it is a no-op. */
            if (rt->ops.effect)
                rt->ops.effect(rt->ops.ctx, tag, buf + pos, size);
            if (names || count == 0 || tbl < 10 ||
                pos + tbl + (size_t)6 * count > len) {
                pos += size;
                continue;
            }
            int32_t sel = 0;
            size_t glen = rpn_run_len(buf + pos + 10, (size_t)tbl - 10);
            if (glen && jg_expr_eval(buf + pos + 10, glen, &rt->env, &sel, e)
                        != JG_OK)
                return JG_ERR;
            int32_t dist = size;                 /* default: after the code */
            for (uint16_t k = 0; k < count; k++) {
                size_t p = pos + tbl + (size_t)6 * k;
                if (rd16(buf, p) == 0x71 && rd16(buf, p + 2) == (uint16_t)sel) {
                    dist = rds16(buf, p + 4);
                    break;
                }
            }
            int32_t t = (int32_t)pos + dist;
            if (t < 0 || dist == 0 || (size_t)t > len)
                return fail(e, "script: link branch %d at %zu", (int)dist, pos);
            pos = (size_t)t;
            if (pos >= len) break;
            continue;
        }

        if (tag == 0x59 || tag == 0x4C) {                /* expr stmt / return */
            if (pos + 4 > len) return fail(e, "script: stmt truncated at %zu", pos);
            uint16_t size = rd16(buf, pos + 2);
            if (size < 4 || pos + size > len)
                return fail(e, "script: stmt size %u at %zu", size, pos);
            int32_t out;
            jg_status s = jg_expr_eval(buf + pos + 4, size - 4, &rt->env,
                                       &out, e);
            if (s != JG_OK) return s;
            if (tag == 0x59) {
                jg_runtime_global_set(rt, 0x40AE, out);  /* DS:0x40AE return reg */
                rv = out;
            }
            pos += size;
            continue;
        }

        if (tag == 0x2C) break;                          /* END */
        if (tag == 0x00) break;                          /* end-of-block (v1) */

        if (tag == 0x3B || tag == 0x3C) {   /* profile slot load/save: 10 bytes */
            if (pos + 10 > len)
                return fail(e, "script: profile op truncated at %zu", pos);
            /* 0x3B = slot <- atoi(GetPrivateProfileString(key,file)); 0x3C =
               WritePrivateProfileString(key, itoa(slot)). Record layout is
               {tag, slot, key-string, file-string, cipher, kind}; it never
               touches the object table (JUNGLE.EXE FUN_1008_aa68). With no
               profile store the slot keeps its script-set value -- the shipped
               data always presets it with a preceding 0x4C statement. */
            if (rt->ops.effect)
                rt->ops.effect(rt->ops.ctx, tag, buf + pos, 10);
            pos += 10;
            continue;
        }
        if (tag == 0x05) {                 /* create + bind behaviour: 8 bytes */
            if (pos + 8 > len)
                return fail(e, "script: create/bind truncated at %zu", pos);
            jg_object *o = object_create_from_word(rt, rd16(buf, pos + 2));
            if (o) {
                uint16_t word = rd16(buf, pos + 4);
                o->behaviour_res = resolve_word(rt, word);
                o->flags = buf[pos + 6];
                /* S_039: copy the type-13 payload into runtime-owned storage
                   and run its first record. A missing hook or a payload that
                   is empty/oversized leaves the object unbound, exactly like
                   the original's silent alloc/payload failure. */
                const uint8_t *payload = NULL;
                size_t payload_len = 0;
                if (rt->ops.res_data &&
                    rt->ops.res_data(rt->ops.ctx, word, &payload, &payload_len))
                    jg_runtime_behaviour_bind(rt, o, payload, payload_len);
            }
            if (rt->ops.effect)
                rt->ops.effect(rt->ops.ctx, tag, buf + pos, 8);
            pos += 8;
            continue;
        }
        if (tag == 0x02 || tag == 0x03) {                 /* create/destroy: 4 bytes */
            if (pos + 4 > len)
                return fail(e, "script: create/destroy truncated at %zu", pos);
            uint16_t word = rd16(buf, pos + 2);
            if (tag == 0x02) {
                object_create_from_word(rt, word);
            } else {
                jg_object *o = object_by_arg(rt, word);
                if (o) {
                    o->alive = false;
                    o->visible = false;
                    o->visual_dirty = true;
                    beh_unbind(o);
                    jg_runtime_frame_release_all(rt, o);
                }
            }
            if (rt->ops.effect)
                rt->ops.effect(rt->ops.ctx, tag, buf + pos, 4);
            pos += 4;
            continue;
        }
        if (tag == 0x18) {         /* re-bind object to another type-15: 12 B */
            if (pos + 12 > len)
                return fail(e, "script: rebind truncated at %zu", pos);
            uint16_t objw = rd16(buf, pos + 2);
            uint16_t neww = rd16(buf, pos + 4);
            uint16_t behw = rd16(buf, pos + 6);
            uint16_t scrw = rd16(buf, pos + 8);
            /* FUN_1008_e7a6 (decompiled 2026-12-04) reads word1 (+2) as the
               *new* type-15 and word2 (+4) as the *object*: both pass the
               0xF type gate, word1's descriptor +4 must be non-zero, then
               FUN_1008_e0ca(flag10, word2, word1) copies state and
               FUN_1008_64b8 frees word1's old object, and
               FUN_1008_a312(flag11, word6, word4) binds the behaviour to the
               object -- a312's third argument is the object (it resolves it
               through FUN_1008_669c(0xF)). `18 00 fe 13 12 8d ff 13` (res557)
               is therefore new=res1004, object=uid 0x8D12, behaviour=v13FF.
               The engine deliberately keeps the OPPOSITE mapping (word1 =
               object == `objw` above): with the decompiled order the menu
               oracle regressed by 2004 px at tick 0, because e0ca's state
               transfer and the v0022 phase selector are not modelled yet.

               Re-verified instruction-by-instruction on 2026-12-07 (flat
               0xf986): type_gate(0xF, rec+2); type_gate(0xF, rec+4);
               e0ca(rec+8?/flag rec+0x0A, source rec+2, target rec+4);
               7698(rec+2) destroys the SOURCE object; a312(flag rec+0x0B,
               behaviour rec+6, object rec+4) binds the behaviour to the
               TARGET. So the literal order is source@+2, target@+4 -- the
               code above is knowingly inverted and must be flipped together
               with (a) e0ca's state transfer and (b) the v0022 gate, not
               before. v0022 has no writer at all in the shipped build: its
               only intended writer is `RtLibInit` reached through
               GetProcAddress("RtLibInit"), and no shipped DLL exports that
               name (0 occurrences in all four), so the call is skipped and
               the slot keeps BSS zero -- see findings/warthog_phase.md.
               The shipped path that needs the real order is res557
               (res1002 -> Pumbaa) and res559 `18 00 12 8d 76 90 79 90`
               (source 0x8D12 -> target res1447). */
            if (rt->ops.res_type &&
                rt->ops.res_type(rt->ops.ctx, neww) == 15 &&
                rt->ops.res_type(rt->ops.ctx, objw) == 15) {
                jg_object *o = object_by_arg(rt, objw);
                uint16_t newh = resolve_word(rt, neww);
                bool ran = true;
                if (o && newh != o->handle) {
                    o->res1 = newh;
                    o->res1_type = 15;
                    o->frame = 0;
                    beh_unbind(o);
                    o->behaviour_res = resolve_word(rt, behw);
                    const uint8_t *payload = NULL;
                    size_t plen = 0;
                    if (behw && rt->ops.res_data &&
                        rt->ops.res_data(rt->ops.ctx, behw, &payload, &plen))
                        jg_runtime_behaviour_bind(rt, o, payload, plen);
                    o->visual_dirty = true;
                }
                if (ran && scrw && rt->ops.call_script)
                    rt->ops.call_script(rt->ops.ctx, resolve_word(rt, scrw),
                                        NULL, 0);
            }
            pos += 12;
            continue;
        }
        if (tag == 0x24 || tag == 0x3F) {                 /* sprite move: 8 bytes */
            if (pos + 8 > len)
                return fail(e, "script: sprite move truncated at %zu", pos);
            uint16_t word = rd16(buf, pos + 2);
            int32_t x = jg_runtime_var_get(rt, rd16(buf, pos + 4));
            int32_t y = jg_runtime_var_get(rt, rd16(buf, pos + 6));
            /* A move record can be an object's first reference: the original
               force-instantiates it (JUNGLE.EXE 1008:9a2c -> 669c(15, uid)). */
            jg_object *obj = object_by_arg(rt, word);
            if (!obj) obj = object_create_from_word(rt, word);
            if (obj) {
                if (tag == 0x24) { obj->x += (int16_t)x; obj->y += (int16_t)y; } /* relative */
                else             { obj->x  = (int16_t)x; obj->y  = (int16_t)y; } /* absolute */
                obj->visual_dirty = true;
            }
            pos += 8;
            continue;
        }
        if (tag == 0x19) {                                /* S_004: mirror (6 bytes) */
            if (pos + 6 > len)
                return fail(e, "script: mirror truncated at %zu", pos);
            jg_object *obj = object_by_arg(rt, rd16(buf, pos + 2));
            if (obj) {
                obj->mirror = (buf[pos + 4] != 0);
                obj->visual_dirty = true;
            }
            pos += 6;
            continue;
        }
        if (tag == 0x13) {                                /* timer: 12 bytes */
            if (pos + 12 > len)
                return fail(e, "script: timer truncated at %zu", pos);
            uint16_t idx = rd16(buf, pos + 2);
            uint16_t val = rd16(buf, pos + 4);
            uint32_t delay;
            if (buf[pos + 10] != 0) {                     /* resolve var uid */
                delay = (uint32_t)(uint16_t)jg_runtime_var_get(rt, rd16(buf, pos + 6));
            } else {                                      /* literal 32-bit */
                delay = (uint32_t)rd16(buf, pos + 6) | ((uint32_t)rd16(buf, pos + 8) << 16);
            }
            if (getenv("JG_TRACE_TIMER"))
                fprintf(stderr, "TIMER set idx=%u uid=%04x delay=%u flags=%u now=%u\n",
                        (unsigned)idx, (unsigned)val, (unsigned)delay,
                        (unsigned)buf[pos + 11], (unsigned)rt->now);
            jg_runtime_set_timer(rt, idx, val, delay, buf[pos + 11]);
            pos += 12;
            continue;
        }
        if (tag == 0x04) {                                /* click regions */
            /* 18 bytes: {tag, 0, uid_a, uid_b, x0, y0, x1, y1, f0, f1, f2}
               where x0..y1 are uid-encoded coordinates. FUN_1008_2dc0. */
            if (pos + 18 > len)
                return fail(e, "script: click region truncated at %zu", pos);
            hot_apply(rt, buf + pos, 18);
            pos += 18;
            continue;
        }
        if (tag == 0x0C) {                                /* event bind: 12 bytes */
            if (pos + 12 > len)
                return fail(e, "script: event truncated at %zu", pos);
            jg_runtime_set_event(rt, rd16(buf, pos + 2), rd16(buf, pos + 4),
                                 buf + pos + 6);
            pos += 12;
            continue;
        }
        if (tag == 0x15) {                                /* run script: 4 bytes */
            /* {0x15, u16 script uid}. All 13 shipped containers end res0 with
               `15 00 d0 8a` = run res1; that is the scene's screen script
               (JUNGMAIN res1 -> res57 -> res543 -> res551, the menu timeline).
               Handler JUNGLE.EXE 0xb602. argc = 0: no frame, no arguments. */
            if (pos + 4 > len)
                return fail(e, "script: run-script truncated at %zu", pos);
            int32_t fn = resolve_word(rt, rd16(buf, pos + 2));
            if (fn != 0 && rt->ops.call_script)
                rt->ops.call_script(rt->ops.ctx, (uint16_t)fn, NULL, 0);
            pos += 4;
            continue;
        }
        if (tag == 0x1E) {                                /* post event: 8 bytes */
            /* {tag, target word, arg1 word, arg2 word} -> the DS:0x5771 queue
               (FUN_1008_ea92); the drain runs it. Not a scene side effect: the
               runtime owns the queue and the caller owns the drain. */
            if (pos + 8 > len)
                return fail(e, "script: post truncated at %zu", pos);
            jg_runtime_post_event(rt, rd16(buf, pos + 2), rd16(buf, pos + 4),
                                  rd16(buf, pos + 6));
            pos += 8;
            continue;
        }

        /* Off by default (jg_runtime_enable_tag20): the shipped menu enters
           this record only in a state the engine cannot reproduce yet -- the
           v0022 phase selector decides whether res1000 created res1004's
           object -- so running it unconditionally regresses the oracle by
           ~1.8 k px at ticks 22/100. */
        if (tag == 0x22) {   /* script table step (FUN_1008_9f30) */
            /* {tag, u16 table_uid, u16 alt_uid, u16 counter_uid, u8 run_alt,
               u8 inc} -- 10 bytes. The uid must name a **type-9** resource:
               a table of command records (the shipped ones are all tag-0x01
               script calls). n = var[counter]; if n < record count, run the
               n-th record (FUN_1008_c502 counts, FUN_1008_d056 runs it); else
               run `alt` when run_alt is set. Finally increment the counter
               when inc is set. Shipped use: JUNGMAIN res60 runs res61's
               seven-step menu sequence (counter v0011), and res544 runs
               res545 by v0027 -- 546(arg)/547() pairs that create and bind
               the warthog object res1447. */
            if (pos + 10 > len)
                return fail(e, "script: table22 truncated at %zu", pos);
            uint16_t tablew = rd16(buf, pos + 2);
            uint16_t altw   = rd16(buf, pos + 4);
            uint16_t cntw   = rd16(buf, pos + 6);
            uint8_t  run_alt = buf[pos + 8];
            uint8_t  inc     = buf[pos + 9];
            uint16_t nth = (uint16_t)jg_runtime_var_get(rt, cntw);
            bool ran = false;
            if (rt->ops.res_type &&
                rt->ops.res_type(rt->ops.ctx, tablew) == 9 && rt->ops.res_payload) {
                const uint8_t *tbl = NULL;
                size_t tlen = 0;
                if (rt->ops.res_payload(rt->ops.ctx, resolve_word(rt, tablew),
                                        &tbl, &tlen) && tlen >= 2) {
                    size_t p = 0, want = 0;
                    uint16_t count = 0;
                    while (p + 2 <= tlen) {
                        uint16_t sz = jg_record_size_raw(tbl, tlen, p);
                        if (sz < 2 || p + sz > tlen) break;
                        if (count == nth) want = p;
                        count++;
                        p += sz;
                    }
                    if (nth < count) {
                        jg_error e2;
                        memset(&e2, 0, sizeof e2);
                        uint16_t sz = jg_record_size_raw(tbl, tlen, want);
                        (void)jg_script_exec(rt, tbl + want, sz, NULL, &e2);
                        ran = true;
                    }
                }
            }
            if (!ran && run_alt && altw && rt->ops.call_script) {
                uint16_t fn = resolve_word(rt, altw);
                (void)call_script_cb(rt, fn, NULL, 0, 0);
            }
            if (inc) jg_runtime_var_write_cb(rt, cntw, nth + 1);
            pos += 10;
            continue;
        }

        if (tag == 0x20 && rt->tag20_enabled) {   /* type gate, then a script */
            /* {tag, u16 uid, u16 script}. FUN_1008_c724 case 0x20:
                 handle = resolve(uid);
                 if (!type_gate(RESGETTYPE(handle), ...)) skip;
                 if (script) FUN_1008_cfe2(script);
               FUN_1008_6782's per-type gate is "is the resource ready": type 15
               needs its sprite object instantiated (descriptor byte +6 / our
               object table), media and stream types need a payload, which the
               container always supplies here. res1001 (JUNGMAIN) is the shipped
               user: `20 00 bb 8e b9 8e` = "if res1004's object exists, run
               res1002", which rebinds object uid 0x8D12 to res1004 +
               behaviour res588. Without this record the menu never leaves its
               type-13 sequencer object and Pumbaa never appears. */
            if (pos + 6 > len)
                return fail(e, "script: gate20 truncated at %zu", pos);
            uint16_t uidw = rd16(buf, pos + 2);
            uint16_t script = rd16(buf, pos + 4);
            uint16_t handle = resolve_word(rt, uidw);
            bool ready = false;
            if (rt->ops.res_type) {
                int16_t type = (int16_t)rt->ops.res_type(rt->ops.ctx, uidw);
                switch (type) {
                case 15: ready = object_by_handle(rt, handle) != NULL; break;
                case 16: ready = true; break;   /* descriptor +6 word */
                case 1: case 4: case 7: case 8: case 9: case 10:
                case 12: case 13: case 14: ready = true; break;  /* payload */
                default: ready = false; break;
                }
            }
            if (ready && script && rt->ops.call_script) {
                uint16_t fn = resolve_word(rt, script);
                int32_t result = call_script_cb(rt, fn, NULL, 0, 0);
                (void)result;
            }
            pos += 6;
            continue;
        }

        if (tag == 0x01) {   /* call script with inline args (FUN_1008_c63e) */
            /* {tag, u16 uid, u8 frame, u8 argc, u16 args[argc]} -- size
               (argc+3)*2. The handler resolves the uid, writes argument k to
               the address uid 0x13FE+k maps to (descending from the new frame
               base, exactly like token 0x0D), lowers DS:0x10AC by frame words,
               runs the callee through FUN_1008_cfe2 and pops the frame. It is
               the *record* form of the call token, and shipped JUNGMAIN's
               whole menu-animation half hangs off one of them: res0151
               (WM_ACTIVATE chain) -> res0002 `01 00 07 8b 00 00` -> res0056
               -> res0534 -> the step setters 536..542.

               Not implementing it left that chain dead (the engine ran
               res0 -> 55 -> 533 only), which is why the animation steps
               v0023/v0024 never advanced and Pumbaa never appeared. */
            if (pos + 6 > len)
                return fail(e, "script: call01 truncated at %zu", pos);
            uint16_t uidw = rd16(buf, pos + 2);
            uint16_t frame = buf[pos + 4];
            uint16_t count = buf[pos + 5];
            size_t size = (size_t)(count + 3u) * 2u;
            if (pos + size > len)
                return fail(e, "script: call01 size %zu at %zu", size, pos);
            if (count > 8)
                return fail(e, "script: call01 argc %u at %zu",
                            (unsigned)count, pos);
            int32_t args[8];
            for (uint16_t k = 0; k < count; k++)
                args[k] = jg_runtime_var_get(rt, rd16(buf, pos + 6 + 2 * (size_t)k));
            /* Same path as token 0x0D: the frame push, the argument copy and
               the callee run all live in call_script_cb. */
            (void)call_script_cb(rt, (uint16_t)resolve_word(rt, uidw),
                                 args, count, frame);
            pos += size;
            continue;
        }

        /* Side-effect record: frame it, forward it, advance. */
        uint16_t size = jg_record_size_raw(buf, len, pos);
        if (size < 2 || pos + size > len)
            return fail(e, "script: tag %#x unframeable at %zu", tag, pos);
        if (tag != 0x2D && rt->ops.effect)              /* 0x2D = NOP */
            rt->ops.effect(rt->ops.ctx, tag, buf + pos, size);
        pos += size;
    }

    if (retval) *retval = rv;
    return JG_OK;
}

static jg_status fail(jg_error *e, const char *fmt, ...) {
    if (e) {
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(e->msg, sizeof e->msg, fmt, ap);
        va_end(ap);
    }
    return JG_ERR;
}
