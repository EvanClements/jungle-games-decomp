# Menu poses: what the reference frame is actually showing (2026-12-04)

The pixel diff says *how much* of the menu the engine reproduces (93.0% at
load, 94.2% after a few hundred ms) and `--clusters` says *where* it differs.
This note answers the question underneath the two big clusters: **which
animation pose is the original showing?** The answer is a ground truth the
engine can be measured against pose-by-pose, and it is not derivable from a
global score (`findings/cycle_sweep.md`).

Tool: `tools/pose_match.py` (new) template-matches every type-15 frame bank
against a captured frame. For each bank entry it decodes the type-1 sprite
with the same decoder the engine uses, places it with the engine's own box
formula (`anchor + viewport + hot - (dim-1)/2`, anchor 0,0) and scores the
sprite's painted pixels against the reference indices:

```
match   = same / sprite_painted      -- is this exact pose on screen?
support = same / ref_painted[box]    -- how much of its box it explains
```

A correct pose scores 100.00%, so the method is decisive, not a ranking.

```bash
python3 tools/pose_match.py "$JUNGLE_DATA/JUNGMAIN.BIN" \
    --reference /path/to/JUNGMAIN_menu.raw.bin --top 3
python3 tools/pose_match.py ... --res 1004 --top 5
```

## Result: the reference's poses

| cluster | pose | score |
|---|---|---|
| Pumbaa (138,336)-(245,456) | **type-15 `res 1004`, frame 12** = sprite `res 1017`, 88x87, hot(-138,147), box (138,343)-(226,430) | **100.0%** (3677/3677), support 51.1% |
| waterfall (188,133)-(291,294) | type-15 `res 71`: frame 1 = sprite `res 73` (104x162, hot(-80,-26), box (188,133)-(292,295)) | 86.5% (4443/5137) |
| | plus frame 5 = `res 77` (68x28, box (217,256)-(285,284)) and frame 6 = `res 78` (68x83, box (190,133)-(258,216)) | **100.0%** each (639/639, 398/398) |

Interpretation:

- Pumbaa is a **single sprite**, exactly frame 12 of res 1004. The rest of
  the cluster (support 51.1%) is the ground behind him, which the engine
  paints with backdrop art instead.
- The waterfall is **one large sprite (res 73) plus two smaller ones drawn on
  top** (res 77 at the bottom, res 78 at the top). Frame 1's 86.5% misses
  exactly the area the other two cover, so the draw order is
  `73 -> 78 -> 77`. All three are frames of the *same* type-15 (`res 71`),
  whose kind-2 behaviour record lists **three** frame indices per record
  (`02 00 <uid0> <uid1> <uid2> 0000 <interval...>`); the engine's part set at
  3 ticks is `{3,4,5}` (res 75,76,77), so it is running the same machinery on
  a different record of the same behaviour.
- Static signs score 100% too (`res 93` frame 0 = the sign above the pool),
  which is the control: the method does not produce false positives.

## Structural facts established on the way

1. **A type-15 "frame bank" is heterogeneous.** `payload+0x14`, count at
   `payload+2`; each uid is instantiated per type by `FUN_1008_669c`, so the
   list mixes resource kinds:

   | res | bank |
   |---|---|
   | 71 | frame 0 = **type 13** (its own behaviour), frames 1..14 = type-1 sprites |
   | 1004 (Pumbaa) | frames 0,1 = type-13 behaviours, 2,3 = type-7 **audio**, 4..85 = sprites |
   | 156 | 58 entries: type 13/1/10 mixed |
   | 579 | **all 272 entries are type-13** (a behaviour sequence, not sprites) |

   The engine's `frame_sprite_resolve` accepts only type-1 (or type-10
   override), so a frame index that lands on a behaviour or a sound paints
   nothing. 98 of JUNGMAIN's 132 type-15 resources have at least one such
   entry; for `res 1004` it is why the object is invisible at frame 0.

2. **The menu animation chain**, now read end to end from the scripts:

   ```
   scene load: res543 -> res551 (v0024 = step; first pass step 1005,
                                    later passes 583, 585, 588, ...)
        res551 -> if (v0023 == 0) res556(581)
        res556: move(uid 0x8D12, v13FE); builtin 91(579, kind 21, script 559,
                                                     param v13FE)
   per frame:  builtin-90/91 behaviour tick -> res559 with param in v13FE
   res559:     switch (v13FE) over {581, 587, 590, 593, 596, 599, 604, 602,
                                    616, 606, 608, 610, 611, 614}, default = end
               case 0x257 (599): if (v0024 == 1005) rebind(0x8D12 -> res 1004,
                                                          behaviour res 1005)
               case 0x25C (604): if (v0024 == 585) res585 else res605
               ...
   ```

   Other scripts call `551` with steps 582, 1006, 1450, 1510, 1525, so the
   step ids are shared across objects.

3. **`res 1004`'s bank carries its own behaviours** (1005, 1006), and
   `res559` binds them explicitly by rebinding the object (`tag 0x18`), not by
   instantiating the bank. `res 1005` starts with a kind-12/kind-2 prefix and
   then a run of kind-1 frame windows whose first/last are **frames 11, 12,
   13, ...** (`0x8ADA..`), i.e. binding it and letting it tick lands on the
   pose the reference shows.

