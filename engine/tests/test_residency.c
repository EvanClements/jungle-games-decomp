#include "jungle/residency.h"
#include "jungle/runtime.h"
#include "test_util.h"
#include <string.h>

/* The sprite-residency ledger and the object frame cache that feeds it.

   Stage 1 of the 16-bit arena model (findings/create_gate.md): the numbers have
   to be right before anything may depend on them, so the shipped engine runs
   with budget == 0 (unlimited) and the ledger is pure bookkeeping. The two
   things worth pinning here are the arithmetic (refs, live totals, peaks,
   refusal) and the cache's shape (1000:5f14/5ea2/6054: MRU promotion, insert
   at the front, tail eviction through the release hook). */

/* ---- a fake load hook that records what the runtime asks for ---- */
typedef struct {
    jg_residency led;
    uint16_t acq_uid[8], rel_uid[8];
    int acq_n, rel_n;
    bool refuse;
} fake_hook;

static bool fake_acquire(void *ctx, uint16_t uid) {
    fake_hook *f = ctx;
    if (f->refuse) return false;
    if (f->acq_n < 8) f->acq_uid[f->acq_n++] = uid;
    return jg_residency_acquire(&f->led, uid, 100, 1000, NULL);
}

static void fake_release(void *ctx, uint16_t uid, bool evicted) {
    fake_hook *f = ctx;
    (void)evicted;
    if (f->rel_n < 8) f->rel_uid[f->rel_n++] = uid;
    jg_residency_release(&f->led, uid);
}

/* ---- 1. ledger arithmetic ---- */
static int test_ledger(void) {
    jg_residency r;
    jg_residency_init(&r);
    CHECK(r.budget == 0);                    /* unlimited by default */
    CHECK(jg_residency_live(&r) == 0);

    bool loaded = false;
    CHECK(jg_residency_acquire(&r, 7, 100, 1000, &loaded));
    CHECK(loaded);                           /* first reference loads */
    CHECK(jg_residency_refs(&r, 7) == 1);
    CHECK(r.live_px == 1000 && r.live_raw == 100);

    /* A second reference is a hit, not a second load. */
    CHECK(jg_residency_acquire(&r, 7, 100, 1000, &loaded));
    CHECK(!loaded);
    CHECK(jg_residency_refs(&r, 7) == 2);
    CHECK(r.live_px == 1000);                /* counted once */
    CHECK(r.loads == 1 && r.hits == 1);

    /* A bigger second resource moves the peak, the live total follows. */
    CHECK(jg_residency_acquire(&r, 9, 5000, 200000, NULL));
    CHECK(r.live_px == 201000 && r.live_raw == 5100);
    CHECK(r.peak_px == 201000);

    /* Releasing one reference of two frees nothing; the last one frees all. */
    jg_residency_release(&r, 7);
    CHECK(r.live_px == 201000);
    jg_residency_release(&r, 7);
    CHECK(r.live_px == 200000 && r.live_raw == 5000);
    CHECK(r.releases == 1);
    jg_residency_release(&r, 9);
    CHECK(r.live_px == 0 && jg_residency_live(&r) == 0);
    CHECK(r.peak_px == 201000);              /* peak is a high-water mark */

    /* Releasing something that is not resident is a no-op, not a fault. */
    jg_residency_release(&r, 1234);
    CHECK(r.live_px == 0);

    /* The release of the evicted tail is counted separately. */
    jg_residency_note_eviction(&r);
    CHECK(r.evictions == 1);

    /* The slot table is a hard limit: a ledger that fills refuses rather than
       under-counting. */
    jg_residency t;
    jg_residency_init(&t);
    for (unsigned i = 0; i < JG_RESIDENCY_SLOTS; i++)
        CHECK(jg_residency_acquire(&t, (uint16_t)i, 0, 1, NULL));
    CHECK(!jg_residency_acquire(&t, 0x7FFF, 0, 1, NULL));
    CHECK(t.refused == 1);
    CHECK(jg_residency_live(&t) == JG_RESIDENCY_SLOTS);
    return 0;
}

/* ---- 2. the arena can refuse (stage 2's seam, exercised now) ---- */
static int test_budget(void) {
    jg_residency r;
    jg_residency_init(&r);
    jg_residency_set_budget(&r, 150);

    bool loaded = false;
    CHECK(jg_residency_acquire(&r, 1, 0, 100, &loaded));
    CHECK(loaded);
    /* 100 + 100 > 150: refused, and nothing was half-counted. */
    CHECK(!jg_residency_acquire(&r, 2, 0, 100, &loaded));
    CHECK(!loaded);
    CHECK(r.refused == 1);
    CHECK(r.live_px == 100 && jg_residency_live(&r) == 1);
    /* Re-acquiring a resident resource is always fine: no new bytes. */
    CHECK(jg_residency_acquire(&r, 1, 0, 100, NULL));
    CHECK(jg_residency_refs(&r, 1) == 2);

    /* An unlimited arena (the shipped stage-1 default) never refuses. */
    jg_residency_set_budget(&r, 0);
    CHECK(jg_residency_acquire(&r, 2, 0, 100, NULL));
    CHECK(r.refused == 1 && jg_residency_live(&r) == 2);
    return 0;
}

