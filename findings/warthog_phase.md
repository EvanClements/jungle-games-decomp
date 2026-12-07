# The warthog's phase: `v0022` has no writer, and the pose is a cadence bug
(2026-12-07, analysis; verified instruction-by-instruction)

This supersedes the "host-set `v0022`" premise in `TODO.md` B2 and the three
`[note]` warthog items. Everything below is read off the shipped image
(`JUNGLE.EXE` and the four DLLs) and the 7L containers; nothing was taken from
the earlier notes on trust.

## 1. The two variables, at their real addresses

The script variable table is word-indexed, and the resolver proves it
(`1008:01f0`, flat `0x13d0`):

```
mov  bx,di        ; uid
shl  bx,1         ; 2*uid          <-- a byte address = 0x151E + 2*uid
add  bx,0x151e
mov  cx,[bx]
```

| var | uid | address | value in the image |
|---|---|---|---|
| `v0022` | 0x22 | **`DS:0x1562`** (0x151E + 2·0x22) | 0 |
| `v0024` | 0x24 | **`DS:0x1566`** | 0 |

The old note's `0x1540` / `0x1544` are the one-byte-per-uid arithmetic and are
never touched: the whole 1008 code segment contains **zero** operands of
`0x1540`, `0x1544`, `0x1562` or `0x1566`, and DGROUP is zero from `DS:0x14E0`
to `DS:0x159F`. Nothing pre-loads either slot.

## 2. Nothing writes `v0022` — the intended writer is missing from the build

- **No script writes it.** A byte scan of every type-14 and type-9 record in
  all 13 containers for the store pattern (`push &v0022` … `store`) finds
  **0** hits. Every real `v0022` reference is a read: res543 (three compares),
  res578 (the switch), res551/res558/res559/res568/res1454/res1903/res49
  (compares), res60/res544/res543/res1557/res1900 tag 0x22 counters are
  `v0011/v0027/v0028/v002A/v0032,v0033` — never `0x22`.
- **The host writer is dead code.** The only intended writer is the container
  library's `RtLibInit`: `FUN_1008_52a0` (the `LoadLibrary` wrapper at
  `1008:5319`) builds a 12-word context (`FUN_1008_5130`, which hands
  `DS:0x151E` to the library as a far pointer at `ctx+8/+0x0A`) and calls
  `GetProcAddress(hLib, "RtLibInit")` — the `0x6E` in the earlier note is the
  **string offset** of that name (`DS:0x006E`, file `0x146CE`), not ordinal
  110. `RtLibFree` sits at `DS:0x0064` (file `0x146C4`).
  **`grep -a RtLib` over `JUNGU01.DLL`, `JUNGA01.DLL`, `JUNGS01.DLL` and
  `JUNGR01.DLL` returns 0 matches** (their export name tables are plain text,
  so a name export would be visible), so `GetProcAddress` returns NULL, the
  `je` at `1008:5333` skips the call, and the table keeps BSS zero.

**Consequence.** `v0022` is 0 in the shipped build, so res578 always takes its
`0` case (`call res1000`). The values the content is written against are
exactly the switch keys: `0, 1238, 1403, 1404, 1405, 1406, 1536, 1549`,
`default → 556(v0022)`; none of them ever occurs. **Do not model a host
default for `v0022`.**

`v0024` is different: BSS zero too, but heavily script-written (res551
`&v0024 = v13FE`, res536..542 → 583/585/588/591/594/597/600, res1002 → 588,
plus res533 and the minigames). It is the *step id*, entirely the shipped step
machine's business.

## 3. res578, verified record by record

`parse7l.py dis --res 578 JUNGMAIN.BIN` (180 bytes, 16 records):

```
+0x0000  tag 0x2B switch(v0022): table +0x84 (8 x 6 B), default +0x64
+0x33    tag 0x05  object 0x9049 -> behaviour *v0022*      <-- not a create
         tag 0x05  object res1447 (0x9076) -> behaviour res1448 (0x9077)
         &v0023 = 1448
+0x53    call res1000()                                    <-- the v0022 == 0 case
+0x64    call 556(v0022); &v0023 = v0022                   <-- the default
```

