# Bug Drop's intro on the device — the 12-second timeline, and who builds the card

Second measurement of the Bug Drop intro (the first is
`findings/bugdrop_intro.md`). This one drives the live oracle through the whole
intro and captures it at ~450 ms, so the *sequence* is known instead of
inferred, and it answers the "who creates the text object" question with an
experiment rather than a byte scan.

## 1. Capture

The oracle was cold-booted (`tools/oracle.sh run`, menu up after 110 s) and the
click sent blind (the guest hides the cursor once it owns the pointer):

```
move_blind(600, 20)      # off the sign, drains the pump
sleep 8
move_blind(600, 255)     # BUG DROP sign
sleep 8
click()
```

Then 83 raw frames, one every ~0.45 s, for 25 s. Frames kept in the oracle's
state dir (they are copyrighted and stay outside the repo):

```
$ORACLE_DIR/refs/JUNGBUGD_intro_t00.raw.bin    scene switch
$ORACLE_DIR/refs/JUNGBUGD_intro_t04.raw.bin    curtains part
$ORACLE_DIR/refs/JUNGBUGD_intro_t11a.raw.bin   card sliding in
$ORACLE_DIR/refs/JUNGBUGD_intro_t11b.raw.bin   card fully unrolled
$ORACLE_DIR/refs/JUNGBUGD_intro_t25.raw.bin    stable (identical to t11b)
```

The click→switch delay could not be timed in this run (the pump coalesces a
click sent too soon; the first samples already show the minigame), but the
relative timeline below is internally consistent and the previous run measured
the switch at 4.8 s.

## 2. The timeline

Frame-to-frame pixel deltas (every 3rd row, every 4th pixel):

| t (s) | what changes | paper (screen rows) |
|---|---|---|
| 0.0 | scene switch: curtains closed, Timon + Pumbaa in the gap, water dripping | **absent** |
| 0.6 – 6.1 | curtains pull apart; the two heads walk/slide out of the gap | absent |
| 6.1 – 11.2 | the vines settle; small deltas only | absent |
| 11.2 | the card slides down from above the screen | 0..103 (bottom of the paper, top clipped by the screen edge) |
| 11.5 | card at rest | **69..345** |
| 11.8 – 25 | nothing (0 px difference) | 69..345 |

So the intro is ~12 s: **the card is absent for the first 11 s** and then
slides in over well under half a second. The port paints the card's final
state at tick 0 (`jg_dump_frame JUNGBUGD.BIN --ticks 0` already looks like
t=11.5), which is 11 s early; and the text/buttons are missing from it.

## 3. The card's rest position is object y = -43, not 0

Paper extents, same x range in both (143..486), same height (277):

| | paper rows | sprite box top |
|---|---|---|
| device (t11b / t25) | 69..345 | 0 |
| port (any tick) | 112..388 | 43 |

The paper occupies sprite rows 69..345 of the 454x393 `res110` bitmap, and the
port draws that sprite with `box top = 43` because `jg_sprite_box` centres it
on the viewport (`top = y + vp_y - (count-1)/2 = 0 + 239 - 196 = 43`). For the
paper to sit at 69..345 the sprite box top must be 0, i.e. **object 0 is at
y = -43**.

That also explains the "roll": script 113 (below) parks the card at
**y = -437 = -(393 + 44)**, one sprite height plus the rod above the rest
position, so the whole card is off-screen. The reveal is a slide from -437 to
-43. 43 px of the sprite (and 44 px of travel) are hidden behind the top rod,
which is why the rest position is a negative y and not 0.

**Fix list for the port:** the card object's final y is -43, and the text /
button objects are only shown once the card lands.

## 4. Script 113 builds the card (boot-call experiment)

No command stream in JUNGBUGD names script 113 — a byte scan of every
type-9/10/11/13/14/15/16 payload finds `0x8B40` (= index 113 + 0x8ACF) in only
three places:

| where | record | meaning |
|---|---|---|
| `res63` +0x0c | tag 0x0C `{0x70, 0x8B40, ...}` | **VK_F1** event slot → script 113 |
| `res571` +0x1e | tag 0x1E `{0x8B40, 0}` | post-event → script 113 |
| `res1174` | kind-2 records | the uid appears in a part list, not a call |

`res571` is the only in-stream trigger: `IF v13b1 <= 5 -> 112(v13fe);
post(0x8B40); return 1`, and its callers are `res2756`/`res2763`
(`571(0)`). `v13b1` is 1 at load (`res559` sets it), so the guard passes.

**Caveat, measured:** neither `res2756` nor `res2763` is called by any shipped
record (a `callscript` census over all 13 containers finds no reference to
either index), so the 571 -> 113 path is **unreachable from the content the
port runs**. Script 113 therefore *reproduces* the device's pre-roll state
(the numbers in section 6) but is not necessarily the original's mechanism --
treat the boot-113 call as a probe, not as the missing link. The real creator
is reached through a computed function handle somewhere in the load chain,
which is why no payload contains the word 0x8B40 as a call operand.

