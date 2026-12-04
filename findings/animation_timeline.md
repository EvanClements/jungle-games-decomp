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
   JUNGLE** (the Sprite library context is `DAT_1008_0044` in JUNGS01). It is
   `FUN_1008_c59e`, installed by `FUN_1000_028c` via
   `S_035(ctx, 0x1008, 0xc59e)`; a staged type 0x15 goes to
   `FUN_1008_c4a6` -> `FUN_1008_c63e` (see `findings/behaviour_records.md`
   §4 for the whole chain and the resolved argument order);
5. clears the latch and, if the object is current (or `FUN_1000_61a2`
   accepts it) and `obj+0x59` survived, sets `obj+0x5B = 1`, `obj+0x59 = 0`
   and re-enters the enter-dispatcher `FUN_1000_45b2` when `obj+0x54`.

The staged record keeps the behaviour parameters as **uids**: the constructor
`FUN_1000_592e` subtracts `0x7531` from every pushed word (script handle and
parameters alike), and the callback's tag-0x01 block resolves them back. For
the menu binding in res556
(`91 579 21 559 v13fe`, decoded from the expression block) the record is

```
word0 = 21        type
word1 = 559       a script *handle*
word2 = var[13FE] the step value
```

**Resolved 2026-12-04: word1 is a handle, not a variable uid.** Three
independent lines:

1. Builtin params are handles. `args[0]` of the same call is 579, used
   directly as the type-15 resource index (`object_by_handle`); nothing
   translates it. The constructor only memcpy's the pushed words, so no
   C-level code could subtract a uid base.
2. No script in any of the 13 containers contains `push var`/`push addr`
   for `0x022F` (a byte scan of every type-14 resource). Interpreting 559 as
   a variable uid would read an address nothing ever writes -- a dead
   binding.
3. The two uid bases are the same base mod 2^16: `0x8ACF == -0x7531`.
   `FUN_1008_669c` resolves a uid by *adding* 0x7531 (16-bit wrap), so a
   script uid `0x8ACF + H` lands exactly on handle `H`. That is why
   `FUN_1008_edbc` can pass the raw `0x8ADF` to `cfe2` while its loader path
   subtracts 0x7531 first: both describe the same handle.

So the callback runs handle 559 (= `cfe2(0x8CFE)` in the original's uid
space) with the step value in frame slot 0. The engine now does exactly that
(`store_bparams` keeps type-21 params raw; `jg_runtime_behaviour_tick` runs
`bparam[0]` with `bparam[1]` parked at uid 0x13FE, under a `kind21_busy`
latch mirroring `ctx+0xA7F`).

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

1. ~~Which JUNGLE function is installed at Sprite `ctx+0x0C`?~~ **Answered
   2026-12-04:** `FUN_1008_c59e`, installed by `FUN_1000_028c` through
   `S_035`. It re-dispatches on the staged type word (0x12/0x13/0x14/0x15);
   the whole chain is in `findings/behaviour_records.md` §3-§4.
2. What starts the `res551(step)` cycles? Timer 0 is audio (res131); res142
   arms timer 1 for `res143` with a `fn46(5000,15000)` delay, so res143 is
   the next candidate to decode.
3. Does any shipped script create a type-21 behaviour before the player acts?
   Only res556 binds 21 in JUNGMAIN, and res556 is reached from res551.