Two corrections to the old note: the `1403..1406` branch does **not** create
res1447 (tag 0x05 is the `S_039` *binder*, i.e. replace; res1447's object is
created by `res546 +0x10: 02 00 76 90`, from the 10 s timer chain), and
res1000 (`02 00 e8 8e`, `02 00 bb 8e`) creates res1049 **and** res1004, which
is what makes tag 0x20's gate in res1001 pass on the `0` branch.

## 4. The reference pose is a *cadence* bug, not an anchor path

The reference's `(446,326)-(487,369)` is exactly **res579 frame 113 = res693**
(41×43, hot spot 147,108) at anchor (0,0) with the engine's own box formula
(`anchor + viewport(319,239) + hot - (dim-1)/2`):

| pose | sprite | box |
|---|---|---|
| res579 frame 112 = res692 (27×26, hot 112,133) | — | (418,360)-(445,386) — the engine at t=174 |
| **res579 frame 113 = res693 (41×43, hot 147,108)** | — | **(446,326)-(487,369) — the reference** |

So no anchor path is missing for that capture: the warthog's box is
hot-spot-driven at anchor (0,0), and `res599 +0x0a: 0c 00 cf 8a cf 8a 00 00` is
a **kind-12 immediate move to (0,0)** that pins it deliberately. Anchor motion
does exist between poses (kind 5/9/10 records; the engine shows x = -78,
y = 34 at tick 173), and res599 snaps it back.

What the engine gets wrong is that it is **on the wrong object and the wrong
bank**, and it consumes the window in one tick:

- measured (unpatched, `jg_dump_frame --objects`): object `0x8D12` holds bank
  res579 (`0x243`) and behaviour 599 at t=174, frame 112, for exactly **one**
  tick (`JG_TRACE_BEH`: `now=2784 beh=0257 off=0 kind=20`, then
  `now=2800 beh=03ed` — the object never ticks window 112..114), then rebinds
  to res1004/behaviour 1005.
- `res599` is `[… wrapper ] [kind12 → (0,0)] [win 112..114, interval uid
  0x8B4C = 125 ms] [win 115..115] [win 116..117]`; the enter body
  (`FUN_1000_6364`) must compute `count = |last-first|+1 = 3` and hold the
  window for 3 × 125 ms. The count word is `0x0000` in the resource, and the
  enter body is not being applied to records that become current right after a
  kind-20 wrapper — that is the one-tick consumption.