Calling it directly after `jg_scene_run_main` (temporary debug hook, since
removed) shows what it does. The object table gains six objects and one
existing object changes state:

```
 0 8b3c  6d  6d 15  x=0  y=-437  vis=1 hid=1   <- the card: rolled up, hidden
20 8b44  75  75 15  x=0  y= 60  vis=1 hid=0 (box 245, 91)-(405,129)
21 8b46  77  77 15  x=0  y= 60  vis=1 hid=0 (box 177,317)-(223,340)
22 8b47  78  78 15  x=0  y= 60  vis=1 hid=0 (box 224,317)-(270,340)
23 8b48  79  79 15  x=0  y= 60  vis=1 hid=0 (box 297,317)-(343,340)
24 95a8  ad9 ad9 15  x=0  y= 60  vis=1 hid=0 (box 179,128)-(459,285)  <- the text
```

`0x95A8` is uid `-0x7531` of index **2777** — the type-15 bank whose six frames
are the four rules-text variants (2778..2781), the RULES banner (122) and the
button row (123). Objects 0x8b44/0x8b46/0x8b47/0x8b48 are indices 117/119/120/121.
So 113 goes through script 95 (the sprite-list builder) and reads `v068b = 2777`
that script 111 stored at load, then hides/rolls the card and creates the whole
card assembly.

**Measured effect on the pre-roll frames** (engine at tick 0 vs the device):

| device frame | before 113 | after 113 |
|---|---|---|
| `JUNGBUGD_0` (+1 s) | 64.9 % exact | **92.3 %** |
| `JUNGBUGD_1` (+2 s) | 64.9 % | **92.2 %** |
| `JUNGBUGD_2` (+4 s) | 64.9 % | **91.3 %** |
| `JUNGBUGD_card` (final) | 73.1 % | (card hidden now — much worse) |

So the device really is in the post-113 state for the whole pre-roll, and the
port is 11 s early. What is still wrong after 113 is the text/buttons being
*drawn* (they are visible in the port immediately, and are the residual
10.4 k-px cluster at (240,91)-(404,165) — the RULES banner over the curtains).
The device shows them only at the end, so there is a hide step in the original
that this call does not reproduce (or 113 is called at reveal time and the
device's pre-roll state comes from a *different* path that leaves the objects
hidden).

## 5. The intro director is object 20 / behaviour res1174 (and it runs)