/* ---- 3. the object cache (1000:5f14 / 5ea2 / 6054) ---- */
static jg_runtime *make_runtime(fake_hook *f) {
    static jg_runtime_ops ops;               /* the runtime keeps the pointer */
    memset(&ops, 0, sizeof ops);
    ops.sprite_acquire = fake_acquire;
    ops.sprite_release = fake_release;
    ops.ctx = f;
    return jg_runtime_create(&ops);
}

static int test_frame_cache(void) {
    fake_hook f;
    memset(&f, 0, sizeof f);
    jg_residency_init(&f.led);
    jg_runtime *rt = make_runtime(&f);
    CHECK(rt != NULL);
    jg_object *o = jg_runtime_objects_mut(rt);   /* the table is preallocated */
    memset(o, 0, sizeof *o);

    /* A miss loads once; a repeat hit costs nothing. */
    CHECK(jg_runtime_frame_acquire(rt, o, 0x8B3D));
    CHECK(o->frame_cache_n == 1 && o->frame_cache[0] == 0x8B3D);
    CHECK(jg_residency_refs(&f.led, 0x8B3D) == 1);
    CHECK(jg_runtime_frame_acquire(rt, o, 0x8B3D));
    CHECK(f.acq_n == 1);                     /* no second load */
    CHECK(jg_residency_refs(&f.led, 0x8B3D) == 1);

    /* A hit on a non-head entry is promoted to the front (5f14). */
    CHECK(jg_runtime_frame_acquire(rt, o, 0x1111));
    CHECK(o->frame_cache[0] == 0x1111 && o->frame_cache[1] == 0x8B3D);
    CHECK(jg_runtime_frame_acquire(rt, o, 0x8B3D));
    CHECK(o->frame_cache[0] == 0x8B3D && o->frame_cache[1] == 0x1111);
    CHECK(f.acq_n == 2);

    /* The 21st distinct uid evicts the tail and releases it (5ea2 + 6054). */
    for (uint16_t i = 0; i < JG_FRAME_CACHE; i++)
        CHECK(jg_runtime_frame_acquire(rt, o, (uint16_t)(0x2000 + i)));
    CHECK(o->frame_cache_n == JG_FRAME_CACHE);
    CHECK(o->frame_cache[0] == 0x2000 + JG_FRAME_CACHE - 1);   /* newest first */
    /* Both earlier uids fell off the tail: 0x1111 first (it was last). */
    CHECK(f.rel_n == 2);
    CHECK(o->frame_cache[JG_FRAME_CACHE - 1] == 0x2000);
    CHECK(jg_residency_refs(&f.led, 0x8B3D) == 0);
    CHECK(jg_residency_refs(&f.led, 0x1111) == 0);
    CHECK(f.led.evictions == 0);             /* the scene labels them, not the cache */
    CHECK(jg_residency_live(&f.led) == JG_FRAME_CACHE);

    /* Destroying the object drops every reference it held. */
    jg_runtime_frame_release_all(rt, o);
    CHECK(o->frame_cache_n == 0);
    CHECK(jg_residency_live(&f.led) == 0);

    /* A refusing hook fails the acquire and leaves the cache untouched -- the
       signal 1000:1278 turns into a failed create. */
    f.refuse = true;
    int before = f.acq_n;
    CHECK(!jg_runtime_frame_acquire(rt, o, 0x4242));
    CHECK(o->frame_cache_n == 0 && f.acq_n == before);
    f.refuse = false;

    /* A NULL hook (tests, tools without a scene) tracks nothing and refuses
       nothing. */
    jg_runtime_ops none;
    memset(&none, 0, sizeof none);
    jg_runtime *bare = jg_runtime_create(&none);
    CHECK(bare != NULL);
    jg_object *b = jg_runtime_objects_mut(bare);
    memset(b, 0, sizeof *b);
    CHECK(jg_runtime_frame_acquire(bare, b, 0x8B3D));
    CHECK(b->frame_cache_n == 1);
    jg_runtime_destroy(bare);

    jg_runtime_destroy(rt);
    return 0;
}

int main(void) {
    if (test_ledger()) return 1;
    if (test_budget()) return 1;
    if (test_frame_cache()) return 1;
    return 0;
}
