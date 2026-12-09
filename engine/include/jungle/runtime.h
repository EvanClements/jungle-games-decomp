#ifndef JG_RUNTIME_H
#define JG_RUNTIME_H
#include <stdbool.h>
#include <stdint.h>
#include "jungle/error.h"
#include "jungle/expr.h"

/* Live script runtime: the state an executing type-14 command stream sees.

   This is the behavioural port of the JUNGLE.EXE script VM's data side:
     - the uid -> value store (the two range-split word tables DS:0x151E /
       DS:0x27FC collapsed into one flat uid-indexed array),
     - the DS globals the record handlers and builtins read/write,
     - the expression environment (bound to the store), and
     - a record executor that steps one type-14 resource from offset 0.

   Effect records (sprite/audio/window/...) are forwarded to the optional
   `effect` hook; the engine player implements the actual side effects there.
   This keeps the interpreter platform-free and unit-testable. */

typedef struct jg_runtime jg_runtime;

/* Largest type-13 behaviour payload the runtime will copy. The shipped corpus
   tops out at 6454 bytes (JUNGSHOT res 844); a larger block is left unbound
   rather than truncated, so a malformed resource can never run off the end. */
#define JG_BEHAVIOUR_MAX 8192u

/* JUNGS01 allocates 0x30 bytes for the composite part array = 4 x 12-byte
   entries (type-13 kind 2). */
#define JG_MAX_PARTS 4

/* The object's sprite cache (JUNGS01 1000:5f14 / 5ea2 / 6054): up to 20
   {far pointer, uid} entries at obj+0x2C with the count at obj+0x42, MRU first,
   the tail evicted (and released through the app's load hook) when a 21st uid
   arrives. The port keeps the uid and lets the scene's load hook decide what
   is actually resident (jungle/residency.h), so an entry here is a reference
   held for as long as the entry lives. */
#define JG_FRAME_CACHE 20u

/* String pool (JUNGLE.EXE 1008:e9c2, the handle resolver behind builtins
   57/58/99/100/116/117/118). Slot i (0-based) is addressed by handle i+1,
   and each slot holds 128 bytes: the setchar builtin's bound is 0x7F, i.e.
   127 chars + NUL. Shipped content addresses handles up to 15, so 32 slots
   cover it; anything larger resolves to "" rather than faulting. */
#define JG_STRING_SLOTS     32u
#define JG_STRING_SLOT_SIZE 128u

/* Object table. Objects are created by tag 0x02 {tag, uid} and tag 0x05
   {tag, obj_uid, behaviour_uid, flags} -- NOT by tag 0x3B/0x3C, which is WIN.INI
   profile slot load/save (JUNGLE.EXE FUN_1008_aa68; verified 2026-12-03). A
   script word naming a resource resolves through the uid rule to its handle,
   which IS the resource index: literal uid = index + 0x8ACF, and
   jg_runtime_var_get() performs the resolve. Only type 15 has a real create
   case; type-1 resources are animation frames of a type-15, never objects.
   See findings/descriptor_bank.md. */
