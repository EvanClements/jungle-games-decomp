# The sprite-residency ledger — stage 1 of the 16-bit arena model

Decision (2026-12-08): the Bug Drop card's load-time absence is a *resource-load*
failure (`findings/create_gate.md`), and the port reproduces it by modelling the
arena the original's `WINMALLOC` draws from rather than by an arbitrary rule.
Stage 1, landed here, is the accounting: it counts exactly what the game holds
and **changes no behaviour** — an unlimited arena (`budget == 0`) means nothing
is ever refused.

## 1. What is modelled

`engine/include/jungle/residency.h` and `engine/src/res/residency.c`:

| original | port |
|---|---|
| `FUN_1008_666a`'s 8-byte slot `{far, refs}` | one `jg_res_entry {res, refs, raw, px}` |
| `FUN_1008_69e4(0, uid)` — load / take another reference | `jg_residency_acquire` |
| `FUN_1008_69e4(1, uid)` — release at zero | `jg_residency_release` |
| `WINMALLOC(size)` returning 0 | `acquire` returning false (`budget`, stage 2) |
| `1000:5f14` / `5ea2` / `6054` — the object's 20-entry MRU frame cache | `jg_object.frame_cache[20]` + `jg_runtime_frame_acquire` |
| `1000:1278` — the create resolves the first frame | `object_acquire_first_frame` (tag 0x02 and builtin 101) |
| `RESLOADRESOURCE`'s first `WINMALLOC` (the container bytes) | `raw` |
| the type-1 expander's output (what stays resident) | `px = stride * rows` |

The tag-0x06 **backdrop** is in the ledger too: it is one `WINMALLOC` of a whole
page (up to 480,000 px) and it is the largest thing a scene holds, so an arena
model without it is meaningless.

Deliberately not counted yet: type-15 payloads and type-13 behaviour copies
(`FUN_1008_6978`, `S_039` — a few kB each), audio (type 7), the type-4 cache,
and the script/stream buffers.

## 2. What the create actually loads (the `5fdc` walk)

The first cut of this section loaded each object's *first* frame, which
under-counted the arena by an order of magnitude. `1008:5fdc` is a walk of the
whole frame list (`payload+2` = count, `+0x14` = words), and its `+0x10` flag
picks two very different behaviours:

| `payload+0x10` | what happens for every word |
|---|---|
| non-zero ("strict") | types 1/0x10/10 are stored in the frame array as a uid with **no segment** -- deferred; `1000:1278` loads only the first |
| zero (shipped default) | every word goes through `FUN_1008_669c`, which **loads** it: type 1 `59d2`, type 10 `5a66`, type 13 `5bb2`, type 7 `621e`, type 4 `5cf6`, type 8 `5da4` |

So a scene's load chain is supposed to pull in *hundreds* of sprites, not one
per object. The port now does that (skipping the loaders it does not model:
13/7/4/8) and the numbers become believable -- and the LRU starts working:

| scene / frame | live | peak px | loads | hits | evictions |
|---|---|---|---|---|---|
| JUNGBUGD, intro pre-roll (shipped) | 179 | **1,053,164** | 183 | 41 | 23 |
| JUNGMAIN, menu | 232 | **1,342,684** | -- | -- | -- |
| JUNGHIPP, load | 206 | **1,820,712** | 4,246 | 2,735 | 6,692 |

**Frame lists mix resource types.** `res537` (a Bug Drop object) is
`[type-13 behaviour, sprite x20]`; the behaviour word is not a frame, and the
frame `1000:1278` builds the object's box from is the first *sprite* word, not
word 0. `res474` is 40 type-10 override words. The port's frame resolution now
also resolves a word below `0x159F` through the script variables (`5fdc`'s
`DS:0x151E + 2*word`) to the handle it holds -- the same value a literal
decodes to (`word + 0x7531` mod 0x10000), so the two paths agree by
construction. Neither change moved a single pixel: the device scores are
identical (59.0 %/58.6 % pre-roll, 67.3 %/94.8 % card page) and the menu gate
still reads 95.58 %/96.10 %/97.01 %.

## 3. Where the arena model stands

With the loading faithful, Bug Drop holds **1.05 MB** of expanded sprites and
the menu 1.34 MB. The card, however, is still the *first* create of the whole
load chain:

```
res: +res110 uid=8b3d px=179208 live=0 -> 179208
```

so a budget small enough to refuse the card's 179 kB at that moment (< 179 kB)
could not run the scene at all. One modelling gap is left, and it is the only
one that can still rescue the hypothesis: **the scene switch**. The port builds
a *new* `jg_scene` for the switch and its ledger starts at zero; the original
loads the new scene while the old one's resources are still resident (the menu
holds 1.34 MB) and frees them afterwards. If the old scene is still in the
arena when Bug Drop's load scripts run, the card's create meets a nearly full
arena, and by the reveal (11 s later, after the menu's sprites and the intro's
pages are gone) there is room -- which is exactly the observed behaviour.

**Verdict for now: not yet decidable, and not calibratable.** A budget fitted
today would model the port's artifact. The next step is to carry the previous
scene's ledger across `jg_scene_follow_link` (load new, then free old) and
re-measure the interval at the card's create; if it stays empty, the heap story
is dead and the card needs the documented divergence.

## 5. Tests

`engine/tests/test_residency.c` pins the arithmetic and the cache shape:
refcounted loads and hits, live totals, the high-water mark, release-to-zero,
the slot-table limit, a refusing arena (the stage-2 seam, exercised now), MRU
promotion on a hit, insert-at-front with tail eviction through the release hook,
and `jg_runtime_frame_release_all` on object destruction.

The stage-1 acceptance criterion — "a no-op" — was checked against the device
frames: the same pixel counts as before the change (59.0 %/58.6 % pre-roll,
67.3 % shipped card page, 94.8 % patched card page) with all 22 ctest cases
green. The same held after the `5fdc` walk and the variable resolution landed,
which is the point: the ledger changed, the picture did not.