## The record form of a script call: tag 0x01 (found and implemented)

`res 2` is six bytes: `01 00 07 8b 00 00`. That is tag **0x01**, and
`FUN_1008_c63e` (handler for it) is a **script call with inline arguments**:

```
uid   = word at +2                 ; resolved like any script word
argc  = byte at +5                 ; (the record's size is (argc+3)*2)
frame = byte at +4                 ; locals in words
ptr   = [DS:0x10AC] - 2*frame      ; the future frame base
for k in 0..argc-1: *ptr-- = resolve(arg_k)   ; arg k lands on uid 0x13FE+k
DS:0x10AC -= 2*frame
FUN_1008_cfe2(handle)              ; run the callee
DS:0x10AC += 2*frame
```

It is the *record* twin of expression token 0x0D and it is used 206 times in
shipped content (counts 0..2). The engine never implemented it, so the calls
were dropped by the side-effect path. One of them is the menu's whole
animation half:

```
WM_ACTIVATE -> res16 -> res15 -> res2  `01 00 07 8b 00 00`
             -> res56 -> res534 -> the step setters 536..542
```

After implementing it, JUNGMAIN runs 37 script calls instead of 36 (JUNGBUGD
80 vs 77, INT1 12 vs 11, INT2 9 vs 8) and res534's pose re-application runs
each frame. **The menu pixel score is unchanged (93.0% / 94.2%)**, so this was
necessary but not sufficient: the state variables it writes (`v0024`) still
never leave the first step.

## Answer (2026-12-04): the whole chain, decoded

`findings/behaviour_records.md` §4 settles the question this note left open:
the kind-21 constructor (`FUN_1000_592e`) stores **every** parameter as a uid
(`value - 0x7531`, script handle included), `FUN_1000_43be` stages 14 bytes,
the host callback `FUN_1008_c59e` dispatches a staged type 0x15 to
`FUN_1008_c4a6`, which rebuilds a tag-0x01 call block (`frame = 0`,
`argc = count`) and runs `FUN_1008_c63e` — and that handler *resolves* each
argument through the uid store before parking it descending from
`[DS:0x10AC]`. **Slot 0 therefore receives the step id value** (581, 583, …),
exactly as the engine models it. The switch operand and handler were already
correct; the dead end at `556(603)` is a genuine consequence of the boot
value of `v0024`.

Two further decodes change the picture above:

* **A behaviour block is a queue.** Builtin 90/91 *appends* its record
  (`FUN_1000_52c6`/`FUN_1000_5d06`), only tag 0x05's `S_039` replaces. So an
  object can carry pose records *and* the kind-21 record, and the walker fires
  the callback once per frame after the poses have been applied.
* **`v0022` is the missing phase selector** (`findings/behaviour_records.md`
  §7). `res578` dispatches on it: 1403..1406 create the real warthog object
  `res1447` (bank `res579`, behaviour `res1448`), while 0 runs `res1000`,
  which is what makes the engine's boot state take the `res1002` →
  `v0024 = 588` branch instead. Nothing in the shipped streams writes
  `v0022`; the host sets it.

## The pose the (new) reference actually shows

A fresh oracle capture (2026-12-04, live Win 3.1 instance) puts the warthog at
(439,326)-(487,369): **res579 frames 113 + 116** (sprites 693 + 696), drawn
through object `res1447` — not `res1004` frame 12, which was the previous
capture's top match and belongs to another phase. Numbers:
`findings/behaviour_records.md` §8.

## The open question as it was posed (kept for the record)

Two numbers travel through the state machine and they are easy to confuse:

- **v13FE** — the kind-21 parameter, parked in frame slot 0 by
  `jg_runtime_behaviour_tick` (the original's `ctx+0xA84` staging), and the key
  `res559` switches on.
- **v0024** — the animation step, set by `res536..542` and read by res543 /
  res551 / res559.

`FUN_1008_9fee` (tag 0x2B) is now decompiled and the engine matches it
exactly: the handler *resolves* the uid operand to a value and compares it
against each table entry's word at +2, taking the entry's word at +4 as the
distance (`{0x71, value, dist}`, and the default distance from +6 when no
entry matches). So the switch implementation is not the problem — the value
in v13FE is.

`res559`'s table holds `581, 587, 590, 593, 596, 599, 604, 602, 616, 606, 608,
610, 611, 614`; the scripts pass `583, 585, 588, 591, 594, 597, 600, 1005,
1006, 582, 1450, 1510, 1525`. The two sets are disjoint, but the *cases*
show a consistent mapping (587 -> 588, 590 -> 591, ..., 599 -> 600, 604 ->
605), i.e. the table keys look like "the step before the one this case
produces". The remaining question is therefore **which value the kind-21
record parks in slot 0** — the argument res556 passes (a step id) or the
object's behaviour resource — i.e. builtin 90/91's argument order and what
`store_bparams` keeps. Settle it by decompiling `S_069` (the builtin-91 body)
and the kind-21 staging at `FUN_1000_43be`; `res1005`'s kind-1 frame windows
start at frame 11/12, i.e. binding it to `res 1004` lands on exactly the pose
the reference shows, so the payoff is known.