**Correction (same day, after re-reading the record layout).** An earlier
revision of this note claimed kind-2's words here name *object* uids. They do
not: kind 2's 14 bytes are `{2, part uid x4, interval uid, evaluated,
n}`, and a part uid is `0x8ACF + frame index` of the *object's own bank*, just
like JUNGMAIN's waterfall. `0x8B3C` is therefore frame `0x6D` = 109 of bank
`res1172`, whose frame uid list starts at `0x8F64`, i.e. sprite
`0x8F64 + 109 = 0x8FD1` (index 1282) — not the card object. The word at
`+0x0A`, which looks like a "target", is the **interval uid**: `0x8B22`
resolves to 83, and 83 ms per record is exactly the waterfall's cadence.

The director is still object 20, and it is an **atlas animation**:

- object handle 0x494 = res1172, a type-15 bank with **255 frames**
  (kind `0x8ACF`, frame uids `0x8F64..`) — one big bitmap sheet for the whole
  intro;
- behaviour `res1174` (6310 bytes): kind-0x14 wrappers at the top run a
  24-byte tag-0x10 record, an audio record (uid 0x933E), a kind-0x0D, and a
  tag-0x05 that creates object `0x8EE6` with behaviour `0x8EE8`; the rest is a
  long run of kind-1 waits and kind-2 part lists at 83 ms each;
- object 19 (handle 0x8BB, also bank res1172) gets behaviour `res1173`, a
  single kind-1 record `{1, 0x8AEB, 0x8AEB, 0, 0x8ACF}` whose count word is 0,
  so it finishes immediately — the initial pose.

**It animates now.** Before the tag-0x4E fix the first note measured
byte-identical frames at ticks 0..600; with the fix the object walks the table:

| tick | frame | parts |
|---|---|---|
| 0 | 28 | (none yet) |
| 200 | 28 | 886, 758 |
| 700 | 32 | 893, 884, 787, 667 |
| 1500 | 87 | 805, 793, 798 |

and the rendered frame changes at every sample (1,983 differing bytes at tick
100, 16,642 at tick 700). This is the two heads walking out of the gap: their
box sits at (285,214)-(355,267), i.e. exactly the middle of the device's
curtain gap. So the intro's own animation was never the missing piece — the
4E dispatch that creates the objects it needs was.

What is still wrong in the pre-roll is only the **card**: the port draws object
0 at y 0 over the heads from tick 0. The device has it rolled up (y = -437,
hidden) and reveals it at ~11 s.

## 6. The rest state reproduces: 96.4 %

Forcing the two things this note concludes -- run script 113 after `run_main`,
then unhide object 0 and put it at **y = -43** -- and comparing against the
device's t11b frame:

| state | exact match vs t11b | vs the pre-roll (t+1 s) |
|---|---|---|
| port as shipped (card at y 0, no text) | 73.1 % | 64.9 % |
| + script 113 | (card hidden) | 92.3 % |
| + 113 and the rest state | **96.4 %** | -- |

The remaining 10.3 k px are three clusters, all real and all content the port
still does not create (see the render at
`$ORACLE_DIR/refs/JUNGBUGD_intro_t11b.raw.bin`):

| cluster | what it is |
|---|---|
| (148,0)-(298,68) 6.5 k | **Timon's head** hanging over the card's top edge |
| (361,2)-(455,69) 2.3 k | **Pumbaa's head**, same |
| (224,317)-(269,339) 824 | the third toolbar button is drawn with the wrong glyph (object 22, index 120) |

So the card's paper, banner, text, buttons, rods and position are all correct.
The two heads are the atlas animation (object 20 walking to its final frames)
and one button's frame index is off. Neither is the card-object model.

## 7. Next steps

1. The card's roll/reveal, which is now the whole remaining difference:
   object 0 starts at y = -437 hidden and must slide to y = -43 at ~11 s.
   Script 113 does the first half (measured above); the second half is not
   wired yet.
2. The text/buttons must stay hidden until the reveal. Script 113 creates them
   *visible*, and the device shows nothing for 11 s, so either they are
   created hidden (a flag the port does not set) or the reveal script shows
   them. Two candidates: the `108(6,1)` hide inside 113's chain (handle 6 is
   not the card, so what it hides is unidentified), and the `102` calls that
   destroy/re-create the button objects.
3. Find the real trigger for script 113 (`res2756`/`res2763` are the pause
   path; the attract path should reach `571(0)` on its own) so the port does
   not have to special-case it.
4. Re-run the tick sweep against the five timeline frames instead of the
   single final-card capture; the pre-roll frames are the more valuable gate
   because they are 11 of the intro's 12 seconds.

## 8. The rules card waits for input, and the oracle is silent

Two side results from driving the same session further.

**The card is an input-waiting screen.** The "static from t=11.8 s" above is not
the intro finishing: clicking the card's `OK` button (screen ~320,329) advances
the device to a **"PLAYER CHOOSE YOUR LOGO"** screen, so the intro's last phase
blocks on a click. Captured frame of that screen is in the session log; the
port ignores the same click entirely (`jg_dump_frame JUNGBUGD.BIN --ticks 900
--mouse 320,329 --click 320,329:800` versus no click: **0 differing bytes**,
script calls unchanged at 91), because the card assembly and its click regions
come from the path the port does not run (script 113 -> 95 -> 114).

**The oracle produces no audio at all.** `capture/video/start` writes a ZMBV
AVI that does carry a `pcm_s16le 48000 Hz stereo` track, and the instance's
mixer is up (`MMSYSTEM`/waveOut is what JUNGA01.DLL uses; SB16 configured as
`A220 I7 D1 H5 T6`). Two captures of the menu -> Bug Drop intro -> logo screen
(12.7 s and 5.9 s) decode to **digital silence** (peak sample 0), so the guest
never emits a wave. `SYSTEM.INI` has `sound.drv=mmsound.drv` but no
`[sndblst.drv]` Port/IRQ/DMA section, which is the likely reason waveOut never
initialises for Windows apps. Until the guest's wave driver is configured (or
a DOS-side player proves the mixer path), the L2 item "verify against DOSBox
audio captures" cannot be started: there is nothing to capture.

## 9. F1 during the pre-roll builds the card (device measurement, 2026-12-08)

The probe `object_visibility.md` §7 asked for was run on the live oracle: cold
boot -> menu -> click BUG DROP -> at **t+8 s** (well inside the 11-second
pre-roll) press `KBD_f1`.

Result: **the RULES/KEYBOARD card appears at once** -- paper, banner, both key
tables and the four buttons -- within the next 0.45 s sample, and the three
frames after that are byte-identical. No slide, no roll.

```
$ORACLE_DIR/refs/JUNGBUGD_f1_before.png   t+8.07 s   curtains, no card
$ORACLE_DIR/refs/JUNGBUGD_f1_card.png     t+8.68 s   full card, at rest
```

That resolves what `res63`'s `VK_F1 -> uid 0x8B40` slot is: script 113 is the
card's **reveal builder**, not a hide. Its whole body is

```
res0113:
  +0x0000 IF   expr[v068b 0 != ;] else goto end     ; script 111 set v068b
  +0x000e STMT 95 4 114 0 0 1 7 6 callscript(argc=7); the sprite-list builder
