# Bug Drop's intro — first measurement against the device (2026-12-07)

The per-minigame lane (TODO `L7`) starts with Bug Drop, "closest" on the menu
evidence. This is the first side-by-side measurement of its intro screen, and
the two things it already says are wrong.

## 1. Capturing the device's minigame

Same input recipe as the menu click (`findings/oracle.md`): pin the pointer
away from the menu, drain ~10 s, one scaled move onto the item, drain ~10 s,
**one** click, then watch. The device switches scene **4.8 s** after the click
(reproduced three times), and the metronome is stable enough to time captures
from it.

A click that is sent before the pump has drained is silently coalesced — the
first attempt here produced "no scene change in 20 s" and the identical click
4 minutes later worked. The retry script (4 clicks, 10 s drains) is the
practical form while the device stays up.

Three captures were taken with the oracle's raw frames:

| file | when | content |
|---|---|---|
| `JUNGBUGD_0/1/2` | +1 / +2 / +4 s after the scene change | curtains parting, Timon in the gap; the frame changes by 2.8k then 6.5k px, i.e. the intro is animating |
| `JUNGBUGD_card` | ~1 min in | the **RULES / KEYBOARD** card fully unrolled: orange paper, text block, OK/arrow buttons, Timon and Pumbaa over its top edge, score counters `0 L 1` in the corners |

The card is the object that looked "extra" in the engine: JUNGBUGD object 0
(`uid 0x8B3C`, handle `0x6D`, res `0x6D`, type 15) with box (93,43)-(547,436).
It is real — the device draws it too, just *later* (it unrolls).

## 2. What the engine does

`jg_dump_frame JUNGBUGD.BIN --ticks N` renders **the card's final state
immediately** and then never changes: frames at ticks 0, 30, 60, 90, 120, 150,
180, 210, 240, 300, 400 and 600 are byte-identical (the only variation in the
comparison is the reference moving). Script calls stop after 85 (at ~tick 30);
the last call is `res34(2783, 2782)`, which is only an audio helper.

Scores against the two device phases:

| reference | exact match | coverage |
|---|---|---|
| `JUNGBUGD_0` (pre-roll, +1 s) | 64.9 % | 100.3 % |
| `JUNGBUGD_card` (unrolled) | **73.6 %** | 100.5 % |

So the content is roughly right and the *phases* do not line up: the device
spends seconds unrolling, the port paints the end state at tick 0.

## 3. The two concrete gaps

**(a) The card's text is missing.** The engine's card is blank orange paper
with Timon's head over it; the device's has the rules text and the OK/arrow
buttons. The engines' object table at tick 30 has 21 objects and `drawn=8`, and
several objects have a *valid anchor but an empty box*:

```
  1 8ca9    1da  1da   15   246    45   1   0    0 -          0 (0,0,0,0)
 10 93d4    905  905   15     0     0   1   0    0 -          0 (303,225,336,255)
 18 938a    8bb  494   15     0     0   1   0  495 -         28 (313,228,380,287)
```

