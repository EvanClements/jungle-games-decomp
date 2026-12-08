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

## 2. The numbers (2026-12-08, `jg_dump_frame --residency`)

`live` is the resident resource count, `peak px` the high-water mark of expanded
bitmap bytes:

| scene / frame | live | peak px |
|---|---|---|
| JUNGBUGD, intro pre-roll (shipped) | 9 | **495,812** |
| JUNGBUGD, pre-roll with the load-time create suppressed (0x0688 patched to an unused variable) | 8 | **316,604** |
| JUNGBUGD, card page (`--script 113`, patched container) | 14 | **552,904** |
| JUNGMAIN, menu | 33 | **526,928** |
| JUNGHIPP, load | 12 | **596,664** |
| JUNGPRTY, load | 2 | 362,864 |

Two of these are exact: `BUGD_nocreate + 179,208 (res110) = 495,812` and
`552,904 - 316,604 = 236,300` (the reveal's buttons/text/material added on top of
the intro's set).

**The trace exposes the problem.** `JG_TRACE_RESIDENCY=1` on the shipped
pre-roll:

```
res: +res110  uid=8b3d px=179208 live=0      -> 179208     <- the card FIRST
res: +res987  uid=8ca5 px=416    live=179208 -> 179624
res: +res975  uid=8caa px=352    live=179624 -> 179976
res: +res2310 uid=93d5 px=1080   live=179560 -> 180640     (+ 5 small, then the backdrop)
res: +res885  uid=8f80 px=4012   live=491800 -> 495812
```

The card is the **first** sprite the port loads, with the arena empty. On the
device it cannot be: `5e9a` resolves the object's frame list through the script
variables (`uid < 0x159F -> DS:0x151E + 2*uid`) and loads the first frame at
creation, so script 93's create runs *after* the twelve `450/531` binds of the
same load chain have created their own objects. The port's `frame_sprite_resolve`
does not consult the variable store, so most objects' create-time frames do not
resolve; they only appear later, at render time, and only for the seven that
draw.

## 3. Why no budget works *yet*

With the ordering as measured, the arena interval for Bug Drop is
`budget < 179,208` (the card must be refused while the arena is empty) while the
menu requires `budget >= 526,928` (all 33 of its sprites stay resident on the
device too). Empty intersection — so today's accounting cannot reproduce the
device, and calibrating a constant against it would only be modelling a port
artifact.

That is a stage-1 result, not a verdict on the hypothesis: the accounting is
missing the one thing that decides *when* the loads happen, namely `5fdc`'s
resolve-through-the-variables. Fix that first (it is a fidelity fix in its own
right — the original resolves every frame word that way, and §11.2 already
measured that the port's frame classification is the reason an earlier gate was
too strict), then re-measure:

* if the load-time peak then lands above the reveal's pre-create peak, the
  arena hypothesis is alive and the budget interval is real;
* if it still cannot, the heap story is dead and the card needs the documented
  divergence (`TODO.md` has both options).

## 4. Tests

`engine/tests/test_residency.c` pins the arithmetic and the cache shape:
refcounted loads and hits, live totals, the high-water mark, release-to-zero,
the slot-table limit, a refusing arena (the stage-2 seam, exercised now), MRU
promotion on a hit, insert-at-front with tail eviction through the release hook,
and `jg_runtime_frame_release_all` on object destruction.

The stage-1 acceptance criterion — "a no-op" — was checked against the device
frames: the same pixel counts as before the change (59.0 %/58.6 % pre-roll,
67.3 % shipped card page, 94.8 % patched card page) with all 22 ctest cases
green.