```

and the device therefore ends in the *rest* state (unhidden, text and buttons
created), which is the state `object_visibility.md` §4 measured at 96.4 %
agreement. Two consequences:

* the pre-roll really is "no card at all" -- a card that merely sat hidden at
  `y = -437` would have shown up the moment the object was revealed, and the
  port's own run of 113 (the 2026-12-07 boot-call experiment) does land in
  `y=-437, hid=1`, i.e. **the port's 113 -> 95 -> 114 chain diverges from the
  device's**;
* the reveal the port needs is exactly "run 113's chain and end at rest",
  which is testable without the oracle: the device frame is in
  `$ORACLE_DIR/refs`, and `tools/compare_frames.py` can diff it.

Note the F1 card sits ~16 px lower than the intro's own 11 s reveal
(paper rows 85..355 here vs 69..345 in `JUNGBUGD_intro_t11b.raw.bin`), so the
help path and the intro path are not quite the same placement -- worth knowing
before treating one as the other.

## 10. The card is the whole pre-roll gap, and nothing in the content can move it

2026-12-08. Follow-up measurements for §7's first item, in
`findings/object_visibility.md`:

- Hiding object 0 in the port takes the pre-roll frames from **59.0 %/58.6 %**
  (vs the device's t00/t04) to **93.0 %/92.6 %**; hiding every object at
  creation gives **93.9 %/93.6 %**. The card alone paints 108,564 of the
  port's 307,200 pixels, so it is the entire 11-second difference.
- No shipped record can hide or move it: a structured walk of every
  type-9/14 record in JUNGBUGD finds the handle variable `v0688` only in
  script 93 (its creator) and the literal uid `0x8B3C` in **no** record
  operand. The `0x8B3C`s in `res1049`/`res1174` are frame uids
  (`0x8ACF + 109`), not the object.
- The draw gate is `obj+0x4E` (`FUN_1000_36a2` bails out when it is 0) and
  creation leaves it 0 — but `JUNGOPTIONS res69` guards its item bindings on
  builtin 68 (the same byte) and therefore expects a *fresh* object to report
  non-zero, so "created hidden" cannot simply be adopted. The note has the
  decompilation, the three measured rules and the one remaining cheap probe
  (F1 → script 113 on the live oracle).

## 10. What res113 actually does (builtin trace) and where the port stops

`jg_dump_frame <scene> --script N` (new, see `tools/dump_frame.c`) runs one
script function after `run_main` + `focus`, and `JG_TRACE_BUILTINS=1` logs the
engine builtins. `--script 113` on JUNGBUGD, in call order:

```
111(75)                      install the mouse-over handler
105(74) 129() 105(101)       page setup
108(0, 1)                    hide ALL objects (+0x5C on every live object)
109(1)                       pause the script timers
101(109)                     create the card object (handle 109)
91(109, 1, 0, 0, 0)          behaviour type 1  (frame animation)
91(109, 16, 41)              behaviour type 16
91(109, 9, 0, -43, 32, 1)    behaviour type 9  (linear move to (0,-43), 32 steps)
91(109, 21, 96, 0)           behaviour type 21 (callback -> script 96, step 0)
```

Three things fall out.

**The card is created *after* the hide-all.** `108(0,1)` only walks the objects
alive at that moment, and `101(109)` runs next, so on the device the card page's
card is fresh and *not* hidden. In the port it already exists -- script 93
created it at load (2026-12-07 experiment, §4) -- so `108(0,1)` hides it and
`101(109)` is a no-op on an existing handle. That is the whole
"created too early" hypothesis, now with a mechanism rather than an inference:
**if the card object does not exist before 113 runs, the reveal works**.

**109 does not stop object animation (landed in the engine 2026-12-08).**
`FUN_1008_e04a` (`1008:e04a`) sets `DS:0x5A5E`, and the only readers of that
byte are the two *script timer* tables (`FUN_1008_df36` `1008:df36`,
`FUN_1008_dfca` `1008:dfca`). Neither `S_001`'s per-object loop nor
`FUN_1000_4b16` tests it. The device proves it: 113 pauses *before* it starts
the card's animations, and they run. The engine used to return early from
`jg_runtime_behaviour_tick` while paused; it no longer does (script timers stay
suspended, and the resume-time deadline shift is unchanged). Pinned by
`test_pause_does_not_stop_objects`.

**Builtin 90/91 *appends* a behaviour record; the engine keeps one.** The four
`91(109, …)` calls each append a 22-byte record (`FUN_1000_52c6`/`5d06`) to the
object's behaviour array; `FUN_1000_45b2`/`4b16` then walk them in order. The
engine's `case 90/91` instead writes the single `o->behavior` field, so the
last call wins: the card ends as a type-21 callback object with no move, which
is exactly what `--script 113 --ticks 300` shows:

```
  0 8b3c  handle 6d  res 6d  x=0  y=-437  vis=1  hid=1  beh=0
 20 8b44  (button)  ...  box (245,91)-(405,129)
 24 95a8  (text)    ...  box (179,128)-(459,285)
