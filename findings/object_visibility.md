# Object visibility: `+0x4E` is the draw gate, and creation does not set it

2026-12-08. Follow-up to `bugdrop_intro_timeline.md`: the Bug Drop card is
created at load but the device withholds it for 11 s. This note answers "what
makes an object drawable", measures the three candidate creation rules against
the oracle, and records why the port keeps the rule it has.

Every address is `segment:offset`, JUNGS01 unless marked JUNGLE. The
decompilations are from the same Ghidra projects the rest of the notes use
(`JUNGLE.EXE`, `JUNGS01.DLL`); the offsets below are stable and re-derivable.

## 1. The draw gate is `obj+0x4E`, and it is not the creation default

`FUN_1000_36a2` (`1000:36a2`) is the "paint this object" helper: it clears
`+0x4F`, honours the `+0x51` redraw request (via `FUN_1000_63ee`), erases the
previous rect (`FUN_1000_3498`), blits the current one (`FUN_1000_3712`) and
caches the rect. Its first act is a bail-out:

```c
void FUN_1000_36a2(obj) {
    obj[+0x4F] = 0;
    if (obj[+0x4E] == 0) return;      /* 1000:36a2-36b0: nothing is painted */
    ...
}
```

`+0x4E` is the byte `S_063` (`1000:66f0`) returns — the "object status"
builtin 68 reads — and `S_025` (`1000:3970`) clears it on hide/stop. So
"status" and "drawable" are the same bit.

Three separate concerns use three different bytes, which is why the port
needed all three flags:

| byte | setter | meaning |
|---|---|---|
| `+0x4E` | `S_043` (`1000:3a9e`), kind-2 composite (`FUN_1000_0d3c`), behaviour type 1 tick (`FUN_1000_35cc`) | **drawable / on screen** (this note) |
| `+0x5B` | `S_011` (`1000:6590`) | behaviour enabled — `S_001`'s loop skips objects with 0 |
| `+0x5C` | `S_072` (`1000:672e` → `FUN_1000_60f0`) | pause/hide; also freezes the animation clocks |

`S_001` (`1000:0024`), the per-frame object loop, gates on `+0x34`
(behaviour block present), `+0x5B` and `+0x5C` — **not** on `+0x4E`:

```c
if (obj[+0x34] == 0 || obj[+0x5B] == 0 || obj[+0x5C] != 0) skip;
else { FUN_1000_4b16(obj); FUN_1000_6130(obj); FUN_1000_45b2(obj); }
```

so ticking and drawing are independent, and an object can tick for ever
without ever being painted.

## 2. `+0x4E` is set by `S_043`, from the per-frame dispatcher

`S_043` (`1000:3a9e`) is two lines that matter:

```c
if (obj[+0x4E] != 0 && obj[+0x44] == frame) return;   /* already painted */
obj[+0x4E] = (obj[+0x40] /* frame count */ == 0) ? 0 : 1;
```

`FUN_1000_4b16` (the 22-kind per-frame behaviour dispatcher) calls it for every
object it is handed, at `1000:5734`, with the record's `+2` word. That is the
only general setter: **carrying a behaviour is what makes an object drawable**,
and only once the object has at least one frame. The other setters are
kind-2's composite evaluation (`FUN_1000_0d3c`, `1000:0952`), the
behaviour-type-1 tick (`FUN_1000_35cc`, `1000:4352`), and `FUN_1000_5cb6`
(behaviour 0x11) — all of them also behaviour-driven.

## 3. Creation leaves `+0x4E` at zero

Tag 0x02 → `FUN_1008_669c` (type dispatch, `1008:669c`) → type 15 →
`FUN_1008_5e9a` (`1008:5e9a`):

```c
iVar8 = resolve(uid);                    /* handle */
piVar9 = FUN_1008_666a(iVar8);            /* descriptor entry */
if (piVar9[2] == 0) {                     /* not instantiated yet */
    FUN_1008_6978(uid);                   /* load the type-15 payload */
    payload = *piVar9;
    payload[+4] = payload[+2];            /* count, copied in place */
    init = *(u32 *)(payload + 0x0C);      /* initial uid (see §5) */
    obj  = S_009(0, 0, resolve(init));    /* JUNGS01 1000:15b0 */
    if (obj != 0) {
        S_034(0x1110, handle);            /* obj+0x3C = uid  */
        S_058(0x1110, payload[0x13], payload[0x0F]);  /* obj+0x5D/+0x5E */
        if (payload[0x12]) { FUN_1008_5e38(payload, entry[1]); ... }
        ok = FUN_1008_5fdc(payload[0x10], payload[+4], payload + 0x14,
                           entry[1], obj);   /* build the frame array */
        if (ok) { entry[2] = obj; S_011(0x1110, 1); }   /* +0x5B = 1 */
        else FUN_1008_56c2(...);                          /* destroy again */
    }
}
```

