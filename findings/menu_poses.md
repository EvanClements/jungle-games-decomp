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

## The open question, precisely

`res559` switches on **v13FE**, the parameter the kind-21 record parks in
frame slot 0, and its match table holds `581, 587, 590, 593, 596, 599, 604,
602, 616, 606, 608, 610, 611, 614`. The step ids the shipped scripts pass are
`583, 585, 588, 591, 594, 597, 600, 1005, 1006, 582, 1450, 1510, 1525`.
**The two sets are disjoint**, and the recorded parameter in the engine's run
is `603` (`res559` case 604 is the nearest neighbour).

So one of these is wrong, and it is a small, checkable question:

- the switch key is not `v13FE` — e.g. the original's `0x2B` handler compares
  `DS:0x1512` (the *currently running* uid, set by `FUN_1008_cfe2`) rather
  than the uid operand, which would make the cases behaviour-resource ids; or
- builtin 90/91 records its 4 arguments differently than
  `(handle, kind, script, param)` — e.g. `param` may be split into two words,
  or `script`/`param` swapped, so what lands in `v13FE` is not `res556`'s
  argument; or
- the step ids are uids, not handles, and need `+0x8ACF` before comparing.

Each is a single decompile of `FUN_1008_cfe2`/the `0x2B` handler/S_069, all of
which are already located. Answer it before touching the animation code:
`findings/cycle_sweep.md` showed a global phase sweep cannot substitute for
knowing which pose the reference is in, and this note now provides that pose
(`res 1004` frame 12, `res 71` frames 1/5/6).