```

-- the text and buttons are created (as on the device) but the paper stays at
the rolled-up `y = -437` because the type-9 record never runs. The type-9 body
was also unported then: `FUN_1000_3f34` → `FUN_1000_3ee2` steps a counter at
record `+0x12` up to `+0x14` and sets the object to
`x0 + (x1-x0)*t/steps, y0 + (y1-y0)*t/steps` via `FUN_1000_37ca(1,0,…)` --
i.e. an absolute linear interpolate, not the frame counter the engine advanced
then.

**Resolved the same day (2026-12-08):** (1) and (2) are ported -- the four
`91(109, …)` calls now append four records to the card's block (`runtime.c`
cases 90/91; layouts and the append-vs-replace split in
`findings/behaviour_records.md` §15). `test_bugdrop_card_records` drives the
exact sequence: the paper travels `y = -437 → -43` in 13 steps
(`ceil(394/32)` from `FUN_1000_44e8`) at the kind-16 interval (41 ms, S_041 =
timer B) and then sits on the kind-21 callback (script 96, param 0).
`--script 113` on JUNGBUGD now logs `beh append obj=0x006d kind=1/16/9/21
size=52`.

What is left on the card is (3), the load-order question: the port's script 93
creates the card at load, so `108(0,1)` hides it and `101(109)` is a no-op. A
hidden object does not tick (S_001 gates on `obj+0x5C`), so the record block is
inert in the port until the card is created after the hide-all. Only (3) needs
the oracle.

## 11. The live object table: the card is created at the reveal (2026-12-08)

Section 10 left one question open: the port's script 93 creates the card at
scene load, the device's pre-roll shows no card. Settled against the running
guest with `tools/oracle_objects.py` (new): the Sprite context `ctx` is found
by the container palette at `ctx+0x462` and read through the **Lua sandbox**
(the REST linear memory route wedges a running guest -- one 64 KB read at the
animated menu never completed and blocked every later request until a cold
boot; see `findings/oracle.md`). `ctx+0x87C` is the object count, `ctx+4` the
list base, `ctx+0` the walk cursor.

**Measurement** (cold boot, menu, click BUG DROP; a count read every 120 ms):

| t after the click | object count | state |
|---|---|---|
| menu (before) | 51 | menu |
| t+0.30 s | 51 | click registered (a 52-object hover transient ended) |
| t+5.95 s | **22** | scene switched, intro pre-roll; stays 22 |
| t+14.43 s | **28** | the card reveal: **+6** |
| press Esc | **22** | the card page closes: **−6** |

No intermediate 23/29 appeared at 120 ms resolution, so there is no
created-then-destroyed card either: the 6 objects simply do not exist during
the pre-roll and are built at the reveal.

**Why +6 is the card assembly.** `--script 113` in the port adds **five**
objects (21 -> 26) because its card already exists, so `101(109)` is a no-op
there; the same chain against an object table without the card adds six -- the
card plus the four buttons and the text, exactly the objects the port's 113
trace lists (`findings/bugdrop_intro_timeline.md` §10). The device's +6
therefore includes the card.

**Why the load-time chain leaves nothing behind.** The content is explicit:
`res988` (the scene script) *unconditionally* runs `559(2, 2777, 6)`, `res559`
runs `62`, and `res62` runs `93`, whose records set `v0688 = 109` and
`CREATE-obj`. So 93 does run at load on the device too. §10's scan showed that
no shipped record names uid `0x8B3C` and only 93 writes `v0688`, so no script
can *destroy* the card -- and the count never shows it. The only consistent
explanation is that **the original's creation fails at load**: the same failure
mode as the draw-gate item (`S_009` -> the frame-array build `S_003` ->
`FUN_1000_1278`), which the port does not model (its create gate only checks
the type-15 uid and the `+0x0C` sentinel).

**Consequences.**

* The "load-order" question is not a script-order difference. It is the
  creation gate: the port must fail the load-time create and succeed at the
  reveal. That folds this item into `obj+0x4E`/frame-array-build item in TODO.
* The reveal's slide from above the screen is explained by the same chain: the
  reveal creates the card at (0,0), the port's 113 -> 95 -> 114 chain already
  places it at `y = -437`, and the kind-9 record then slides it to -43.
* Port vs device counts still differ by one object at the pre-roll (21 vs 22,
  card included in the port's 21), which is a separate, smaller question.
* The object *field* offsets in `--fields` are not yet reliable: the u16 list
  entries are documented as object offsets and the count agrees exactly (51 at
  the menu, with entries 116 bytes apart and the allocator's group sort
  visible), but in some states the array holds **repeated offsets and zero
  holes** -- 28 slots as 13 x `0x1ECC`, 3 x `0x159C`, 12 x 0 on the card page
  -- while `S_001`/`S_072` would read a zero entry as a pointer. So the list
  can be stale in a transitional state (the game looks mass-freed there), and
  `+0/+2`/`+4` do not yet read as a sprite object. Treat the **count** and the
  offsets as the solid part -- the +6/-6 transitions above were measured while
  the scene was running -- and the field columns as exploratory. Decoding the
  record layout is the open sub-question.

  Calibration attempt 2026-12-08 at the menu (52 slots): the *rect* is found
  in a record at **entry+0x2E** (and a copy at +0x36), and eight of those
  match the engine's `--objects` boxes **exactly in world coordinates** --
  e.g. device `(-201,22,-183,114)` = engine box `(118,261,136,353)`, i.e. the
  `(+319,+239)` viewport shift is confirmed *from the live guest*, not only
  from captures. That puts the sprite object at `entry+0x2A` (rect at
  obj+4..+0x0A, the two prev-rect pairs at obj+0x0C..+0x12, both as
  documented). But only **15 of the 52 slots are non-zero at the menu** while
  the engine draws 51 objects, and the group field does not come out sorted,
  so either `ctx+0x87C`/the array mean something other than "live objects"
  (an allocation high-water mark, with compacting elsewhere) or the base is
  still off. The +6/-6 reveal/exit transitions are still meaningful as
  *changes* in that counter, but "22 objects" should be read as "counter 22".

### 11.1 Why the load-time create fails: the chain, and what is missing

The create path is `FUN_1008_5e9a` (JUNGLE, the tag-0x02 handler) →
`S_009` (JUNGS01 `1000:15b0`) → `FUN_1008_5fdc` → `S_003` (`1000:141e`) →
`FUN_1000_1278`, with `FUN_1008_56c2` as the teardown when a step returns 0:

* `5e9a` resolves the record's word through the uid store (`v0688` = 109) to a
  handle, looks up the descriptor, and — when it has no object yet — calls
  `S_009(0, 0, type15_payload, ctx)`.
* `S_009` only skips the frame work when *both* sprite args are 0 (they are):
  it allocates a 0x5F-byte object (`FUN_1000_10c8`, inserted into the list
  **sorted by `obj+0x38`**, count at `ctx+0x87C`) and returns it.
* `5e9a` then calls `FUN_1008_5fdc(payload+0x10, payload+4, payload+0x14,
  ...)`: `payload+4` is the **frame count** and `payload+0x14` the frame word
  list. Each word is resolved **through the script variables** (`uid < 0x159F
  -> DS:0x151E + 2*uid`, i.e. `jg_runtime_var_get`), then classified with
  `RESGETTYPE`: types 1/0x10/10 are sprite frames appended to a local batch,
  8 counts, 7/4 cache; anything else is resolved with `FUN_1008_669c(type,
  uid)` and a 0 there **breaks out** (failure). Each batch is handed to
  `S_003`, which builds the object's 4-byte far-pointer frame array; the
  first batch triggers `FUN_1000_1278`, which resolves the first frame's
  sprite far pointer (`FUN_1000_606e`) and builds the object's box from the
  sprite header. A 0 from either aborts the create and `5e9a` tears the
  object down with `FUN_1008_56c2`.
* The reachable failure is therefore **the first frame's sprite not being
  resolvable at that moment**, not the uid or the handler.

The card's type-15 payload (`JUNGBUGD` res109, 30 bytes) is

```
+0x00 0, +0x02 1 (frames), +0x04 1, +0x0C 0xFC17 (initial sprite uid),
+0x10 0 (the 5fdc "strict" flag), +0x14 0x8B3D (frame uid = res110)
```

so one frame, resource 110. `0xFC17` resolves to handle `0x7148` (29000) — and
in the live object list at the card page the records carry `+0x02 = 29000`,
i.e. the object's initial-sprite handle, which confirms the card's object is
in the table once the reveal has run (and absent before it, section 11).

**Port consequence.** The port has no notion of "this sprite is not loaded
yet": `object_create_from_word` only checks the type-15 uid and the `+0x0C`
sentinel, and its frame resolution is synchronous. Reproducing the device
therefore needs either a *frame-sprite availability* state on the resource
seam (what `606e` tests) or a scene-init phase model. The grounded next step
is to attach the per-frame-resolvability check from `5fdc`/`606e` to creation
and measure the corpus: if the port's sprites are always resolvable the gate
is a no-op there, which would prove the difference is load *timing* rather
than a condition the port can currently express.

### 11.2 Negative result: the renderer's frame seam is not `5fdc`'s condition

A probe gated `object_create_from_word` on `frame_sprite(handle, 0)` (the
renderer's own frame resolution, behind `JG_CREATE_GATE`). It is **too
strict** and was reverted: with the gate on, the corpus object counts drop
far below the device's --

| scene | gate off | gate on | device |
|---|---|---|---|
| JUNGBUGD pre-roll | 22 | 8 | 22 |
| JUNGPRTY | 26 | 1 | (unmeasured) |
| JUNGPINB | 73 | 64 | (unmeasured) |

The reason is a mismatch in what counts as a frame pointer. `FUN_1008_5fdc`
resolves each frame word **through the script variables** and then accepts
types **1, 0x10 (16) and 10** as sprite frames (8 counts, 7/4 cache, anything
else via `FUN_1008_669c`); the port's `frame_sprite_resolve` only accepts a
*media* (type-1) uid or a type-10 override. Most of the rejected objects have
legitimately different frame words (variable-held handles, type-16 frames).

So a faithful gate needs `5fdc`'s classification, and even then it will not
fail the card: res109's single frame is the literal uid `0x8B3D` (res110, a
type-1 sprite) and it resolves in both worlds. The device's failure must
therefore be about the *sprite data* being unavailable at that moment --
`FUN_1000_1278`'s `FUN_1000_606e` resolving the first frame's **far pointer**
-- i.e. a resource-*load* state, not a classification the port can express
today. That is the real remaining work for this item.

## 12. The reveal path is correct: 94.8 % once the card is not created at load

2026-12-08, after the record port. §10 predicted "if the card object does not
exist before 113 runs, the reveal works"; §11 confirmed the card is absent on
the device and `findings/create_gate.md` showed the cause cannot be derived from
the content. This section measures the port's reveal path directly, by taking
the load-time create out of the *content* instead of the engine.

**The experiment needs no code change.** Script 93's last record is a 4-byte
`tag 0x0002, word 0x0688` (the variable that holds handle 109). Pointing it at
an unused variable (`0x0688` -> `0x0000`) makes the load-time create resolve to
handle 0, fail `RESGETTYPE`, and create nothing — exactly the state the device
shows — while leaving every other script and the reveal untouched:

```
$ cp "$JUNGLE_DATA/JUNGBUGD.BIN" /tmp/BUGD_nocreate.BIN
   # res93 is 77 bytes at file offset 0x4D6AB5; patch its last word
   # (0x4D6AFE) from 88 06 to 00 00
