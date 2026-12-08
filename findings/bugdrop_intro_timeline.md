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

`res571` is the trigger: `IF v13b1 <= 5 -> 112(v13fe); post(0x8B40); return 1`,
called as `571(0)` from `res2756`/`res2763` (the pause/attract path). `v13b1`
is 1 at load (`res559` sets it), so the guard passes.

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

## 5. The intro director is object 20 / behaviour res1174

`res1174` (6310 bytes) is bound to object 20 (handle 0x494 = res1172, bank
res494) by a tag-0x05 record inside its own first bytes, and it walks the intro:
kind-0x14 wrappers at the top run a 24-byte tag-0x10 record, an audio record
(uid 0x933e), a kind-0x0d, and a tag-0x05 that creates object 0x8ee6 with
behaviour 0x8ee8. Everything after that is a long run of kind-1 (10-byte
"wait") and kind-2 (14-byte) records.

**The kind-2 records in this resource name object uids, not bank frames.** The
port's kind-2 handler reads each of the up-to-four uids as a *frame index of the
object's own type-15 bank* (`ops.frame_sprite(o->res1, frame)`); here they are
`0x8b3c` (the card), `0x8b3d` (the paper sprite), `0x8b44`..`0x8b48`, `0x8b36`
.., i.e. an ordered *draw/visibility list* for the card assembly, with the
record's `target` word pointing at the next behaviour resource
(`0x8b22` = res83, `0x8c70` = res417, ...). Resolving them as frames of res494
fails, so the engine advances immediately and races through the table — the
intro's whole sequence collapses into tick 0, which is exactly the "nothing
animates" symptom in the first note.

Open: whether kind 2 has two meanings (bank frames vs object lists) or the
engine's model is wrong for both. The distinguishing evidence is JUNGMAIN
res72 (the waterfall), where the uids *are* bank frames of the object — so the
handler has to tell them apart (a uid whose target resource is type 15 with its
own bank vs a type-1 sprite uid).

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

So the card's paper, banner, text, buttons, rods and position are all correct;
the two heads are separate objects created by a path that is still missing
(not script 116 -- calling it too changes nothing), and one button's frame
index is off. Neither is the card-object model.

## 7. Next steps

1. Teach kind 2 (or a new behaviour kind) to draw an *object list*, so object
   20's table can drive the intro; check it against the t00/t04 captures.
2. Find the hide step for the text/buttons, or the real reveal trigger for
   script 113 (`res2756`/`res2763` are the pause path; the attract path should
   reach `571(0)` on its own).
3. Then the reveal: object 0 from y = -437 to -43 over ~0.4 s, then the text
   and buttons.
4. Find the creator of the two heads over the card's top edge.
5. Re-run the tick sweep against the five timeline frames instead of the
   single final-card capture; the pre-roll frames are now the more valuable
   gate because they are 11 of the intro's 12 seconds.