`S_009` (`1000:15b0`) is the sprite-object constructor:

```c
int S_009(group, sprite_ofs, sprite_seg) {
    obj = FUN_1000_10c8(sprite_seg);      /* 0x5F-byte LOCALALLOC, zeroed */
    if (!obj) return 0;
    if (!(sprite_ofs == 0 && group == 0)) { /* bind a sprite: never for 5e9a */ }
    return obj;
}
```

so the object is a zeroed allocation whose only initialised field is `+0x38`
(the group id, from `FUN_1000_10c8`'s argument) — `+0x4E` stays 0, `+0x5C`
stays 0. `FUN_1008_5fdc` then appends the frame list (`S_003` → 
`FUN_1000_1278` computes the box from the first frame's sprite header), which
can fail and make the whole creation unwind, but it never touches the status
byte. Tag 0x05's handler `FUN_1008_a312` is no help either: its flag argument
calls `S_025`, i.e. it *clears* `+0x4E`.

So, structurally, **a freshly created object is not painted; it becomes
paintable on its first behaviour tick** (or when a composite evaluates it), and
an object with no behaviour is never painted at all.

## 4. What the device shows, and the three candidate rules

JUNGBUGD's card (`uid 0x8B3C`, handle 109, one frame = sprite `res110`) is
created by script 93 at load:

```
+0x003d STMT   &v0688 109 = ;
+0x0049 CREATE-obj v0688            ; tag 0x02, 4 bytes: 02 00 88 06
```

and given **no behaviour** — the port's object table shows `beh 0` for it at
every tick, and a structured walk of every type-9/14 record in the container
finds the handle variable `v0688` exactly once (script 93) and the literal
`0x8B3C` in no record operand at all. (`0x8B3C` *does* appear in type-13
fields — `res1049`'s kind-1 windows and `res1174`'s kind-2 part lists — but
there it is the **frame-uid** form `0x8ACF + 109`, i.e. frame 109 of the
object's own bank, not the card object. Same encoding, different meaning; see
`bugdrop_intro_timeline.md` §5 for the correction.)

Under §3 that is the whole story: no behaviour ⇒ `+0x4E` stays 0 ⇒ never
painted ⇒ the device shows curtains for 11 s. Measured against the device's
`JUNGBUGD_intro_t00.raw.bin` (≈0.45 s after the switch) and `_t04` (curtains
parted), three port states:

| port state | t00 | t04 | t11b (card at rest) |
|---|---|---|---|
| as shipped (objects visible at creation) | 59.0 % | 58.6 % | 73.3 % |
| object 0 hidden by hand | **93.0 %** | 92.6 % | — |
| every object created hidden | **93.9 %** | **93.6 %** | 61.1 % |

and the *only* object that matters at load is the card: it paints 108,564 of
the port's 307,200 pixels (`--per-object`), i.e. 11 s of intro in one sprite.

## 5. Correction: `payload+0x0C` is the group id, not an initial sprite

`scene_viewport.md` §5 reads `FUN_1008_5e9a`'s `+0x0C` word as an initial
sprite uid and the creation gate as "an out-of-range handle makes `S_009`
fail". The decompilation above says otherwise:

* the field is read as a **dword** at `+0x0C` and resolved through the uid
  table exactly like a handle word (`< 0x159F` ⇒ variable slot, else
  `uid + 0x7531`);
* the result is `S_009`'s *third* argument, which `FUN_1000_10c8` stores at
  `obj+0x38` — the object's **group id** (`S_044` writes the same field);
* `S_009` cannot fail for a bogus handle: it only fails when the allocation
  fails or the object table (250 entries) is full.

So the empirical rule now in the engine ("reject `0xFFFF`, keep everything
else") is a proxy, not the mechanism. What *can* fail is the **frame array**:
`FUN_1008_5fdc` → `S_003` → `FUN_1000_1278` loads the first frame's sprite
header and returns 0 when that fails, and `5e9a` then destroys the object. A
future session should port *that* condition and drop the `+0x0C` gate.

## 6. Why the port still creates objects visible

Landed-and-reverted experiment (both directions measured, 2026-12-08):

1. **Creation hidden + `S_043`-equivalent on the behaviour tick.** BUGD
   reaches 93.9 %, and JUNGMAN after one tick is *better* than today
   (tick 2: 95.7 %, tick 22: 95.9 % vs 95.6 / 95.8 shipped). But
   (a) the tick-0 frame drops to 91.8 % — the oracle gate's "menu at load"
   case compares a frame that has not been presented yet, and (b) the
   shipped content disagrees: `JUNGOPTIONS` `res69` binds the option items
   with the guard
   `IF expr[68 v1400 callfn(argc=1)]` — *builtin 68 = `S_063` = `+0x4E`* —
   and then calls `res68`, which is what installs their behaviour
   (`90 obj 1 …` / `90 obj 8`). With `+0x4E == 0` at load that guard takes
   the other branch and 7 script calls disappear per page switch
   (107 → 100 in `test_scene`'s corpus pin). The content therefore expects
   **status ≠ 0 for a freshly created object**, so making the status byte the
   creation default is wrong in the general case, whatever it does for the
   card.
2. **Creation hidden + `S_043`-equivalent on the behaviour bind** (i.e. also
   at `S_039`'s tail): the menu returns to 95.7 % at tick 0 and BUGD keeps
   93.2 %. `JUNGOPTIONS` is unchanged (its items have no behaviour at that
   point), so the content objection stands.

Both experiments were reverted; `ctest` is 20/20 on the committed tree.

## 7. What this leaves open (F1 probe run: 113 is the reveal)

F1 during the pre-roll makes the **full RULES/KEYBOARD card appear at once**
(frames in `$ORACLE_DIR/refs/JUNGBUGD_f1_before.png` / `_f1_card.png`, detail
in `bugdrop_intro_timeline.md` §9). So:

* `res63`'s `VK_F1 -> uid 0x8B40` slot is the card's **reveal builder**
  (script 113 -> `95(4,114,0,0,1,7,6)`), not a hide;
* the pre-roll really has **no card at all**, so the port is wrong in a
  different place than §3 alone suggests: the port's own run of script 113
  lands at `y = -437, hid = 1` (the 2026-12-07 boot-call experiment), while
  the device lands at the card at rest. **The port's 113 -> 95 -> 114 chain
  diverges**, and that is the next concrete thing to fix -- it is testable
  without the oracle by diffing against `JUNGBUGD_f1_card.png`;
* the F1 card sits ~16 px lower than the intro's own 11 s reveal (paper rows
  85..355 vs 69..345 in `JUNGBUGD_intro_t11b.raw.bin`), so the help path and
  the intro path are not quite the same placement.

What is *not* settled is how the device's 11 s reveal is scheduled: the card
must be created by something the port also runs (script 93 at load, or 113 at
reveal), and the 11-second gap still has no identified trigger. Recorded
options, in order of cheapness to test: dump the port's 113 chain with
`JG_TRACE_TAGS=1` and compare its moves with the device's rest position;
then look for a tag-0x13 timer that calls 113 (none of the 83 shipped timer
records names `0x8B40`, but a computed uid would not show up in that census).

## 8. Reproduce the decompilations

The Ghidra projects are `$JUNGLE_DATA/ghidra-project` (JUNGLE.EXE, name
`JungleGames`) and `$JUNGLE_DATA/JUNGS01.DLL_ghidra` (JUNGS01.DLL). The MCP
server was holding a stale lock from a killed session (2026-12-08: two
`ghidra-mcp` processes from earlier sessions held it; `kill` plus removing
`JungleGames.lock`) and a direct pyghidra call is quicker anyway:

```python
import pyghidra; pyghidra.start()
with pyghidra.open_program('/home/evan/Games/Jungle/JUNGS01.DLL',
        project_location='/home/evan/Games/Jungle/JUNGS01.DLL_ghidra',
        project_name='JUNGS01.DLL_ghidra', analyze=False,
        nested_project_location=False) as api:
    prog = api.getCurrentProgram(); fm = prog.getFunctionManager()
    from ghidra.app.decompiler import DecompInterface
    from ghidra.util.task import ConsoleTaskMonitor
    d = DecompInterface(); d.openProgram(prog)
    fn = next(f for f in fm.getFunctions(True) if f.getName() == 'S_009')
    print(d.decompileFunction(fn, 90, ConsoleTaskMonitor())
            .getDecompiledFunction().getC())
```

Run it with the ghidra-mcp venv (`GHIDRA_INSTALL_DIR=/opt/ghidra
~/.local/share/pipx/venvs/ghidra-mcp/bin/python`). `S_001`'s loop, `S_043`,
`FUN_1000_36a2`, `FUN_1000_4b16` and `FUN_1000_45b2` are all in JUNGS01;
`FUN_1008_5e9a`, `FUN_1008_5fdc`, `FUN_1008_669c`, `FUN_1008_a312`,
`FUN_1008_c724` are in JUNGLE.EXE.