```

Measured with `tools/compare_frames.py --allow-unexplained` (the refs carry the
guest's white pointer arrow, 73 pixels, which is not a container colour):

| engine frame | reference | coverage | exact match |
|---|---|---|---|
| pre-roll, card created at load (shipped) | `t00` / `t04` | 100.8 / 101.0 % | **59.0 / 58.6 %** |
| pre-roll, `0x0688` -> `0x0000` | `t00` / `t04` | 100.7 / 100.9 % | **93.0 / 92.6 %** |
| `--script 113 --ticks 300`, shipped | `t11b` (settled card) | 100.5 % | **67.3 %** |
| `--script 113 --ticks 300`, `0x0688` -> `0x0000` | `t11b` / `t25` | 100.6 % | **94.8 %** |
| as above | `t11a` (card mid-slide) | 100.3 % | 60.0 % |

Three things fall out.

* **The card page is right.** With no load-time card, `108(0,1)` hides the
  intro's objects, `101(109)` creates the card *after* the hide, the four
  `91(109, …)` records append and the paper slides from `y = -437` to `-43`
  (box `(93,0,547,393)`, 27 objects, 8 drawn) — 94.8 % against the device's
  settled card, which is the same number as the pre-roll and leaves nothing
  card-specific to fix.
* **The shipped-content score is lower for a *structural* reason, not a
  rendering one.** Comparing the shipped scene against `t11b` (67.3 %) compares
  "card still hidden from the load-time create" with "card visible": the object
  exists, so 101 is a no-op and the record block is inert. `t11a` (mid-slide)
  scores 60.0 % for the same reason.
* **The whole Bug Drop gap is that one create.** Nothing else moves when it is
  patched out: the pre-roll, the reveal and the settled card all land in the
  93-95 % band the menu already reaches.

**What the port still needs** is a way to *not* create that object at load. The
mechanism is a failed `RESLOADRESOURCE` (I/O or 16-bit heap) and nothing in the
content selects it (`findings/create_gate.md` §3-§5), so it is a documented
divergence or a heap model — not a resolve test. The two frames above are the
number to gate either one on: **93.0 % pre-roll, 94.8 % settled card.**

## 12. The screen after the patched entry is the logo chooser, and it ticks (2026-12-08)

Section 8 recorded that dismissing the card advances the device to
`PLAYER CHOOSE YOUR LOGO`. That is also where the **patched-entry** boot lands
(`findings/debugger.md` 3d: the menu stream's `0xC40` record replaced by
`01 00 EF 8A 00 01 D1 8A`, i.e. `res32(2)` called directly): the direct call
skips the rules card and drops straight into the logo chooser.

Measured on dosbox-y (the debugger instrument, `tools/dbxy_ctx.py`):

| t | state | objects (`ctx+0x87C`) |
|---|---|---|
| menu, vanilla content | the sign menu | **51** |
| ~30 s after the menu, patched | logo chooser, curtains closed | **22** |
| 6 s later, same screen | same | **22** |

Two things follow, and both correct earlier notes:

* **"The pre-roll freezes on its first frame" is wrong on both counts.** The
  screen is the logo chooser (one step *past* the card), and the guest keeps
  ticking there: over 6 s the walk cursor moved 2278 -> 2268 and 36 bytes of the
  context changed (the animation timers at `ctx+0x24..0x32`, two object fields),
  while X11 captures 7 s apart differ in ~800-1100 of 307,200 pixels -- the same
  idle animation the menu runs. Nothing is stuck; the screen is **waiting for a
  player choice**, exactly like the card in section 8.
* **The count cannot separate "pre-roll" from "logo chooser".** Both are 22;
  22 vs 28 is *no card* vs *card*. This path never builds the card (F1 on this
  screen changes nothing either), consistent with section 9's finding that the
  card builder is the pre-roll/step-machine path that a direct `res32` call
  skips.

The palette in that state is JUNGBUGD's (`229/229` entries byte-exact at
`ctx+0x462`), so the scene really is Bug Drop's -- the container swap on the
scene switch works, and it is observable without the oracle.

## 13. The no-input path never builds the card; F1 gives +4, the oracle said +6 (2026-12-08)

Sampled with `tools/dbxy_ctx.py --watch` through a whole patched-entry boot
(`res32(2)` at the menu stream's end, `findings/debugger.md` 3d/3g), one count
every 2.5 s:

| t (s) | count | palette vs JUNGBUGD | state |
|---|---|---|---|
| 121.8 | 52 | 8/229 | menu (oscillates 51/52) |
| 162.3 | 22 | 229/229 | scene switched; `end = 2260 + 2*22` |
| 162.3 .. 221.7 | 22 | 229/229 | pinned for a minute |

So the direct entry reproduces the switch and the pre-roll but **never runs the
card builder** -- the assembly is not "created and hidden" here, it is simply
never created. That is consistent with section 9's reading (script 113 is the
reveal *builder*, reached from the step machine / `F1`, not from `res32`).

`F1` during that pre-roll builds the card on dosbox-y exactly as on the oracle,
but the count goes **22 -> 26 (+4)** -- confirmed by dismissing it: `Esc` traces
`26 -> 23 -> 22`, so the build adds 4 and the dismissal removes the same 4 (23
is a mid-dismissal transient). The oracle's *intro reveal* measured **22 -> 28
(+6)**, and the port's own `113 -> 95 -> 114` chain adds **five**. The frames
agree (paper, banners, both key tables, four buttons), so this is not about what
is drawn:

| path | objects added | measured where |
|---|---|---|
| device, `F1`/script 113 builder | **+4** | dosbox-y, build *and* dismiss traced |
| device, the intro's own reveal | **+6** | oracle, section 11 |
| the port's `113 -> 95 -> 114` | **+5** | `--script 113` in the port |

The object table *is* decodable now (`findings/sprite_object_struct.md` "the ctx
walk": the list entries are DGROUP offsets, so the array sits at `DGROUP:base`,
0x4A bytes into a window that starts at ctx -- the old "duplicated entries" were
that off-by-0x4A read). Comparing the pre-roll set with the card set gives the
answer to the +4-vs-+6 question: the build is **+6 objects, -2 objects, +4 net**.

```
added (from the card dump)           key     rect (L,T - R,B)
  1b70   29000   -226,-239 - 228,154   the paper
  1d7c   29000    -74,-148 -  86,-110   the RULES/KEYBOARD banner
  1de0   29000   -142, 78 -  -96,101    button
  1e44   29000    -95, 78 -  -49,101    button
  1ea8   29000    -22, 78 -   24,101    button
  1f18   29001   -140,-111 - 140, 46    (banner strip)