The `(160,382)-(236,459)` 77×78 cluster from the warm-boot burst is **not**
explained by any JUNGMain type-1 sprite at anchor (0,0): `compare_frames`'
cluster boxes are inclusive and cover only pixels both frames paint, and no
sprite or res579/res1004 kind-2 union matches that extent (±6 px). The nearest
candidates are res579 frames **117–119 = res697/698/699**
((166,379)/(166,381)/(166,382) to (236..237,453..455); the cluster's right edge
236 is res698's exactly), which are res599's third window and the next
behaviour. Deciding between them needs the capture:
`tools/pose_match.py JUNGMain.BIN --reference <capture> --box 160,382,236,459
--top 5`, then `--res 579` / `--res 1447`.

## 5. The fix list, in dependency order

1. **Tag 0x18's word order** (verified on flat `0xf986`): `type_gate(0xF,
   rec+2)`, `type_gate(0xF, rec+4)`, `e0ca(flag rec+0x0A, source rec+2, target
   rec+4)`, `7698(rec+2)` destroys the **source**, `a312(flag rec+0x0B,
   behaviour rec+6, object rec+4)` binds to the **target**, `e1c2(rec+8)` runs
   the optional script. So the literal mapping is **source@+2, target@+4** —
   the opposite of what `runtime.c` implements today (deliberately: with the
   decompiled order the oracle regressed 2004 px, see below). Shipped records:
   `res557 +0x0c: 18 00 fe 13 12 8d ff 13` (bank held in `v13FE` → object
   `0x8D12`, behaviour `v13FF`) and `res559 +0x1b4: 18 00 12 8d 76 90 79 90`
   (source `0x8D12` → target res1447, behaviour res1450).
2. **e0ca's state transfer** (the record's flag byte and the target's frame /
   rect adoption) — this plus (1) is what moves `0x8D12` onto the res1004 bank
   (frames 713/714, i.e. `res1004[56] = res713`, `res1004[57] = res714`).
3. **`jg_runtime_enable_tag20` must go away (always on).** With `v0022 == 0` the
   original always creates res1004's object, so res1001's gate always passes
   and res1002 always runs (destroy res1049, `v0024 = 588`, `557(1004, 588)`).
   The engine's 2004-px tick-0 regression that justified the flag is a symptom
   of (1)+(2), not of tag 0x20.
4. **The 10 s idle timer chain**, which is what makes the reference warthog
   appear at all: `res55 → 13(60, 10000) → res60 (tag 0x22 over res61, counter
   v0011) → entry 5 = res544 (tag 0x22 over res545, counter v0027) → res546
   (create 0x9049, create res1447/0x9076, `551(1450)`) → res559 case 596 with
   `v0024 == 1450` → the tag-0x18 above`. The capture was taken on an instance
   that had been idle for hours (`oracle_gate.py` says so), which is why the
   reference shows res1447's pose at all.
   **Partly landed 2026-12-07:** tag 0x13's word is a script uid, not an index
   (all 83 shipped timer records agree), so resolving it in `jg_scene_tick`
   makes the timer fire and starts the chain (`res12 → res14 → res11 → res63 →
   res60 → res133`, `v0011` 0 → 1, frames byte-identical at ticks 0/22/100/700).
   It stops there: nothing re-arms res12 (one-shot) and res559 does not
   re-enter res60, so `v0011` never reaches 5 and res61 entry 5 — the step that
   creates res1447 — never runs. Finding that second driver is the open half.
   See `findings/behaviour_records.md` §14.
5. **res599's kind-1 window cadence** (3 × 125 ms, count from the enter body),
   so frame 113 exists for a whole interval instead of one tick.

**Still unresolved:** which behaviour paints res1447's kind-2 `{5,6}` pose.
That payload ships in `res348 +0x46` / `res498 +0x52` (bound to object
`0x8CC0`), not in res1448/1449/1450 (which use parts `{0,3}/{1,3}/{2,3}/
{4,1,3}`); the *pose arithmetic* (sprites 696+693 at (439,326)-(487,369)) is
certain, the driver is not. Needs the capture or a live trace.

## 6. What the floors can and cannot certify

`oracle_gate.py`: tick 0 ≥ 0.948 (measured 0.9497), tick 22 ≥ 0.950,
best phase over ticks 0..120 ≥ 0.965.

- **tick 0** is nearly insensitive here: the warthog is absent from both frames;
  the fingerprint is only the object table (`0x8ee8` = res1049 and `0x8ebb` =
  res1004 exist and are visible, `0x8d12` = res579/beh 581, frame 0, empty
  rect).
- **tick 22** is the number that must move: `0x8d12` currently paints res713
  at (115,216)-(184,319) from the *wrong* bank. The comment on the floor still
  reads the shipped 0.940 because of exactly this.
- **best phase 0..120 cannot certify the fix**: frame 113 lives at t ≈ 174,
  outside the sweep. Raise it only as a shape regression, never as evidence.

Offline pins that are worth having (phase-free, no capture needed):
`res1004[56] = res713`, `res1004[57] = res714`, `res579[112] = res692`,
`res579[113] = res693`, `res579[116] = res696`, `res579[117] = res697`, and
the box formula (`res693@(0,0) → (446,326,487,369)`, `res692@(0,0) →
(418,360,445,386)`); the per-object table at ticks 0/22; `v0022 == 0`
throughout (now pinned in `test_jungmain`); the two tag-0x18 records above; and
res599's cadence.
