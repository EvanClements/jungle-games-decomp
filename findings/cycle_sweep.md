# Step-cycle sweep against the menu reference (2026-12-04)

Question: with tag 0x15 + kind 21 wired, the timeline runs (res559 fires once
per animate tick). Does any tick of the step cycle match the captured menu?

Method: `jg_dump_frame JUNGMAIN.BIN --ticks T` for T = 0..80 (default 16 ms),
each compared with `tools/compare_frames.py --json`. Raw numbers in
`/tmp/sweep/r*.json` (not committed).

## Result: no unique peak

```
tick   0   4   8  12  16  20  24  28  32  36  40  44  48  52  56  60  64  68  72  76  80
exact 279647 280740 281261 282833 280452 279919 281692 280724 280103 281661 281569 283105 ...
```

* range 279,647 .. 283,132 (1.2 %), median 280,740;
* maximum 283,132 at **ticks 22, 23, 76 and 77** (and 283,128 at 33/34) --
  four unrelated positions tie, and adjacent pairs repeat every 2 ticks;
* `spill` (engine paint outside the reference's mask) is constant 1,087 at
  every tick, so the variation is all inside the reference's painted area.

A sharp single peak would pin the reference's phase. A plateau at four
separated ticks does not: either the pose mapping is still wrong, or the
reference's pose falls between our steps.

## How much can animation explain?

Engine frames against each other: tick 0 vs any tick in 2..80 changes
**4,350-4,997 pixels**. The total residual is ~17,400 mismatched pixels
(300,569 painted, 283,132 exact). So the cycle accounts for roughly a
quarter of the residual, not all of it -- the earlier assumption that the
whole ~5.8 % was animation phase was optimistic.

## Next

1. Extract the animated objects' *pose* from the reference directly
   (template-match each type-15 frame list against the capture, as the
   time-base study proposed) instead of sweeping a global score: that gives
   the reference's step index rather than an aggregate.
2. Diff the best tick (22) against the reference with `--diff-png` and cluster
   the residual: whatever is *not* on the animated sprites is a separate
   defect (text/palette/object set), and the sweep says it is the larger part.
