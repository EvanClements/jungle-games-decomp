#include "jungle/runtime.h"
#include "jungle/stream.h"
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GLOBAL_VARS  0x13FEu    /* uid 0x0000 .. 0x13FD (globals) */
#define LOCAL_RANGE  0x1A1u     /* 0x13FE..0x159E inclusive = 417 words */
#define MAX_FRAMES   30u        /* engine nesting cap (error 0x6A) */
#define LOCALS_CAP   (LOCAL_RANGE * (MAX_FRAMES + 1))
#define GLOBAL_COUNT 0x10000u   /* one int32 per DS word address */
#define MAX_STEPS    1000000u
#define MAX_OBJECTS  256u
#define MAX_TIMERS   20u
#define EVENT_COUNT  256u

struct jg_runtime {
    int32_t       *vars;      /* GLOBAL_VARS entries, uid-indexed */
    int32_t        locals[LOCALS_CAP];
    int32_t        fp;        /* index of local uid 0x159E's word */
    int32_t       *globals;   /* GLOBAL_COUNT entries, address-indexed */
    uint32_t       rng;
    uint32_t       now;
    uint32_t       pause_base;  /* now at the moment the clock was paused */
    bool           paused;
    jg_runtime_ops ops;
    jg_expr_env    env;
    jg_object      objects[MAX_OBJECTS];
    size_t         object_count;
    jg_timer       timers[MAX_TIMERS];
    size_t         timer_count;
    jg_event_slot  events[EVENT_COUNT];
    uint8_t        keys[256];
};

static uint16_t rd16(const uint8_t *b, size_t p) {
    return (uint16_t)(b[p] | (uint16_t)(b[p + 1] << 8));
}
static int16_t rds16(const uint8_t *b, size_t p) {
    return (int16_t)rd16(b, p);
}

/* ---- variable store -------------------------------------------------- */

int32_t jg_runtime_var_read_cb(void *ctx, uint16_t uid) {
    jg_runtime *rt = ctx;
    if (uid >= 0x159F) return (int16_t)(uid + 0x7531); /* handle, 16-bit wrap */
    if (uid >= 0x13FE) return rt->locals[rt->fp + (0x159E - uid)];
    return rt->vars[uid];
}