typedef struct {
    uint16_t uid;
    uint16_t res1;      /* resource index (0x8000 flag cleared) */
    uint16_t handle;    /* builtin handle: uid+0x7531 for type-15, res1 for sprites */
    uint16_t res2;
    int16_t  res1_type; /* container resource type of res1 (-1 = unknown) */
    int16_t  x, y;      /* screen position (hot-spot aligned) */
    uint8_t  flags;
    bool     alive;
    bool     visible;
    /* sprite-animation timers (S_036/S_040/S_041/S_059 semantics) */
    uint32_t due_a, due_b;   /* ms deadlines (0 = not armed) */
    uint16_t interval_a, interval_b;
    uint16_t frame;          /* current animation frame */
    /* type-5 path-follow behavior (S_067/S_069 -> FUN_1000_54b8). Builtin
       90/91's constructors write one record into the behaviour block below
       (FUN_1000_52c6 -> FUN_1000_5d06); kinds 1/9/16/21 are ported that way,
       so this field now only holds the types whose constructor body is not
       (5, 8 and the decoded bparam[] cases). */
    uint16_t behavior;       /* field-model behavior type (0 = none, 5 = path) */
    int16_t  px0, py0;       /* path start (P0) */
    int16_t  px1, py1;       /* path control (P1) */
    int16_t  px2, py2;       /* path end (P2) */
    uint16_t path_max;       /* max frame (0 = invalid) */
    /* builtin 91 (S_069, absolute variant): P1/P2/max are uid references
       resolved from the variable store each frame; path_rel re-applies the
       P0 offset. P0 is still the object position captured at construction. */
    bool     path_dynamic;
    uint16_t ux1, uy1;       /* P1 uid refs (dynamic mode) */
    uint16_t ux2, uy2;       /* P2 uid refs (dynamic mode) */
    uint16_t max_uid;        /* max-frame uid ref (dynamic mode) */
    uint16_t path_rel;       /* rel_flag (dynamic mode) */
    /* Other 21-case behaviors (FUN_1000_57d6): the decoded param block after
       `type`. builtin 90 (relative) stores raw values; builtin 91 (absolute)
       stores uid handles minus 0x7531, matching the constructors. Type 8 is
       stop/hide (visible=false) and needs no params. */
    int16_t  bparam[6];
    uint8_t  bparam_count;
    uint16_t behavior_frames; /* type 1: total animation frames |b-a|+1 */
    /* Bounding rect (left/top/right/bottom) for the dirty-rect pipeline:
       current after the last render, previous from the frame before. */
    int16_t r_left, r_top, r_right, r_bottom;
    int16_t pr_left, pr_top, pr_right, pr_bottom;
    bool     visual_dirty;  /* position/frame changed since last dirty render */
    bool     mirror;        /* horizontal mirror (tag 0x19 / S_004; blit uses it,
                               the JUNGS01 flip byte is obj+0x3A) */
    bool     flip_v;        /* vertical mirror (JUNGS01 obj+0x3B; no tag sets it yet) */
    /* JUNGS01 object fields the script builtins reach (see
       findings/sprite_object_struct.md and builtin_port_status.md):
       +0x3E is a script scratch/flag word read only by S_078/S_079 (builtins
       131/132); +0x5C is the hide flag S_072 sets (builtin 108 passes its
       operand straight through, so 108(uid, 1) HIDES); +0x5D/+0x5E are the
       two hit-test overrides S_080 (builtin 138) honours. */
    uint16_t attr3e;        /* +0x3E */
    uint16_t group;         /* +0x38 collision / z-order domain */
    uint16_t behaviour_res; /* type-13 behaviour resource bound by tag 0x05 */
    /* Type-13 kind 2 (dynamic composite): up to 4 frames of this object's
       type-15 frame bank drawn simultaneously, resolved to type-1 sprite
       resources. JUNGS01 keeps the same set as 12-byte entries at obj+0x2E
       with the count at obj+0x4C; the boxes are per-part sprite boxes at the
       object anchor, and the object rect is their union. */
    uint16_t part_sprite[JG_MAX_PARTS];
    uint8_t  part_count;
    /* Type-13 behaviour block (S_039). The payload is copied into a private
       mutable buffer because the record interpreters rewrite resolved uids,
       counters and armed flags in place. `beh_cursor` is the current record
       offset + 1 (0 = not started), and `beh_kind` is that record's u16 kind
       (0 = none). See findings/descriptor_bank.md section 8. */
    uint8_t *beh_data;      /* private copy, owned by the runtime */
    uint16_t beh_size;      /* bytes copied (0 = unbound) */
    uint16_t beh_cursor;    /* current record offset + 1 (0 = not started) */
    uint16_t beh_kind;      /* kind of the current record (0 = none) */
    bool     beh_latched;   /* +0x58: kind 13 timestamp latch */
    bool     beh_animated;  /* +0x55: kind 1/5/9 animation enabled */
    bool     beh_dirty;     /* this record changed the object (per record) */
    bool     beh_moved;     /* +0x4F: a mover ran during the current chain */
    bool     beh_loop_break;/* +0x5A: kind-6 loop control break */
    uint16_t beh_frame_first, beh_frame_last; /* kind 1/15 frame window */
    bool     beh_frame_ascending;             /* obj+0x53: first <= last */
    /* Builtin 90/91 appended a record (FUN_1000_52c6/5d06), so the record
       walker owns this object's animation and its timers. The scene's
       field-model loop (jg_scene_animate) must not tick it as well: a kind-16
       record arms due_a/due_b, which the generic re-arm skeleton would
       otherwise consume and advance the frame with. */
    bool     beh_owned;
    bool     hidden;        /* +0x5C: 1 = hidden */
    bool     hit_when_hidden; /* +0x5D: hit-test even when status is 0 */
    bool     hit_rect_only;   /* +0x5E: always hit inside the rect */
    /* The object's frame cache (1000:5f14/5ea2/6054), MRU first. Every uid a
       draw, rect or behaviour resolves for this object goes through it, so the
       scene's residency ledger sees the same load/release pattern the original's
       load hook does. Entry 0 is the most recently used. */
    uint16_t frame_cache[JG_FRAME_CACHE];
    uint8_t  frame_cache_n;
} jg_object;