The first reading of these empty boxes was "`resolve_sprite` failed", but that
is **not** what they are: rendering object 1 alone (`--only 1`) gives it a small
box, (558,4)-(573,26) — a score digit, and one of its type-15 frames names a
type-10 hot-spot override (res 475 -> sprite 975, hot (0,-270)), which resolves
fine. Why the same object reports an empty box in the full render is unexplained
(possibly the dirty-rect pass' per-object rect) and is **not** where the card's
text is. The text is simply not part of any object the port creates.

**(b) Nothing animates.** Object 18/19 carry behaviour blocks (`beh 495/496`)
and frame 28, yet the rendered frame never changes and no script runs after
tick 30. Either the behaviour tick is not reached (the walker stops on a record
kind the port treats as inert) or the animation is behind the card and the card
never moves. The device's intro is clearly driven over several seconds, so the
chain that drives it is missing or stalled.

## 4. The card's text is type-15 bank 2777

Rendering the large sprites in the container identifies it:

| resource | content |
|---|---|
| 54 (424x176) | the "BUG DROP" title banner (stored mirrored; the object flips it) |
| 110 (454x393) | the card's blank paper — the only frame of bank 109, i.e. object 0 |
| 122 (224x148) | the "RULES" banner |
| 2778-2781 (≈280x155) | the four rules-text variants (keyboard/joystick, 1/2 players) |
| **2777** (type 15, 6 frames) | the text object's bank: frames 0-3 = the four text variants, frame 4 = 122, frame 5 = the button row |

So the card's text is an *object* whose type-15 bank is 2777. It is **not** in
the port's object table. **Correction (2026-12-07): `0x9280` is not that
object's uid.** `0x9280` is a *type-10 hot-spot override* uid: the engine
builds those as `0x8ACF + resource index`, so `0x9280` is res1969 (which
points at sprite 0x8DAB, a 159x143 figure). It appears in `res1964`'s frame
list, i.e. a completely different animation. The text object's uid would be
`2777 - 0x7531` (wrapping) = **`0x95A8`**, which is why a literal-word scan
finds nothing: the scripts never name it, they pass the *resource index*
2777 through `callscript` arguments. Finding who creates uid `0x95A8` is
the concrete next step.

Note the text sprites are stored **mirrored**, so whichever object draws them
must set the flip byte (`obj+0x3A`); the port's `mirror` field is the analogue.

## 4a. The actual creator path: `res988 -> 559(2, 2777, 6)`

BUGD `res988` (run at load from `res0`) is:

```
+0x0000  STMT  559 2 2777 6 callscript(frame=0,argc=3)   ; res559(2, 2777, 6)
+0x0016  STMT  2739 callscript(...)
+0x0023  sprite ...
```

`res559` starts with `v13ae = v13fe` (arg0 = 2) and then a **tag-0x4E switch**
on `v13ae`: five cases, and case 2 is the one that runs. It allocates two uid
buffers (0x817f and 0x8187, 13 and 14 words) and exits. The rest of `res559`
then runs unconditionally: `111(2777, 6)` stores `v068b = 2777`,
`v068c = 6`, `v068d = 0`; scripts `113` and `116` are the consumers that
`builtin 90`-append a behaviour to the object named by `v068b` rather than
creating it outright (`res116`: `90 v068b 1 v068d v068d 0`).

The port skipped the 0x4E switch entirely before 2026-12-07 (see
`findings/scene_switch.md` §5); it now runs it, which adds six script calls
and one hidden object at load but does not yet paint the card text. That means
the 113/116 chain is still not reached -- they are called from a path the port
does not model, and the next step is to find the caller of the script uids
`0x8B40` (113) / `0x8B43` (116).

## 5. Next steps

> **Superseded 2026-12-07 by `findings/bugdrop_intro_timeline.md`**, which
> drives the live oracle through the whole intro: the card is absent for the
> first 11 s and slides in at the end; script 113 builds the card assembly
> (measured: pre-roll 64.9 % -> 92.3 %) and the director is behaviour
> `res1174`, whose kind-2 records name *object* uids rather than bank frames.
> Steps 1 and 3 below are answered there.

1. The caller of script 113 is the event queue: `res571(0)` posts uid `0x8B40`
   (tag 0x1E) and `res63` binds `VK_F1` to it. `res116` starts with a `0x4E`
   block and `res113` is two records.
2. Trace the behaviour tick for objects 18/19 (`JG_TRACE_BEH=1`,
   `JG_TRACE_TAGS=1`) over 200 ticks and find where the chain stops; compare
   with the two type-13 payloads bound to them (res 495/496). Object 20 is
   now bound to behaviour 0x496 (6310 bytes) and moves; 18/19's blocks are
   only 10 bytes each, so they are guards, not movers.
3. The card is 43 px too low: the reference's paper spans y 69..345 at the
   same x range (143..486) as the engine's 112..388, i.e. the sprite is right
   but the object's y is 43 px off *and* the port paints it at tick 0 while
   the device unrolls it over seconds. Both point at the intro's animation
   chain, not at the sprite.
4. Resolve the remaining empty-box objects: print `res1`/frame for objects
   1..16 and the type-15 header of each (frame count, frame uids) — an object
   whose bank is empty at load is a creation/binding gap, the same class as
   the menu's "creation gate".
5. Re-capture the device once the port advances, so the comparison is
   phase-matched (the gate should sweep engine ticks against a device capture
   taken *at the card*, as `oracle_gate.py` does for the menu).
