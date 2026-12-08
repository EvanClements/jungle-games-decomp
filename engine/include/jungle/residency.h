#ifndef JG_RESIDENCY_H
#define JG_RESIDENCY_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The sprite-residency ledger: stage 1 of the original's 16-bit arena model.

   Why it exists. `findings/create_gate.md` decompiled the create chain down to
   the only thing that can fail: the sprite load. `FUN_1000_606e` resolves a
   frame through the object's own 20-entry cache (`1000:5f14`/`5ea2`/`6054`) and
   otherwise through the app's load hook (`ctx+0x14` = `FUN_1008_69e4`), a
   refcounted load/release around `RESLOADRESOURCE` (JUNGR01 `1000:10e6`). That
   function can only return 0 from `WINMALLOC`, `MMIOSEEK` or a decoder, so the
   *observable* "the Bug Drop card does not exist at load" is a memory (or I/O)
   failure -- see `findings/bugdrop_intro_timeline.md` §12, where suppressing
   the load-time create moves the port from 59.0 % to 93.0 % on the intro's
   pre-roll and from 67.3 % to 94.8 % against the settled card.

   What this module is. The ledger counts what the game would be holding: one
   entry per loaded resource (`FUN_1008_666a`'s slot, refcount at slot+4), with
   the two sizes the original allocates -- `raw`, the container bytes
   `RESLOADRESOURCE` asks `WINMALLOC` for first, and `px`, the expanded
   type-1 bitmap (`stride * rows`) the decoder hands back after freeing the raw
   block. `budget` is the arena. **Stage 1 runs with an unlimited arena
   (`budget == 0`), so nothing is ever refused and shipped behaviour is
   bit-identical**; the point of the stage is that the numbers are right before
   anything is allowed to depend on them. A refusal is exactly the original's
   `WINMALLOC` returning 0, and the caller (`jg_runtime_frame_acquire`) fails
   the create when it sees one.

   Deliberately not modelled yet: the type-15 payload and type-13 behaviour
   copies (`FUN_1008_6978`, `S_039`), audio (type 7) and the type-4 cache.
   They are small next to a 178 kB page (the card's paper is 454x393 =
   178,422 px), and adding them is a second accounting pass, not a redesign. */

/* One slot, mirroring `FUN_1008_666a`'s 8-byte per-resource record. 256 covers
   every shipped container's concurrently-resident set with room to spare; a
   ledger that fills up refuses the load rather than silently under-counting. */
#define JG_RESIDENCY_SLOTS 256u

typedef struct {
    uint16_t res;    /* container index of the resident resource */
    uint16_t refs;   /* reference count (slot+4 in the original) */
    uint32_t raw;    /* container bytes held while decoding */
    uint32_t px;     /* expanded bitmap bytes held afterwards */
} jg_res_entry;

typedef struct {
    jg_res_entry slot[JG_RESIDENCY_SLOTS];
    size_t   count;
    /* Arena size in pixels+raw bytes; 0 = unlimited (stage 1). */
    uint64_t budget;
    /* Live totals and their high-water marks. `peak_*` is what "how much did
       the scenario hold at once" means; the sum is over refs > 0. */
    uint64_t live_raw, live_px;
    uint64_t peak_raw, peak_px;
    /* Counters, for the harness and for spotting a model that drifted:
       loads = first-reference loads, hits = acquires on a resident entry,
       releases = last-reference frees, evictions = cache-tail releases the
       runtime asked for, refused = loads the arena rejected. */
    uint64_t loads, hits, releases, evictions, refused;
} jg_residency;

void jg_residency_init(jg_residency *r);

/* Set the arena. 0 = unlimited. Takes effect for the next acquire. */
void jg_residency_set_budget(jg_residency *r, uint64_t budget);

/* The load hook (`FUN_1008_69e4` with flag 0): take a reference on `res`,
   loading it for `raw`/`px` bytes if this is the first. Returns false when the
   arena (or the slot table) cannot hold it -- the caller then treats the load
   as failed, exactly as `WINMALLOC` returning 0 does. `loaded` (optional) is
   set when this call was the one that read the resource in. */
bool jg_residency_acquire(jg_residency *r, uint16_t res, uint32_t raw,
                          uint32_t px, bool *loaded);

/* The release branch (`FUN_1008_69e4` with flag 1): drop a reference; the last
   one frees the bytes. Releasing a resource that is not resident is ignored
   (the original's slot would already be at 0). */
void jg_residency_release(jg_residency *r, uint16_t res);

/* Note that a release came from a frame-cache eviction (1000:6054) rather than
   an object teardown; the counting is identical, only the counter differs. */
void jg_residency_note_eviction(jg_residency *r);

/* References currently held on `res` (0 = not resident). */
uint32_t jg_residency_refs(const jg_residency *r, uint16_t res);

/* Number of resident resources. */
size_t jg_residency_live(const jg_residency *r);

#endif