typedef struct {
    /* Called for every non-control record that is executed. `rec` points at
       the full record (tag word + payload). May be NULL. */
    void (*effect)(void *ctx, uint16_t tag, const uint8_t *rec, uint16_t len);

    /* Builtin override. Return true and set *out to handle fn; otherwise the
       built-in table handles it (pure builtins) or returns 0 (stubs). */
    bool (*builtin)(void *ctx, uint16_t fn, const int32_t *args,
                    uint16_t argc, int32_t *out);

    /* String resolution for the string cluster (builtin 57 today). Called
       with the raw handle word, bit 15 included: a bit-15 handle is the
       "resource string" namespace, which the resource library resolves in
       the original (CALLF 1110:022c) and which the runtime cannot know
       about. Return true and set *out to a stable NUL-terminated string to
       resolve it; return false to make it resolve to "". Handles with bit
       15 clear always come from the runtime's own slot pool and are never
       passed here. *out must stay valid for the duration of the builtin
       call. May be NULL. */
    bool (*string_get)(void *ctx, uint16_t handle, const char **out);

    /* 0x26 if-compare override. Comparator arg order is (valB, valA, op).
       Return true and set *out to handle op; otherwise the default table is
       used. See runtime.c for the (best-effort) default op encoding. */
    bool (*compare)(void *ctx, int32_t b, int32_t a, uint8_t op, int32_t *out);

    /* Script-function call (expr token 0x0D). The runtime has already pushed
       the locals frame and copied args into local uids 0x13FE, 0x13FF, ...
       (the frame base, which is where shipped streams read their
       parameters); run the callee. Its return value is read from DS:0x40AE
       (set by the callee's 0x59 records), matching the original VM. May be
       NULL. */
    void (*call_script)(void *ctx, uint16_t fn, const int32_t *args,
                        uint16_t argc);

    /* Resolve frame `frame` of the type-15 bank `res` (the object's current
       type-15 resource, jg_object.res1 -- tag 0x18 can re-point an object away
       from the resource its handle names) to a type-1 sprite resource index
       (JUNGS01's frame bank at obj+0x30). Kind 2 builds its part list with
       this; false when the frame does not exist.
       May be NULL (then kind 2 aborts and advances, as the original does on a
       bad index). */
    bool (*frame_sprite)(void *ctx, uint16_t handle, uint16_t frame,
                         uint16_t *sprite_res);

    /* Resolve a script uid word to its container resource type: the tags
       0x02/0x05 creation path and builtins 95/101/102 all need RESGETTYPE.
       The scene implements it as resolve(word) -> container index -> type.
       Returns -1 when unmapped or when NULL (creation then does nothing). */
    int16_t (*res_type)(void *ctx, uint16_t uid);

    /* Raw payload of the container resource at index `handle` (any type).
       The tag-0x02/0x05 creation path reads the type-15 header's initial
       sprite uid (+0x0C) through this. May be NULL (no gate). */
    bool (*res_payload)(void *ctx, uint16_t handle, const uint8_t **data,
                        size_t *len);

    /* Fetch the raw payload of the type-13 resource named by a script word
       (tag 0x05's behaviour uid). The runtime copies it immediately, so the
       pointer only has to stay valid for the call. The scene resolves the
       word through the variable store and checks the container type. When
       NULL, tag 0x05 records `behaviour_res` but binds no block. */
    bool (*res_data)(void *ctx, uint16_t word, const uint8_t **data,
                     size_t *len);

    /* obj+0x40: the byte count of the object's current sprite bank -- the
       type-15 header's frame count, or 1 for a bare type-1 resource. The
       frame-window setter FUN_1000_6364 rejects a window whose endpoints are
       not valid frames instead of writing it (`first < count && last <
       count`), so kind 1 and kind 15 need this. Return -1 when unknown (then
       the port cannot gate and writes the window unconditionally, as the
       pre-2026-12-07 port always did). May be NULL. */
    int32_t (*frame_count)(void *ctx, uint16_t handle);

    /* World->screen origin for the scene's centred 7L coordinates, in pixels
       (the viewport's (w-1)/2, (h-1)/2). The tag-0x04 region records store
       their rectangles in WORLD coordinates -- JUNGMAIN's res129 registers
       (-400,-300)-(400,300), the whole 800x600 world, as its full-screen
       region -- while object rects, the hit test and the mouse dispatch all
       work in screen coordinates, so a registered rect has to be shifted by
       this at registration. NULL means (0,0): synthetic tests stay in plain
       screen space. */
    void (*view_origin)(void *ctx, int16_t *x, int16_t *y);

    /* Sprite load/release hook: ctx+0x14, i.e. FUN_1008_69e4 (installed once
       by S_059 from the sprite init). acquire(uid) loads the frame's sprite or
       takes another reference and returns false when the arena refuses it
       (1000:1278 then fails the create); release(uid) drops one reference and
       frees at zero. The scene implements both over jungle/residency.h. May be
       NULL: then nothing is tracked and nothing can be refused. */
    bool (*sprite_acquire)(void *ctx, uint16_t uid);
    void (*sprite_release)(void *ctx, uint16_t uid, bool evicted);

    /* Scene hit test for builtin 111's hover tracking (JUNGS01 S_029): the
       handle of the topmost object under the point, or 0. The runtime calls
       it on every mouse move while a mouse-over handler is registered. NULL
       means nothing is ever under the pointer. */
    uint16_t (*hit_test)(void *ctx, int32_t x, int32_t y);

    /* Is the physical key `vk` currently down? Used by the key-action bind
       pass (FUN_1008_4fde's GetKeyState step) to catch keys held while a
       chord is installed. NULL = nothing is held. */
    bool (*key_is_down)(void *ctx, uint16_t vk);

    /* Select the timer group tied to an input action (FUN_1008_dda6: it
       searches the DS:0x5711 table for the action id and enables that group).
       Called on every action-layer event. May be NULL. */
    void (*input_timer_group)(void *ctx, uint8_t action);

    void *ctx;
} jg_runtime_ops;

