# The menu idle/animation trigger chain (2026-12-04)

Status: the **trigger** is decoded and wired (focus gain); the **kind-21 host
callback** mechanics are decoded but its JUNGLE-side body is still open. The
scripted timeline steps (`res551` -> `res556` -> `res559`) run only after a
type-21 behaviour exists, and nothing in the shipped menu creates one yet.

## 1. The chain (all addresses JUNGLE.EXE unless noted)

```
WM_ACTIVATEAPP (0x1C) / WM_WINDOWPOSCHANGING (0x46)
  window proc FUN_1008_f1c8 case 0x1C -> FUN_1008_edbc(active)
    if active and DS:0x0E12 (container open) and focus changed:
      script = DS:0x14E6            ; registered by tag 0x1D
      if script: FUN_1008_cfe2(script)
```

`FUN_1008_edbc` also copies `DS:0x14F0` (pending) to `DS:0x14EE`, clears
`0x14F0`, and calls `FUN_1008_ecd2` / `FUN_1008_4c58` (input/UI focus
plumbing, not modelled). The engine keeps the 0x14EE/0x14F0 move for
fidelity although nothing reads those slots yet.

Tag 0x1D stores its operand **raw** into `DS:0x14E6`
(`FUN_1008_c724` case `0x1d`: `DAT_1020_14e6 = param_2[1]`). The same handler
has case `0x23` -> `0x14E8` and case `0x40` -> `0x14E2`.

The menu's res0 registers res16. The stored word is **0x8ADF**, i.e. a *scene
script uid*: `0x8ADF - 0x8ACF = 16` = the resource handle of res16. This is
the same base the mouse-over bridge uses (`H + 0x8ACF`); it is **not** the
0x7531 variable/object uid base. Callers must subtract 0x8ACF.

Running it (engine: `jg_scene_focus()` after `run_main`) gives, verbatim from
`JG_TRACE_SCRIPTS=1`:

```
focus: script uid 0x8adf -> fn 16
script call fn=16 depth=0
script call fn=15 depth=1
script call fn=2  depth=2
script call fn=12 depth=2
```

res16/res15 arm **timer 0** (tag 0x13, 10 s). At `--ticks 1200` (19.2 s at
16 ms) the timer fires:

```
script call fn=131 depth=0
```

res131 is 28 bytes: one tag-0x08 record `uid 0x8CE3` -> handle 0x214 = 532,
a type-7 audio resource. So timer 0 is an *audio* cue (the idle sound), not
the visual timeline.

## 2. Kind 21 (behaviour dispatch)

`FUN_1000_4b16` (JUNGS01) switches on the behaviour record's first word:

* case `0x13` (19) and `0x15` (21): `FUN_1000_43be(size, obj)` where `size`
  comes from the record-size table at `DS:0x0BCE`;
* case `0x14` (20): `FUN_1000_43be(record[1], obj)`;
* case `0x16` (22): `FUN_1000_4d86` (sprite attach/detach).

`FUN_1000_43be` is the **host callback bridge**:

1. requires `ctx+0x0C` (a far function pointer) non-null;
2. latches `ctx+0xA7F`, copies `size` bytes from the behaviour record into
   the staging area at `ctx+0xA84`;
3. sets `obj+0x5B = 0`, `obj+0x59 = 1`, `obj+0x54 = 1`;
4. calls `ctx+0x0C(ctx+0xA84, obj+0x3C)` -- the **host callback installed by
   JUNGLE** (the Sprite library context is `DAT_1008_0044` in JUNGS01);
5. clears the latch and, if the object is current (or `FUN_1000_61a2`
   accepts it) and `obj+0x59` survived, sets `obj+0x5B = 1`, `obj+0x59 = 0`
   and re-enters the enter-dispatcher `FUN_1000_45b2` when `obj+0x54`.

The staged record keeps the behaviour parameters **raw** (the constructor
copies the script's pushed words). For the menu binding in res556
(`91 579 21 559 v13fe`, decoded from the expression block) the record is

```
word0 = 21        type
word1 = 559       literal 559 -- a *variable uid* (< 0x159F), so the
                  callback can resolve it through the same uid table
word2 = var[13FE] the step value
```

So the open question is what variable 559 holds in the shipped menu (a scene
script uid, presumably `0x8ACF + 559`), and what the JUNGLE callback does
with `word0`/`word2`. Until that is answered, kind 21 must not invent a
handle convention.

## 3. What the engine does now

* `jg_scene_focus()` implements the focus branch: read `DS:0x14E6` (now an
  engine global via `jg_runtime_global_*`, because 0x14E6 is inside the
  script local uid window in the original's mapping), subtract 0x8ACF, run
  it. Called once after `jg_scene_run_main` by `main.c` and `jg_dump_frame`.
* `scene_effect` stores tags 0x1D/0x23/0x40 into 0x14E6/0x14E8/0x14E2 (raw).
* The oracle is unchanged at 94.2% exact / 100.2% coverage at 100 ticks: the
  focus timer fires at 10 s, long after the compared frame, and its effect
  is audio.
* The visible tick-to-tick changes (4.5 k bytes vs tick 0) come from the
  existing type-1/5 behaviour animation, not from the scripted timeline.

## 4. Open questions (Ghidra)

1. Which JUNGLE function is installed at Sprite `ctx+0x0C`? Its two callers
   of the Sprite-library setter (`S_010` thunk `1110:00F8`) are
   `FUN_1008_a312` and `FUN_1008_e0ca`; the latter is the scene/bank start
   (`S_010(seg, local_6)`), but the *callback* pointer slot at `+0x0C` is
   written elsewhere -- find the writer of `[ctx+0x0C]`/`[ctx+0x0E]`.
2. In the menu's state at 10+ s, what is variable 559's value? Does the
   callback treat record word0 as a uid (var-deref) or as a handle (+0x8ACF)?
3. Does any shipped script create a type-21 behaviour before the player acts
   (search the 628 type-7 containers: only res556 binds 21 in JUNGMAIN)?