void jg_runtime_var_write_cb(void *ctx, uint16_t uid, int32_t val) {
    jg_runtime *rt = ctx;
    if (uid >= 0x159F) return;                          /* handles are read-only */
    if (uid >= 0x13FE) {
        rt->locals[rt->fp + (0x159E - uid)] = (int16_t)val;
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

/* ---- object table ---------------------------------------------------- */

static jg_object *object_by_handle(jg_runtime *rt, uint16_t handle);

jg_object *jg_runtime_object_create(jg_runtime *rt, uint16_t handle,
                                        uint16_t res_index, int16_t res_type) {
    jg_object *o = object_by_handle(rt, handle);
    if (!o) {
        if (rt->object_count >= MAX_OBJECTS) return NULL;
        o = &rt->objects[rt->object_count++];
        memset(o, 0, sizeof *o);
    }
    o->uid = (uint16_t)(handle - 0x7531);   /* script-visible uid literal */
    o->handle = handle;
    o->res1 = res_index;
    o->res1_type = res_type;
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
static jg_object *object_find_or_create_behavior(jg_runtime *rt,
                                                 uint16_t handle) {
    jg_object *o = object_by_handle(rt, handle);
    if (o) return o;
    /* The handle is the type-15 resource index; binding that resource lets
       resolve_sprite walk its frame list. */
    return jg_runtime_object_create(rt, handle, handle, 15);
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
   jg_runtime_var_get implements exactly that. */
static uint16_t resolve_word(jg_runtime *rt, uint16_t word) {
    return (uint16_t)jg_runtime_var_get(rt, word);
}

static jg_object *object_by_arg(jg_runtime *rt, uint16_t word) {
    return object_by_handle(rt, resolve_word(rt, word));
}

/* Tag 0x02 / 0x05 creation: resolve the word, ask the container for the
   resource type, and only type 15 has a real create case (the type-1 slot in
   the dispatcher is leftover DOS-stub code). The handle is the resource
   index, so the object binds to that resource directly. */
static jg_object *object_create_from_word(jg_runtime *rt, uint16_t word) {
    int16_t type = rt->ops.res_type ? rt->ops.res_type(rt->ops.ctx, word) : -1;
    uint16_t handle = resolve_word(rt, word);
    if (type != 15) return NULL;
    return jg_runtime_object_create(rt, handle, handle, 15);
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

size_t jg_runtime_timer_count(const jg_runtime *rt) { return rt->timer_count; }
const jg_timer *jg_runtime_timers(const jg_runtime *rt) { return rt->timers; }
const jg_event_slot *jg_runtime_events(const jg_runtime *rt) { return rt->events; }
void jg_runtime_set_time(jg_runtime *rt, uint32_t now_ms) { rt->now = now_ms; }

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

static int32_t call_script_cb(void *ctx, uint16_t fn, const int32_t *args,
                              uint16_t argc, uint16_t frame_size) {
    jg_runtime *rt = ctx;
    if (frame_size > LOCAL_RANGE || rt->fp - (int32_t)frame_size < 0)
        return 0;

    rt->fp -= (int32_t)frame_size;
    for (uint16_t k = 0; k < argc && k < frame_size; k++)
        rt->locals[rt->fp + k] = args[k];   /* args -> uids 0x159E, 0x159D, ... */

    jg_runtime_global_set(rt, 0x40AE, 0);   /* zero the return register */
    if (rt->ops.call_script)
        rt->ops.call_script(rt->ops.ctx, fn, args, argc);
    int32_t result = jg_runtime_global_get(rt, 0x40AE);

    rt->fp += (int32_t)frame_size;
    return result;
}

/* ---- globals --------------------------------------------------------- */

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
   cos/sin as fixed-point * 10000 (so 1.0 == 10000). Verified against the
   COSINE/SINE wrappers: they subtract 900 (90 deg) and normalize against
   3600 before a table/FPU lookup; the cosine table at seg1 0x7C10 stores
   32-bit values around +-10000. */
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

static int32_t builtin_cb(void *ctx, uint16_t fn, const int32_t *args,
                          uint16_t argc) {
    jg_runtime *rt = ctx;
    int32_t out = 0;
    if (rt->ops.builtin && rt->ops.builtin(rt->ops.ctx, fn, args, argc, &out))
        return out;

    switch (fn) {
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
    case 91: {                       /* S_067/S_069: create a type-15 behavior
                                         object from a variadic param block. */
        if (argc < 2) return 0;
        jg_object *o = object_find_or_create_behavior(rt, (uint16_t)args[0]);
        if (!o) return 0;
        uint16_t type = (uint16_t)args[1];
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
        } else if (type == 1) {
            /* Type 1: timed frame animation from a to b. Relative (90) runs
               |b-a|+1 frames; absolute (91) leaves the frame count 0 (done),
               matching FUN_1000_54b8/0x35cc. Interval is var[bparam[2]]. */
            o->behavior_frames = 0;
            o->frame = 0;
            if (fn == 90 && argc > 3) {
                int32_t a = args[2], b = args[3];
                int32_t span = (a > b) ? (a - b) : (b - a);
                o->behavior_frames = (uint16_t)(span + 1);
            }
            store_bparams(o, fn, args, argc);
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
        jg_object *o = object_find_or_create_behavior(rt, handle);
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
        }
        return o ? 1 : 0;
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
    rt->fp = LOCAL_RANGE * MAX_FRAMES;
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
    free(rt->vars);
    free(rt->globals);
    free(rt);
}

const jg_expr_env *jg_runtime_env(jg_runtime *rt) { return &rt->env; }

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
                o->behaviour_res = resolve_word(rt, rd16(buf, pos + 4));
                o->flags = buf[pos + 6];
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
                }
            }
            if (rt->ops.effect)
                rt->ops.effect(rt->ops.ctx, tag, buf + pos, 4);
            pos += 4;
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
            jg_runtime_set_timer(rt, idx, val, delay, buf[pos + 11]);
            pos += 12;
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