jg_runtime *jg_runtime_create(const jg_runtime_ops *ops);
void        jg_runtime_destroy(jg_runtime *rt);

/* String pool, slot-indexed (0-based). set() copies at most
   JG_STRING_SLOT_SIZE-1 chars plus NUL (truncating) and ignores an index >=
   JG_STRING_SLOTS; get() returns the slot text ("" when out of range, never
   NULL). The pool is zero-initialised, so every slot starts empty. */
void        jg_runtime_string_set(jg_runtime *rt, uint16_t index, const char *s);
const char *jg_runtime_string_get(const jg_runtime *rt, uint16_t index);

/* Full resolver, mirroring 1008:e9c2: handle 0 -> NULL; a bit-15 handle ->
   ops.string_get (the resource-string namespace, no -1 adjustment; "" when
   the hook is NULL or declines); otherwise slot (handle & 0x7FFF) - 1, or
   "" when that index is past the pool. Never returns a dangling pointer; a
   NULL runtime resolves to "" (like an out-of-range handle). */
const char *jg_runtime_string_resolve(const jg_runtime *rt, uint16_t handle);

/* Direct variable access. uids >= 0x159F are object handles and are computed
   as uid + 0x7531 (read-only; writes are ignored).

   The locals region (uid 0x13FE..0x159E) DESCENDS from the frame base: uid
   0x13FE+k is the k-th word below it, mirroring the original's
   `[DS:0x10AC] + 0x27FC - 2*uid` (FUN_1008_1bf2 / FUN_1008_2020). A callee's
   slot k therefore aliases the caller's slot (frame_size + k), which shipped
   content relies on. Reads/writes outside the window are ignored. */
void    jg_runtime_var_set(jg_runtime *rt, uint16_t uid, int32_t val);
int32_t jg_runtime_var_get(const jg_runtime *rt, uint16_t uid);

/* Number of script-function calls refused because the locals window ran out
   (a nesting/size guard, not original behaviour -- the original would run
   past its own local area). Non-zero means the interpreter hit a runaway
   call chain; jg_scene surfaces it through jg_scene_script_errors(). */
uint32_t jg_runtime_frame_faults(const jg_runtime *rt);

/* Object table accessors (bind/create/destroy records). */
size_t         jg_runtime_object_count(const jg_runtime *rt);
const jg_object *jg_runtime_objects(const jg_runtime *rt);
jg_object      *jg_runtime_objects_mut(jg_runtime *rt);

/* Per-frame type-13 behaviour pass (JUNGS01 S_001 / FUN_1000_4b16 +
   FUN_1000_45b2). Advances the current record of every object that holds a
   behaviour block -- tag 0x05's bind, or the records builtin 90/91 appends --
   using `now_ms` as the engine clock, and returns the number of objects whose
   anchor moved during the pass. Matching S_001, it skips objects whose walk
   has not started (beh_cursor == 0), whose +0x5B is clear (not modelled) and
   hidden ones (+0x5C). Unknown record kinds are inert:
   they are counted (jg_runtime_behaviour_inert) and skipped, never executed. */
size_t jg_runtime_behaviour_tick(jg_runtime *rt, uint32_t now_ms);

/* Number of objects with a type-13 block currently bound. */
size_t jg_runtime_behaviour_bound(const jg_runtime *rt);

/* Number of dispatch calls that hit a record kind with no engine body. */
size_t jg_runtime_behaviour_inert(const jg_runtime *rt);

/* JUNGS01 1000:606e -- resolve frame uid `uid` for object `o` through its own
   20-entry MRU cache (1000:5f14 promotes a hit, 5ea2 inserts at the front and
   evicts the tail through 6054's release): a hit costs nothing, a miss goes
   through ops.sprite_acquire. Returns false when the load hook refused the
   load -- the caller then treats the frame as unresolvable, and a create that
   cannot resolve its first frame fails exactly like 1000:1278. */
bool jg_runtime_frame_acquire(jg_runtime *rt, jg_object *o, uint16_t uid);