removed (from the pre-roll dump)
  1a38   19000   -198, -49 - 199, 50     full-width intro object
  1c3c    1000    167,108 - 192,144     small object, bottom right
```

So **the device's card build is 6 objects, not 4**; the +4 was the net of two
*different* events. **Correction (same day): the two "removed" objects are not a
card teardown.** The card chain (`113 -> 95 -> 96/108/66/70/64/15/51/52/103/42/
76/86`) contains **no CREATE-obj / DESTROY-obj record at all** and no builtin
`102` call, the two objects carry different group keys (19000 and 1000) from the
card's (29000/29001), and the port's own 113 run removes nothing while still
matching the device's card frame once the paper exists. They were intro
progression between the two dumps (which came from different boots), not part of
the build.

The real gap was one object: **the paper**, which the port created at *load*
(script 93's `CREATE-obj`, the divergence of `findings/create_gate.md`) so the
reveal's `101(109)` was a find-no-op and the hidden paper never slid. With the
load create refused one-shot (`jg_dump_frame --refuse-create 109`, §7 there),
`--script 113` now draws all six -- paper at rest `(93,0,547,393)` -- and the
frame matches `refs/JUNGBUGD_f1_card.png` at **95.8 %** instead of 67.5 %.

The two dumps came from separate boots (the pre-roll one could not be sampled
again without stopping the guest mid-boot -- see `findings/debugger.md` 3h), but
the other 20 offsets are identical between them, so the sets are comparable.

Two operational notes: the `ctx+0x882` word that earlier notes call a frame
counter toggles 0/1 with the card at rest, so it is a flag; and entering the
click chain by patching the stream to call `res551(<uid>)` does **not** work --
`res551` alone is not a click (`findings/debugger.md` 3g).