/* Drop every reference the object's frame cache holds (called when the object
   is destroyed: the original frees its frame array and releases the entries). */
void jg_runtime_frame_release_all(jg_runtime *rt, jg_object *o);

/* Object animation timers (JUNGS01 S_036/S_041/S_040/S_059). The original
   stores 32-bit (lo,hi) intervals; the engine models intervals as 16-bit ms
   and due times as 32-bit ms, so `hi` is accepted and ignored. */
void jg_object_arm_b(jg_object *o, uint16_t lo, uint16_t hi, uint32_t now_ms);
void jg_object_arm_a(jg_object *o, uint16_t lo, uint16_t hi, uint32_t now_ms);
void jg_object_set_due_b(jg_object *o, uint32_t due);
void jg_object_set_due_a(jg_object *o, uint32_t due);

/* Timer table (tag 0x13) and event table (tag 0x0C). */
typedef struct {
    uint16_t idx;
    uint16_t val;
    uint32_t delay;
    uint32_t deadline;
    uint8_t  flags;
} jg_timer;

typedef struct { uint16_t slot[4]; uint8_t flag; } jg_event_slot;

size_t            jg_runtime_timer_count(const jg_runtime *rt);
const jg_timer   *jg_runtime_timers(const jg_runtime *rt);
const jg_event_slot *jg_runtime_events(const jg_runtime *rt);
void              jg_runtime_set_time(jg_runtime *rt, uint32_t now_ms);

/* Advance the clock to `now` and collect every expired timer's script-fn
   handle into fns[0..max). One-shot timers (flags == 0) are removed;
   periodic timers are re-armed for their delay. Returns the count collected. */
size_t            jg_runtime_poll_timers(jg_runtime *rt, uint32_t now,
                                          uint16_t *fns, size_t max);

/* Builtin 109: pause / resume the script clock (JUNGLE.EXE 1008:e04a). While
   paused the frame clock keeps running but no timer deadline is compared;
   resuming shifts every deadline (timer table and object timers) forward by
   the paused duration, which is the original's compensation pass. Returns
   nothing. */
void              jg_runtime_set_paused(jg_runtime *rt, bool paused);
bool              jg_runtime_paused(const jg_runtime *rt);

/* Tag 0x20 (FUN_1008_c724 case 0x20): "if the resource named by word1 is
   ready, run script word2". The implementation is decompile-verified but
   default-OFF: the shipped JUNGMAIN menu only reaches it in a state the engine
   cannot reproduce yet, because the v0022 phase selector decides whether
   res1000 instantiated res1004's object at all (see the record's comment in
   runtime.c and findings/menu_poses.md). Enable once v0022 is modelled. */
void              jg_runtime_enable_tag20(jg_runtime *rt, bool on);
bool              jg_runtime_tag20_enabled(const jg_runtime *rt);

/* RT_035 equivalent: resolve uid to its type-15 behavior object and arm both
   object timers -- S_041(interval_b) then S_036(interval_a) -- at `now_ms`.
   Returns the object, or NULL if no such object exists. */
/* Device faithfulness switch: refuse the *next* create of the type-15 resource
   `res_index` (the object handle: 109 for the Bug Drop card paper), once. This models the one measurement the content cannot
   express (findings/create_gate.md 5): on the device, BUGD's load script
   (`res93`'s `CREATE-obj v0688` = uid 109, the rules-card paper) fails, so the
   object does not exist during the intro; the reveal's `101(109)` then creates
   it and the slide runs. The port's resource layer always succeeds, so without
   this the paper exists from load, `101(109)` is a find-no-op, and the card
   loses its paper (5 drawn objects instead of the device's 6). uid 0 disables.
   The refusal is one-shot by construction: the create that fails is torn down
   through the same FUN_1008_56c2 path the device uses, and the second attempt
   (any later one) succeeds. */
void              jg_runtime_refuse_create_once(jg_runtime *rt, uint16_t res_index);

/* Create (or fetch) the object whose handle is `handle` (a resource index) and
   bind the sprite/script resource `res_index` of type `res_type` to it. This
   is the primitive tags 0x02/0x05 use (with res_index == handle, type 15) and
   what tests use to attach an arbitrary resource. Returns NULL when the table
   is full. */
jg_object         *jg_runtime_object_create(jg_runtime *rt, uint16_t handle,
                                            uint16_t res_index,
                                            int16_t res_type);

/* Same, plus the **group key** (`obj+0x38`, the draw/z-order domain). The
   original's create routine takes it as a parameter: `S_009` pushes its third
   argument to JUNGS01 `1000:110c8`, whose prologue is `mov cx,[bp+4]` /
   `mov [di+0x38],cx` before the sorted insert (`1000:1122-1162`), and
   `FUN_1008_5e9a` supplies `resolve(payload[+0x0C])` (`1008:5f13` -> `5f4a`).
   That word is the *container uid* of the object's first frame, not a small
   index: res109 (the BUG Drop card paper) has `+0x0C = 0xFC17`, which the uid
   rule maps to `0x7148` = **29000**, exactly the group the device's ctx list
   shows for it; res2777 maps to 29001 and res1047 to 10. The table is kept
   sorted by key, as the original's insert does.
   `jg_runtime_object_create` above passes key 0 (tests and synthesised
   objects). */
jg_object         *jg_runtime_object_create_keyed(jg_runtime *rt, uint16_t handle,
                                                  uint16_t res_index,
                                                  int16_t res_type,
                                                  uint16_t group);

/* S_039: install a type-13 behaviour payload (the bytes the container holds,
   S_039's copy is private) on `obj` and run its first record. This is what
   tag 0x05 does once it has resolved the behaviour uid; exposed for embedders
   that resolve payloads themselves. */
void              jg_runtime_behaviour_bind(jg_runtime *rt, jg_object *obj,
                                            const uint8_t *data, size_t len);

jg_object         *jg_runtime_arm_timers(jg_runtime *rt, uint16_t uid,
                                          uint16_t interval_a, uint16_t interval_b,
                                          uint32_t now_ms);

/* Keyboard state (builtin 47 = iskeydown reads this). vk is the game's key
   code (whatever the scripts pass); stored masked to 8 bits. */
void              jg_runtime_set_key(jg_runtime *rt, uint16_t vk, bool pressed);
bool              jg_runtime_key_down(const jg_runtime *rt, uint16_t vk);

/* Action-key chords (builtin 107, JUNGLE.EXE FUN_1008_5066): the 12-byte
   record at DS:0x3C + slot*12 holds six u16 VK codes, two slots (players).
   The builtin writes one word per call through a field number; the field ->
   word map is 3->0, 5->1, 7->2, 6->3, 1->4, 2->5 (field 4 is unused), which
   is the +0/+2/+4/+6/+8/+10 record order. Nothing consumes the table yet:
   FUN_1008_4fde (the pass that expands a chord into the 256 x 4-byte key-state
   table at DS:0x40BA) and the FUN_1008_4e6e key poller behind it are not
   ported. jg_runtime_chord_word() returns 0 for a slot/word outside the
   table. */
#define JG_CHORD_SLOTS 2u
#define JG_CHORD_WORDS 6u

/* --- P3 key-action layer (JUNGLE.EXE 1008:4fde / 4e6e / 4efc / 3fe4) ----
   DS:0x40BA holds 256 stride-4 entries {action, latch, state} keyed by VK,
   derived from the builtin-107 chord at DS:0x3C + slot*12. The chord's six
   {vk,state} pairs only have their *vk* byte remapped (107 writes that byte
   alone); the state bytes are the fixed codes in the shipped image:
   0x10/0x20/0x80/0x40 = the four direction keys (record order = script field
   order 3,5,7,6) and 0x01/0x02 = the two buttons. `FUN_1008_4e6e` folds a
   direction key's bit into DS:0x48D1[action] and decodes the mask through the
   shipped 16-byte table DS:0x54 into an 8-way direction code:
   bits 1/2/4/8 -> 3/5/7/6 (single), 9/10/11/12 (diagonals), 0x88 = suppress.
   `FUN_1008_3fe4` then feeds the per-player block (DS:0x44BA + player*0x200:
   history at +0, current code at +2, held buttons at +4, change-script at
   +6) and posts an event to the change script with the player and code. */
#define JG_INPUT_ACTIONS 256u
#define JG_INPUT_PLAYERS 2u
#define JG_INPUT_SETTLE  8u

void     jg_runtime_input_bind(jg_runtime *rt, uint8_t handler, uint8_t action);
int      jg_runtime_input_key_down(jg_runtime *rt, uint16_t vk);
int      jg_runtime_input_key_up(jg_runtime *rt, uint16_t vk);
/* Service the 200-unit release-settle timers (FUN_1008_4fae). */
void     jg_runtime_input_tick(jg_runtime *rt, uint32_t now_ms);
/* DS:0x5A5D: input and frame logic off (the pause/ESC handler flips it). */
void     jg_runtime_input_set_disabled(jg_runtime *rt, bool disabled);
/* Per-player change script (DS:0x44BA+p*0x200 + 6, handle; 0 = none). */
void     jg_runtime_input_set_script(jg_runtime *rt, unsigned player,
                                     uint16_t script);
/* DS:0x48CB[action+1] = player (FUN_1008_488e). */
void     jg_runtime_input_set_owner(jg_runtime *rt, uint8_t action_plus_1,
                                    uint8_t player);
/* Current direction code / held-button mask / rolling history of a player. */
uint16_t jg_runtime_input_state(const jg_runtime *rt, unsigned player);
uint16_t jg_runtime_input_buttons(const jg_runtime *rt, unsigned player);
uint16_t jg_runtime_input_history(const jg_runtime *rt, unsigned player);

uint16_t          jg_runtime_chord_word(const jg_runtime *rt, unsigned slot,
                                        unsigned word);

/* Per-player input device (builtin 137, JUNGLE.EXE 1008:1a3a ->
   FUN_1008_488e(mode, player)). The original keeps two 0x200-byte device
   slots at DS:0x44BA + player*0x200: the device kind byte at +0x1FB (values
   1/2/5 dispatch to the per-kind binder 3d06/4fde/73fe) and the action-base
   byte at +0x1FF, which indexes the DS:0x48CB kind -> player map (the engine's
   input_owner table) and names the action the binder installs: `base - kind`.
   137 writes that map on every call, and on attach it additionally releases
   the *other* player's binding through its kind's binder. Nothing polls the
   device yet: the joySetCapture/GetKeyState backend belongs to the platform
   reader. */
typedef struct { uint8_t type; uint8_t status; uint8_t base; } jg_input_device;

/* Device kinds as 488e dispatches them (the +0x1FB byte). The original reads
   the kind from the WIN.INI profile (InputMethod1/InputMethod2); until that
   path exists every attach is a keyboard attach (deliberate stub: no shipped
   site attaches anything else), and the keyboard kind is 2 because 4fde is the
   key-action binder 488e calls for it. Kinds 1 and 5 are the joystick binders
   3d06/73fe, which are not modelled. */
#define JG_INPUT_KIND_JOY1     1u
#define JG_INPUT_KIND_KEYBOARD 2u
#define JG_INPUT_KIND_JOY5     5u
#define JG_INPUT_TYPE_KEYBOARD JG_INPUT_KIND_KEYBOARD
#define JG_INPUT_SLOTS 2u

/* Device of player 0/1; a player outside 0..1 yields {0, 0}. */
jg_input_device   jg_runtime_input_device(const jg_runtime *rt, unsigned player);

/* Write the device slot the original keeps at DS:0x44BA + player*0x200. The
   engine has no device-open path (the original fills the slot from the WIN.INI
   InputMethod1/InputMethod2 profile, a path that is not ported; builtin 120 is
   an unrelated window scroll), so the platform seam and the tests set
   `kind`/`base` here. */
void              jg_runtime_input_set_device(jg_runtime *rt, unsigned player,
                                              uint8_t kind, uint8_t base);

/* Mouse-over handler (builtin 111, JUNGLE.EXE FUN_1008_3604). The builtin
   registers a type-14 command stream (a handle; 0 detaches) and returns the
   previously registered one. Nothing is drawn: registration only turns mouse
   motion into enter/leave notifications for that stream. DS:0x1518 holds the
   registration as a uid (handle - 0x7531), DS:0x151A the object last reported
   under the pointer; the engine stores both as handles, which is what
   id2handle reconstructs from the uid. */

/* Report the pointer position in playfield coordinates -- the platform
   layer's mouse-motion seam (JUNGLE.EXE FUN_1008_30ae). Once a handler is
   registered this hit-tests the scene and queues an enter/leave notification
   whenever the object under the pointer changes. The original first applies
   the client->playfield transform FUN_1008_26e2 (pan + integer zoom); with the
   player's 1:1 frame buffer there is no pan or zoom, so the transform is the
   identity. */
void              jg_runtime_set_mouse(jg_runtime *rt, int16_t x, int16_t y);

/* Last pointer position reported through jg_runtime_set_mouse. */
int16_t           jg_runtime_mouse_x(const jg_runtime *rt);
int16_t           jg_runtime_mouse_y(const jg_runtime *rt);

/* Registered mouse-over handler (handle; 0 = none) / object handle last
   reported under the pointer (0 = none). */
uint16_t          jg_runtime_cursor_script(const jg_runtime *rt);
uint16_t          jg_runtime_cursor_hover(const jg_runtime *rt);

/* Drain the queued mouse-over notifications (JUNGLE.EXE FUN_1008_35de, run
   once per main-loop iteration). Each record parks its object handle in uid
   0x13FE and its flag (1 = enter, 0 = leave) in uid 0x13FF -- the argument
   slots FUN_1008_c63e writes -- and then runs the target type-14 stream.
   Returns the number of records drained. This is now the same drain as
   jg_runtime_event_dispatch (hover and tag-0x1E events share one queue). */
size_t            jg_runtime_cursor_dispatch(jg_runtime *rt);

/* Deferred script events (tag 0x1E, JUNGLE.EXE FUN_1008_ea92 / FUN_1008_35de,
   queue at DS:0x5771 with a 40-record cap in DS:0x40B2). Every word of the
   record is uid-space: the poster resolves each through the variable store,
   turns the target handle back into its handler uid and queues the record.
   The drain resolves the handler uid back to a resource index, parks the two
   argument values in frame slots 0x13FE/0x13FF (the FUN_1008_c63e argument
   slots) and runs the target type-14 stream through ops.call_script. The
   original raises fatal error 0x70 when the queue is full; the engine drops
   the 41st record instead. */
void              jg_runtime_post_event(jg_runtime *rt, uint16_t target_word,
                                        uint16_t arg1_word,
                                        uint16_t arg2_word);

/* Run every queued event, including the ones posted while draining (the
   original iterates the live count and clears it afterwards). Targets that
   resolve to no script are skipped. Returns the number of events dispatched. */
size_t            jg_runtime_event_dispatch(jg_runtime *rt);

/* ---- tag 0x04 click regions (DS:0x55D9, FUN_1008_2dc0 / 0x27e0) ------

   Tag 0x04 has two halves, both decoded from JUNGLE.EXE on 2026-12-12:

     uid_a == 0  register/refresh a rectangle. The four words at +6/+8/+0A/+0C
                 are coordinates encoded the usual way (word = coord - 0x7531,
                 i.e. read through the uid resolver), and +4 names the click
                 script. Entries are matched by rectangle and reused.
     uid_a != 0  an object's click state: byte +0x10 marks it not clickable,
                 +0x0F marks it clickable again, otherwise +4 becomes its click
                 script (raw uid word).
     byte +0x0E != 0 (control): +0x0F disables and +0x10 re-enables every
                 region and object; with neither, +4 replaces every region's
                 script, and +4 == 0 drops the whole table.

   The click scan walks the table from the end and takes the first enabled
   region containing the point. */
#define JG_MAX_HOT_GROUPS 32
/* The original stores this state in the loaded type-15 payloads, so it is
   unbounded there; the engine keeps a side table capped at 128, which covers
   the largest shipped set (JUNGMAIN names 45 handles) with room to spare. A
   record past the cap is ignored, like the hot-group table's cap. */
#define JG_MAX_CLICK_SLOTS 128
#define JG_MOUSE_LEFT     1u   /* GetKeyState key 1 */
#define JG_MOUSE_RIGHT    2u   /* GetKeyState key 2 (VK 2) */

typedef struct {
    int16_t  rect[4];    /* left, top, right, bottom (screen coords) */
    uint16_t script;     /* click script uid word (0 = none) */
    bool     disabled;   /* entry+0x0A: 1 = not clickable */
} jg_hot_group;

/* One type-15 resource's click slot: the payload word +0 the tag-0x04 object
   branch writes and the payload byte +0x0E it clears, kept by handle because
   the record names a resource and the original writes the *loaded payload* --
   no object needs to exist. state: -1 = unset (follows the global disable),
   0 = clickable without a script, 1 = not clickable. */
typedef struct {
    uint16_t handle;
    uint16_t script;     /* payload +0: click script uid word (0 = none) */
    int8_t   state;      /* payload +0x0E */
} jg_click_slot;

/* The registered click regions, in registration order. */
const jg_hot_group *jg_runtime_hot_groups(const jg_runtime *rt, size_t *count);

/* The click script uid registered for `handle`, or 0. Also reports the
   payload +0x0E state through *disabled when non-NULL. */
uint16_t jg_runtime_click_script(const jg_runtime *rt, uint16_t handle,
                                 bool *disabled);

/* A mouse button went down/up at a screen point (FUN_1008_2b04 / 2d2a).
   Button down hit-tests the point and posts the click event
   ea92(object click script, object uid, 0) -- the object's own script when it
   has one and is clickable, otherwise the first enabled region containing the
   point (whose event carries argument 0 = 0, as the original discards the
   object in that case). Button up clears capture; drags are not modelled.
   Returns the number of events posted (0 or 1). */
size_t            jg_runtime_mouse_button(jg_runtime *rt, int16_t x, int16_t y,
                                          uint8_t button, bool down);

/* jg_expr_env callbacks (ctx is the jg_runtime*). */
int32_t jg_runtime_var_read_cb(void *ctx, uint16_t uid);
void    jg_runtime_var_write_cb(void *ctx, uint16_t uid, int32_t val);

/* DS-global access by 16-bit address. */
void    jg_runtime_global_set(jg_runtime *rt, uint16_t addr, int32_t val);
int32_t jg_runtime_global_get(const jg_runtime *rt, uint16_t addr);

/* The expression environment bound to this runtime (valid for rt's lifetime). */
const jg_expr_env *jg_runtime_env(jg_runtime *rt);

/* Execute one type-14 resource from offset 0. Stops at END (0x2C) or the
   end-of-block marker (0x00). On success the last 0x59 result (the script's
   return value, DS:0x40AE) is written to *retval when non-NULL. */
jg_status jg_script_exec(jg_runtime *rt, const uint8_t *buf, size_t len,
                         int32_t *retval, jg_error *e);

#endif
