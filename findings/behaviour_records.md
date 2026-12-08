# The type-13 behaviour layer: records, wrappers and the kind-21 answer
(2026-12-04, Ghidra 12.2 headless on copies of the analysed projects)

This closes the question that `findings/menu_poses.md` left open ("which word
does the kind-21 record park in slot 0?") and the note in `runtime.c` that the
`DS:0x0BCE` size table "could not be recovered". Every address is
`segment:offset`; JUNGS01 unless marked JUNGLE.

## 1. The size table is initialised by `FUN_1000_4554` (JUNGS01 `1000:4554`)

The table the walker uses at `DS:0x0BCE` is zero in the file image and filled
at start-up:

| kind | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 | 10 | 11 | 12 | 13 | 14 | 15 | 16 | 17 | 18 | 19 | 20 | 21 | 22 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| size | 10 | 14 | 2 | 2 | 30 | 8 | 10 | 2 | 22 | 8 | 6 | 8 | 4 | 4 | 8 | 6 | 4 | 4 | 2 | 4\* | 14 | 12 |

These match `tools/parse7l.py`'s `TYPE13_SIZES` exactly (the 7L walker was
right), with one clarification: **kind 20 (0x14) is variable-length** — the
word at +2 is the total record size, and both the walker and `43be` treat it
specially, so the table's "4" is only a fallback. Value 14 at kind 21 is why
`FUN_1000_43be` stages 7 words of a kind-21 behaviour record.

## 2. `FUN_1000_4164` — the record walker

```c
walk(obj):
  if (obj->cursor == 0) p = obj->base;            /* first call */
  else { p = obj->cursor;
         if (*p != 0x14) goto advance;
         p += p[1]; }                             /* skip a wrapper by size */
  loop:
  if (obj->end <= p) return NULL;                 /* end of block */
  while (*p == 6) {                               /* repeat record */
      if (obj->flag5A || p[1] == 1) { p[1] = p[2]; goto advance; }
      if (p[1]) p[1]--;                           /* decrement counter */
      p = obj->base + p[3];                       /* jump back (word +6) */
  }
  advance:
  if (*p == 0x14) p += p[2];                      /* dead path, see below */
  else            p += table[*p];
  goto loop;
```

So **kind 6 is a loop record** `{6, count, reload, back_offset}` and a *kind 20
record is skipped by its size word when it is the current record*.

## 3. Kind 0x14 (20) is a wrapper whose payload is a command stream

* `FUN_1000_45b2` (the enter dispatcher) switches on kinds **1..0x10 only**
  (`DEC AX; CMP AX,0xF; JBE`) — there is no case for 0x14, so a wrapper that
  is current does nothing at bind time and stays current.
* The per-frame dispatcher `FUN_1000_4b16` has
  `case 0x14: r = FUN_1000_43be(record[1], obj)` — the record's **second word
  is passed as the staging size**.
* `FUN_1000_43be` copies `size` bytes from `obj+0x34` (the current record) into
  `ctx+0xA84` and calls the host callback at `ctx+0x0C` with
  `(staged_far_ptr, obj+0x3C)`.
* The host callback is `FUN_1008_c59e` (**JUNGLE**), installed by
  `FUN_1000_028c` via `S_035(ctx, seg=0x1008, off=0xc59e)`. It switches on the
  staged record's first word:

  | staged word0 | action |
  |---|---|
  | 0x12 | `FUN_1008_e6e6(word1)` — re-run type-15 frame list entries |
  | 0x13 | `POSTMESSAGE(..., 0x4C8)` |
  | 0x14 | `FUN_1008_c724(NULL, staged+4)` — **run the payload as a command stream** |
  | 0x15 | `FUN_1008_c4a6(staged, obj+0x3C)` — the kind-21 script callback (§4) |

* After the callback `FUN_1000_43be` re-enters `FUN_1000_45b2`, which advances
  past the wrapper through the walker (skip by size).

So a 0x14 record = "execute these command records", length-prefixed. Shipped
example, JUNGMAIN `res588` (the behaviour bound when the menu re-points object
`0x8D12` at `res1004`):

```
+0000  14 00 0a 00 | 01 00 db 8a 00 00     ; tag 0x01 call uid 0x8ADB (=res12)
+000a  14 00 0c 00 | 05 00 12 8d 1c 8d 00 00 ; tag 0x05 bind res589 to obj 0x8D12
```

## 4. Kind-21: what is parked in slot 0 — answered

The chain (decompiled end to end):

```
builtin 91 (JUNGLE 1008:0fbc) steps
  -> 52c6 allocate {type, ...}  (APPEND via 5d06 when a block exists)
  -> 57d6 case 0x15 -> 592e fill
        *  beh[+0] = 0x15
        *  beh[+2] = resolve(word1) - 0x7531      ; script uid
        *  beh[+4] = argc - 3                     ; parameter count
        *  beh[+6+2k] = resolve(param_k) - 0x7531 ; every parameter, as a uid
  -> per frame 4b16 case 0x15
  -> 43be(size = table[0x15] = 14, obj)  copies 14 bytes of the record
  -> c59e: staged[0] == 0x15 -> c4a6
  -> c4a6 builds the c63e argument block
        { uid = staged[1], frame = 0, argc = staged[2], args = staged[3..] }
  -> c63e (the *tag-0x01* handler)
        for k: slot_k = (arg_k < 0x159F) ? var_read(arg_k) : arg_k + 0x7531
        FUN_1008_cfe2(resolve(uid))
```

**Answer: slot 0 receives the parameter's *value*.** The constructor encodes
every parameter as a *uid* (`value - 0x7531`, i.e. `0x8ACF + handle`), and
`c63e` decodes it with the standard resolver, so `res556(581)` → staged
`0x8D14` → slot 0 = **581** (the step id), not a handle and not the object's
behaviour resource. The engine's raw-value model is therefore numerically
right; what it was missing was the *rest of the machine* (§3, §5, §6).

## 5. A behaviour block is a queue: append vs replace

* `FUN_1000_52c6` allocates a block for a *new* behaviour array when
  `obj+0x32 == 0`. Otherwise it calls `FUN_1000_5d06`, which **reallocates,
  keeps the existing records and appends the new one**, advancing the end
  pointer `obj+0x36`.
* `S_039` (tag 0x05's binder) **replaces**: `S_010` unbinds, `LOCALALLOC`,
  copy, `obj+0x32/0x36` reset, `45b2` runs the first record.

So builtin 90/91 appends (the pose records stay; the kind-21 record ends up
after them and fires every frame once the walker reaches it), while tag 0x05
starts a fresh array. The engine models the two bindings as parallel fields;
it must tick the behaviour data even when `behavior == 21`, which is what the
2026-12-04 change does.

## 6. Tag 0x18 field order (`FUN_1008_e7a6`, JUNGLE)

`{tag, u16 word1, u16 word2, u16 word3, u16 word4, u8 flag5, u8 flag6}`
(12 bytes):

1. `word1` and `word2` must both pass the type-15 gate (`FUN_1008_62cc`);
   `word1`'s descriptor `+4` (the instantiated object) must be non-zero;
2. `FUN_1008_e0ca(flag5, word2, word1)` — state transfer from `word1`'s object
   to `word2`'s object;
3. if `flag5` and `word1`'s descriptor `+4` survived, `FUN_1008_64b8(0xF,
   word1)` frees `word1`'s object;
4. `FUN_1008_a312(flag6, word3, word2)` — bind the behaviour `word3` to the
   object `word2` (a312's third argument is the object);
5. `word4` = an optional script run through `FUN_1008_cfe2`.

So **word1 (+2) = new type-15, word2 (+4) = object**. `res557`'s record
`18 00 fe 13 12 8d ff 13 00 00 01 00` is therefore
new = v13FE (res1004), object = 0x8D12, behaviour = v13FF.

The engine still maps word1 = object (opposite). With the decompiled order the
menu oracle *regresses* by 2004 px at tick 0, because step 2 (e0ca) and the
`v0022` phase selector (§7) are not modelled; the correct order is deferred
with a dated comment in `runtime.c`.

## 7. `v0022` is the phase selector — the remaining blocker for the menu pose

Two dispatchers read the static-slot variable `v0022` (uid 0x22):

* `res543` (`JUNGMAIN`, the screen script): `v0022 == 1549` → tag 0x19 on
  object 0x90DB; `v0022 == 1536` → tag 0x19 on 0x90CE; otherwise tag 0x19 on
  **0x8D12 (res579), 0x8FA4 and 0x9076 (res1447)**.
* `res578` (`switch` on 0x22): values 1403/1404/1405/1406 → create two menu
  objects and bind behaviours (`tag 0x05 {0x9076, 0x9077}` = res1447 +
  behaviour 1448, `v0023 = 1448`); 0 → `res1000` (which creates res1049 and
  res1004 only when `v0026 == 0`); default → `res556(v0022)`.

`v0022` is a *behaviour/step id* in the same namespace as `v0023`/`v0024`, and
nothing in the shipped streams writes it (`&v0022`, tag 0x48, tag 0x22 all
absent). It is therefore set by the host (screen/mode selection) and is the
reason the engine's boot state is `v0022 == 0` → `res1000` runs → res1004's
object exists → tag 0x20's gate passes → `res1002` runs → `v0024 = 588`,
which is not the state the oracle frame was captured in.

The original's menu state is one of 1403..1406: object `res1447` exists, bound
to behaviour `res1448`, and `tag 0x19` (JUNGLE `FUN_1008_899e`: "if the uid
names an instantiated type-15, `S_004(object, word2)`") is applied to it.

## 8. Pumbaa's real identity (oracle recapture, 2026-12-04)

The live Win 3.1 oracle was still running the menu, so a fresh 640x480 VESA
frame was captured (`/tmp/winbox/jungle/JUNGMAIN_menu.{png,raw.bin}`; the
Windows cursor paints 73 white pixels, masked in
`JUNGMAIN_menu_nocursor.raw.bin`, md5 `5c7495f4b20eac7b2b120ebb18af9780`).
`tools/pose_match.py` with `--box 439,326,487,369`:

| pose | score |
|---|---|
| **res579 frame 113** = sprite 693 (41x43, hot(147,108)) at box (446,326)-(487,369) | 96.7% |
| res579 frame 116 = sprite 696 (11x19) at (439,330)-(450,349) | 92.0% |
| res579 frame 107 = sprite 687 (49x43) at (438,326)-(487,369) | 90.1% |

A composite of res579's frames is the warthog. `res1447` is the 8-entry bank
`{0x9077, 0x9078, 0x9079, 0x8D85, 0x8D86, 0x8D87, 0x8D84, 0x8D81}` — three
behaviours (1448/1449/1450) and five sprites (694,695,696,693,690), and
`res1448` is four `kind 2` records over frames {0,3}/{1,3}/{2,3}/{1,3}
followed by a kind-6 loop and two wrappers (tag 0x19 on 0x9049; tag 0x05
binding behaviour 1449). `res559`/`res564` later re-point res1447's object at
`res579` with behaviour `res1450` (`18 00 12 8d 76 90 79 90`).

So the menu's Pumbaa is **object res1447 ← bank res579 ← behaviour
1448/1450**, not "res1004 frame 12" (that was the *previous* capture's
top-scoring match and belongs to a different animation phase). Engine state
against this reference: 285,351 / 300,960 exact = 94.8 % at tick 0 and
95.3 % at tick 22, 100.1 % coverage — the numbers now used by `oracle_menu`.


## 9. Follow-up (same day): the warthog's composite, type-9 drivers, and what
`v0022` is not

### 9.1 The reference warthog is res1447 with a kind-2 `{5,6}` composite

Forcing that state in the engine reproduced the reference exactly. With
`jg_runtime_behaviour_bind` on an object created as `(handle 1447, res 1447,
type 15)` and the 14-byte payload

```
02 00 d4 8a d5 8a 00 00 00 00 4c 8b 00 02   ; kind 2, parts {5,6}, n = 2
```

the object's parts resolve to sprites **696** and **693**, its rect becomes
**(439,326)-(487,369)**, and in `compare_frames.py` the 1056-px warthog
cluster `(439,326)-(486,368)` disappears while the exact match rises from
285,351 (94.8 %) to **287,694 (95.6 %)** at tick 2. `test_reference_warthog`
pins it (parts, rect, painted pixels) — the engine's composite path is
already correct; only the *binding* is missing.

So res1447 is the warthog's bank (8 entries: `0x9077 0x9078 0x9079 0x8D85
0x8D86 0x8D87 0x8D84 0x8D81`, i.e. behaviours 1448/1449/1450 and sprites
694/695/696/693/690), and the reference pose is frames 5+6.

### 9.2 Who binds it: `res545` is a type-9 script driver

`res545` is a **type-9** resource and its records are executable:

```
+0002  01 00 f1 8c 00 01 | 4e 90 ...   ; tag 0x01: call uid 0x8CF1 (res546) with arg 0x904E
+0010  ...              | 4f 90 ...   ; ... arg 0x904F
+001e  ...              | 50 90 ...   ; ... arg 0x9050
```

and `res546` is exactly the missing binder:

```
&v0025 = arg;  CREATE-obj 0x9049;  CREATE-obj 0x9076 (res1447);  551(1450)
```

`551(1450)` sets `v0024 = 1450`, and `res559`'s case keyed 596 has
`if (v0024 == 1450) -> tag 0x18 {0x8D12, 0x9076, 0x9079}` = re-point
res1447's object at **res579's bank with behaviour 1450**. Behaviour 1450's
own composites are `{4,1,3}`, `{3,0,2}` … (behaviour frames), so the `{5,6}`
pose comes from whichever behaviour res1450 chains into; res1401
(`557(1447, 597)`) is the other candidate.

**Next step: run type-9 resources.** The engine only executes type-14 streams;
nothing calls `res545`. Find who does (a behaviour kind, a builtin, or the
host's screen driver) and the warthog's chain starts. `/tmp/winbox/jungle` has
the live oracle for measuring it.

### 9.3 `v0022` is a resource-manager slot, not a phase counter

The static table `DS:0x151E` is initialised by the host, not by scripts:

* `FUN_1008_5130` builds a 12-word context whose `+8/+0xA` are the far pointer
  `0x1020:0x151E`;
* `FUN_1008_52a0` (`LoadLibrary` wrapper) passes that context to export
  **#110 (0x6E) of the loaded resource library (JUNGR01)**, which fills the
  table.

So the slots are the resource manager's per-resource values. Also, no shipped
stream writes uid 0x22 (checked with an engine watch on every container), and
`FUN_1008_8dde` (tag 0x4B) is the only shipped-content writer of static slots
— it publishes an object's *part* handles (`uid -> part+0xE + 0x7531`), and
JUNGMAIN has no tag-0x4B record at all.

Therefore `v0022`'s value at the menu is whatever JUNGR01's filler puts in
slot 0x22, and `res578`'s `1403..1406` keys are compared against that. **The
next decompile is JUNGR01 export 0x6E** (the table filler): it decides whether
the menu's `v0022` is 0 (engine's current state) or one of the four values
that creates the warthog object.


## 10. Type-9 tables and tag 0x22 — the menu's step driver (implemented)

### 10.1 Type-9 resources are **tables of command records**

`FUN_1008_c502(uid)` requires `FUN_1008_669c(9, uid)` (the uid must name a
type-9 resource), then walks the payload with `FUN_1008_c298` (the record
sizer) and returns the record count. `FUN_1008_d056(index, uid)` walks to the
index-th record and runs it. Shipped tables hold plain **tag-0x01 script
calls**:

```
res61 (type 9, 42 bytes) = 7 x `01 00 <uid> 00 00`
    -> res133, res1560, res1746, res1906, res2267, res544, res2431
res545 (type 9, 50 bytes) = 546(0x904E) / 547() / 546(0x904F) / 547() / ...
```

### 10.2 Tag 0x22 runs one step (`FUN_1008_9f30`)

`{tag, u16 table_uid, u16 alt_uid, u16 counter_uid, u8 run_alt, u8 inc}`
(10 bytes):

```
n = var[counter]
if the uid is type 9 and n < record_count:  run record n
else if run_alt:                            run script alt_uid
if inc:                                     var[counter] = n + 1
```

Implemented in `jg_script_exec` (the runtime already had `res_type` and
`res_payload`, so no new op) and pinned by `test_table22_step`. It fires four
times during JUNGMAIN's load (tables res1559/res1904/res1905/res577) plus
JUNGHIPP (2) and JUNGPRTY — the party screen builds 14 objects from one table
step. Oracle: **94.97 %** at tick 0 and **95.42 %** at tick 22 (was 94.81 /
95.27); the floors were raised accordingly.

### 10.3 The warthog's driver, end to end

```
res55 (init) -> script 13(60, 10000)  arms a 10 s timer for res60
res60 (type 14, 10 bytes)  = tag 0x22 {table res61, counter v0011, inc}
res61 (type 9) entry 5     = tag 0x01 -> res544
res544                     = tag 0x22 {table res545, counter v0027, inc}
res545 (type 9)            = 546(0x904E/0x904F/0x9050) and 547() pairs
res546(v)                  = v0025 = v; create 0x9049; create 0x9076 (res1447);
                             551(1450)  -> v0024 = 1450
res559 case 596            = v0024 == 1450 -> tag 0x18 re-points res1447's
                             object at res579's bank with behaviour 1450
```

With tag 0x22 in place the remaining gap is only the **timer that runs
res60** (`res13`/`res55`: the 10 s idle timer, script 13), and res559's
case-596 rebind being evaluated with `v0024 == 1450`. `pose_match` says the
reference warthog is res1447 frames {5,6} (§9.1); the engine reproduces that
exactly when bound, so once the timer fires the pixel cluster should close.


## 11. Kind 1 advances the frame (the `obj+0x46` question closed)

`FUN_1000_6364(first, last, current, obj)` (JUNGS01) is the kind-1 window
setter:

```c
obj+0x48 = first;  obj+0x4A = last;
obj+0x53 = first <= last;              /* direction */
obj+0x55 = first != last;
obj+0x51 = 1;                          /* needs a redraw */
obj+0x46 = (current inside [min,max]) ? current : first;
return |last-first| + 1;               /* the count stored at record+6 */
```

and the redraw helper `FUN_1000_36a2` calls `FUN_1000_63ee(obj)` when
`obj+0x51` is set:

```c
obj+0x44 = obj+0x46;                   /* previous frame */
if (ascending) { obj+0x46++; if (obj+0x46 > last) obj+0x46 = first; }
else          { obj+0x46--; if (obj+0x46 < last) obj+0x46 = first; }
```

So the window is stepped one frame per interval in its direction, wrapping to
`first`; the current frame is *kept* if the new record's window already
contains it. The engine now does both (`beh_enter`/`beh_tick` case 1), pinned
by `test_frame_window_advance` (ascending and descending, wrap included).

**Confirmed against the reference:** binding res599 (which has windows
112..114, 115..115, 116..117 over the res579 bank) to object `0x8D12` *and*
stepping makes the warthog land on frame 113 — box **(446,326)-(487,369)**,
exactly the pose `pose_match` reports — and the 1056-px cluster disappears:
**288,204 (95.8 %)** at tick 2 and **290,982 (96.7 %)** at tick 8.

The engine's *default* state still binds res581/res603 to that object (the
res559 step machine's dead end), whose windows are 118..122 and 129..135 —
scenery frames that paint at the warthog's anchor. With the frame advance on,
that costs ~2.2 k px at tick 22, which is why the tick-22 oracle floor stays
at the shipped 0.940 until the binding is fixed. Next: reach `556(599)`.


## 12. `35cc` order matters: a finished window advances

`FUN_1000_35cc` tests the count *before* the deadline:

```c
if (record[+6] != 0) {                 /* count still running */
    if (record[+8] != -1) obj+0x20 = resolve(record[+8]);   /* interval */
    ... due += interval; 36a2(obj); record[+6]--;
    if (record[+6] != 0 || interval != 0) return 0;         /* stay */
}
return 1;                              /* advance to the next record */
```

so a record whose count has reached zero returns **advance** on the next
tick even when its interval is non-zero. The engine tested the deadline
first and returned "stay" once the count hit zero, which left every kind-1
record current forever — and since shipped behaviours put their
`556(next step)` call in a **tag-0x14 wrapper behind the window**, the whole
menu step chain stalled there.

With the order fixed the chain runs: JUNGMAIN's object `0x8D12` walks
603 -> (wrapper) 604 -> ... -> 607 and reaches the res1004 + behaviour 1005
rebind by tick 400 (composite parts 1045/1046/1047), exactly the branch
`res559` case 599 declares. Two more wrapper payloads run at load (JUNGMAIN
scripts 40 -> 42). Oracle: 94.97 % at tick 0, 95.15 % at tick 22.

**The one-frame step (`FUN_1000_63ee`, §11) is landed.** The earlier
disagreement with `test_hit_tests` was the *test's* bug: its type-10
resolver compared the record's first word (the referenced sprite's uid) with
the frame uid and rebuilt the hot spot from the wrong offsets. A frame names
the type-10 resource by its **own** uid (`0x8ACF + res`); JUNGBUGD object 2235
at frame 28 resolves to type-10 res1201, which the engine drew and the ground
truth denied. With the helper fixed (`(0x8ACF + i) == uid`, hot at +2/+4)
the step is green in the suite.

Also confirmed from the live oracle: Pumbaa **walks** (six captures 350 ms
apart show the sprite shifting left with a changing tail), so the reference
is one phase of a walk cycle, not a static composite — a fixed tick count
cannot match it exactly, which is why the oracle numbers hover around 95 %.


## 13. Kind 2 tests the deadline first, then the flag (waterfall cadence)

`FUN_1000_0d3c` opens with the deadline test and only *after* it looks at the
"already evaluated" byte at `rec+0xC`:

```c
if (now < obj->due) return 0;              /* not due: stay */
rec = obj->beh;
if (rec[0xC] == 0) { ... re-arm due += interval; evaluate parts; set flag ... }
else               { return 1; }           /* evaluated: advance */
```

The port checked the flag *first*, so a record advanced on the very next frame
instead of after its interval. JUNGMAIN's waterfall (`res72`, 30 kind-2
records at 83 ms each) therefore ran at **32 ms per record**.

Measured from a 7 s ZMBV capture of the live instance (70 Hz, 492 frames,
`ffmpeg` + frame-difference autocorrelation): the waterfall's cycle period is
**176 frames = 2.514 s**, i.e. **83.8 ms per record** — exactly the scripts'
83 ms. With the order fixed the engine's period is 180 ticks at 16 ms
(2.88 s) or 180 ticks at 14 ms (2.57 s); the remaining ~2 % is tick
quantisation (83 ms is 5.19 frames at 16 ms, 5.86 at the original's 14.3 ms).

The oracle pixels are a wash (tick 22: 96.00 -> 95.26 %, best phase
97.34 -> 97.16 %) because the capture's phase is arbitrary — but the animation
now runs at the original's speed, which is what the best-phase sweep and any
future time-aligned capture measure.

## 14. Tag 0x13's word is a script uid, not an index (all 83 timer sites)

`{0x13, u16 slot, u16 word, u16 delay_lo, u16 delay_hi, u8 delay_mode,
u8 flags}` — 12 bytes, one per timer site. The `word` is a **script uid**
(`resource index + 0x8ACF`), the same form tag 0x1D stores the focus script in
and the event queue stores its handler in, and the original resolves it when
the timer fires (`FUN_1008_cfe2` -> `FUN_1008_669c(0xE, uid)`); the scene's
event drain already did that (`jg_runtime_var_get`).

A byte scan of **all 13 containers** (type-14 and type-9 streams, every
record framed by `parse7l.dis_resource`) finds **83** tag-0x13 records and
**every single `word` is a uid**: 0x8ADD (res12's 10 s idle timer, identical in
all 13), 0x8B5E, 0x8CDC, 0x9409, 0xA564, 0xA63E, 0x942D, ... No literal index
and no variable reference occurs, so the "word is a function index" reading
the engine used could never have been right — and since `jg_scene_tick` fed it
to the caller as an index, every `word` was ≥ `index_count` and **every timer
in every scene was a silent no-op**. The JUNGHIPP corpus pin even recorded the
symptom as two "non-handle script calls": those were 0xA63E/0xA63F, i.e.
res7023/res7024.

`delay_lo/hi` is a literal 32-bit count when `delay_mode` is 0 and a *variable
uid* when it is 1 (res12 reads `v0008` = 10000 ms; JUNGHIPP res2361 reads
`v13FE`). `flags` 0 = one-shot, non-zero = periodic re-arm — that reading is
confirmed against the original's poll, disassembled below.

Landed 2026-12-07 in `jg_scene_tick`: resolve through `jg_runtime_var_get`
before calling. Effect on JUNGMAIN: the 10 s idle timer fires and the
documented chain starts — res12 -> res14 -> res11 -> res63 -> res60 -> res133
(five script calls that never happened before), res60's tag-0x22 step
increments its counter `v0011` 0 -> 1, no interpreter faults. The rendered
frames at ticks 0, 22, 100 and 700 are **byte-identical** to before the fix,
so every recorded oracle number still stands. JUNGHIPP gains 15 calls inside
the corpus test's three 20 ms ticks and loses its two no-ops.

### The original's arm and poll, instruction by instruction

Two functions settle the decode, both in JUNGLE.EXE's second segment (Code2,
Ghidra `1008:xxxx`, file base `0x11E0`): the executor is **`1008:ddd6` =
`FUN_1008_ddd6`** (file `0xEFB6`) and the poll is **`1008:df36` =
`FUN_1008_df36`** (file `0xF116`). The earlier note's "segment 2 offset
`0xDDB6`" is `FUN_1008_dda6`, the *neighbouring* remover for the other table
(`DS:0x5711`, 13-byte stride, count `DS:0x1502`) — off by `0x20`; the field
map below is re-read from the decompiled body, not from the note.

- **`1008:ddd6` = the tag-0x13 executor** (near, one record-pointer argument).
  `rec+0x0A != 0` -> the delay is a **variable uid** at `rec+6` resolved by the
  standard uid rule (`> 0x159E` handle, `>= 0x13FE` locals, else globals — the
  same math as `jg_runtime_var_get`); `rec+0x0A == 0` -> a literal 32-bit
  delay from `rec+6`/`rec+8`. It then scans the 20-entry table at `DS:0x55F1`
  (14-byte stride) for an entry whose `+8` word equals **`rec+2`** — the slot
  index, which is why a re-arm of the same slot *updates in place* — and
  inserts or overwrites: `+0` = due (32-bit now + delay), `+4` = interval (the
  delay), `+8` = `rec+2`, `+10` = **`rec+4`** (the script uid that fires),
  `+12` = `rec+0x0B`.
- **`1008:df36` = the poll.** Skips when `DS:0x5A5E` is set; takes `timeGetTime`
  (`lcall 0xDF8B`); for each live entry, if `now > due` it loads `entry+10`,
  then if `entry+12` (i.e. `rec+0x0B`) is **non-zero it re-arms**
  (`due = now + entry+4`) and otherwise **removes the entry** (`call 0xEEA2`),
  and finally calls `0xE1C2` — the script runner — with the uid.

So the engine's field layout, its slot-index keying and its
"flags 0 = one-shot, non-zero = periodic" reading are all exactly what the
shipped code does, and the fired word is the uid that `0xE1C2` resolves — which
is why resolving it at fire time (as `jg_scene_tick` now does) is the faithful
choice, not a workaround.

### The timer census, and why `v0011` cannot pass 1 from the shipped data

A framed-record scan of **every** type-14 and type-9 resource in JUNGMAIN finds
exactly **two** tag-0x13 records, both one-shot (`flags = 0`), both with a
`mode = 1` (variable) delay:

| record | slot | word (fires) | delay | meaning |
|---|---|---|---|---|
| `res12 +0x4b` | 0 | `0x8ADD` = res14 | uid `v0008` = 10000 ms | the menu idle chain |
| `res142 +0x29` | 1 | `0x8B5E` = res143 | uid `v13fe` (builtin 46's random 5000..15000) | a click timer |

`res142` computes `v13fe = 46(5000, 15000)` (a random millisecond delay) and
arms slot 1 with it, so res143 fires once, 5-15 s after load. res143 is a
wrapper around a tag-0x04 click region and the sprite pair it re-points on
object `0x8BDB` (res268) — it is not a warthog driver.

**Nothing else references res60.** Scanning every record of every resource for
the uid `0x8B0B`, for the literal index `60` in a call or a store, and for
`556 60` (the step idiom) finds **zero** hits; the indirect calls in the file
are only `v0001` (res11/res12) and `v0009` (res14). `v0009` is written in one
place — `res13 +0xc: &v0009 = v13fe` — and the only caller of res13 is
res55's `13(60, 10000)`, i.e. the value 60 travels as an argument. So res14
(the idle timer's handler) is the sole entry into res60.

**What re-arms it?** `res12` arms slot 0 only when `v0008 != 0`, and the arm
overwrites the entry in place (the executor keys by slot), so *any* repeat run
of res12 pushes the due time forward instead of adding a fire. res12 is
reached from `res16` (the tag-0x1D focus script: `res15 -> 2, 12`), and res16
is run **only** by the focus-gain path `FUN_1008_edbc` (Ghidra: two call sites,
both in the window proc `FUN_1008_f1c8`; it runs `DS:0x14E6` through
`FUN_1008_cfe2` when `DS:0x5a44` changes), plus res382 (`if v001b == 0`) and
res1088 on a screen reset.

So the shipped data gives one fire per focus change and one step of table
res61 per fire: v0011 = 1, and res61's step 5 (the record that calls res544 ->
res545 -> res546) is unreachable without a second focus event. That makes the
reference warthog a *later* or *different* state than the load-time one, and
rules out "the engine forgets to advance the counter" as the defect: any fix
that advances `v0011` by construction would be modelling something the shipped
records do not say. Settling which state the reference holds needs the live
oracle — and on the current engine build the guest's memory is not readable
while the game runs (see `findings/oracle.md`), so that measurement is blocked
behind the display driver item (B6), not behind more script analysis.

## 15. The 90/91 constructors: record layouts, append vs replace (2026-12-08)

Ported to the engine the same day (`runtime.c` cases 90/91, kinds 1/9/16/21).
Every decompilation below is JUNGS01 `1000:` unless marked JUNGLE. The chain is

```
builtin 90 (JUNGLE 1008:0f68, S_067) / 91 (1008:0fbc, S_069)
  -> FUN_1000_57d6(flag, argc, params_after_type, obj)      21-case table
       case 1  -> FUN_1000_5344    case 9  -> FUN_1000_56c8
       case 0x10 -> FUN_1000_5bec  case 0x15 -> FUN_1000_592e
  -> FUN_1000_52c6(kind, obj)   new block (kind word written) or FUN_1000_5d06
  -> builder writes the payload words
  -> enter/step: FUN_1000_45b2 (first record) or FUN_1000_5c90 (tick once)
```

`flag` is 1 for builtin 90 (S_067) and 0 for builtin 91 (S_069); `params` is the
argument list **after** the type word, so `params[0]` is the type's first
parameter (for kind 9: `target_x`).

### 15.1 Append vs replace

* `FUN_1000_52c6(kind, obj)`: if `obj+0x32` (base) is 0, `LOCALALLOC`s
  `table[kind]` bytes (rounded to 64), sets base = ptr, **current = 0**, end =
  base + size, writes the kind word. Otherwise it calls `FUN_1000_5d06`, which
  re-allocs and **appends** at `end`, preserving `current - base`.
* `FUN_1000_5324(obj)` (called by **every** builder when `flag != 0`, i.e.
  builtin 90, before `52c6`): `end = base`, `current = base`, and clears
  `obj+0x54` / `obj+0x5A`. The next `5d06` therefore finds `end - base == 0`
  and overwrites from the base: **builtin 90 replaces the whole block, builtin
  91 appends to it.**
* Because `5324` leaves `current` non-zero, a builtin-90 builder's
  `if (obj+0x34 == 0) 45b2(obj)` test fails: relative builders never enter the
  record, they fill its runtime fields themselves (and often call
  `FUN_1000_5c90`, which sets `current = record` and ticks it once).

### 15.2 Record layouts (kind word first, then the bytes the builder writes)

| kind | size | relative builder (90) | absolute builder (91) |
|---|---|---|---|
| 1 | 10 | `+2 first, +4 last, +8 interval` raw; then `6364(last, first, first)` -> `+6`; `5c90` tick | `+2/+4/+8 = enc(param0/1/2)`; enter body resolves them and computes `+6` |
| 9 | 22 | `+2 speed, +6 unused, +8 unused, +0xA obj.x, +0xC obj.y, +0xE tx, +0x10 ty, +0x12 0, +0x14 speed`; optional `44e8`; `5c90` tick | `+2 = enc(speed), +4 = (param3 != 0), +5 = (param4 != 0), +6 = enc(tx), +8 = enc(ty)`; enter body fills `+0xA..+0x14` and runs `44e8` when `+4` |
| 16 | 6 | **no record**: `5324`, then `S_041(param0)` (timer B) and `5b78` -> `S_036(param1)` (timer A) for a second word | `+2 = enc(interval), +4 = enc(interval2)`; never enters the block |
| 21 | 14 | same record as 91 (after `5324`) | `+2 = enc(script), +4 = argc-3, +6+2k = enc(param_k)`, max 4 params (the record is 14 bytes; the original would write past it for argc >= 8) |

`enc(v) = v - 0x7531`, which is the same wrap as `v + 0x8ACF` (the two bases are
equal modulo 65536). `FUN_1000_45b2`/`3e82` resolve a record word by
`word >= 0x159F ? word + 0x7531 : var[word]`, i.e. a literal value round-trips.

### 15.3 The enter bodies (`FUN_1000_45b2`, cases 1/9/0x10)

* **case 1**: `local_6 = resolve(+2)`, `local_a = resolve(+2)`,
  `local_8 = resolve(+4)`, `+6 = 6364(local_8, local_a, local_6, obj)`, then
  `obj+0x4F = 0` and return **false** (the walk stops on the record).
* **case 9**: `+0xA/+0xC = obj.x/obj.y`, `+0xE/+0x10 = resolve(+6)/resolve(+8)`,
  `if (rec+5) { +0xE/+0x10 += obj.x/obj.y }`, `+0x12 = 0`,
  `+0x14 = resolve(+2)`, and **`if (rec+4) FUN_1000_44e8(rec)`**. It does *not*
  set `obj+0x55`.
* **case 0x10**: `S_041(resolve(+2), 0, obj)` -- **timer B** -- and only when
  `rec+4 != 0` also `S_036(resolve(+4), 0, obj)` -- timer A. Then it falls
  through to `45b2(obj)` (the record chains). The engine had these two swapped
  until 2026-12-08, which made a kind-16 record gate a following kind 9 on the
  wrong clock.

### 15.4 `FUN_1000_44e8(record)`

```
speed = rec+0x14 ?: 1
dist  = max(|rec+0xA - rec+0xE|, |rec+0xC - rec+0x10|)
rec+0x14 = dist/speed + (dist % speed != 0)          ; ceil = the step count
```

Script 113's card passes speed 32 and moves 394 rows, so 13 steps. With the
kind-16 record arming 41 ms, the slide takes ~0.53 s -- the device's "well under
half a second" (§4 of `bugdrop_intro_timeline.md`).

### 15.5 Per-frame clocks (the correction)

`FUN_1000_3f34` (kind 9) and `FUN_1000_1868` (kind 5) both read **timer B**:
`now >= due_b (+0x14)` re-arms by `interval_b (+0x1C)`. Timer A
(`+0x18`/`+0x20`, S_036) is a secondary repaint in 3f34, gated by `obj+0x55`.
The engine's record tick used timer A for kinds 5 and 9, which only *appeared*
to work because 45b2's kind-16 arming was inverted too. Both are now on timer B.

### 15.6 What is still field-modelled

Kinds 5, 7, 8, 10, 11, 12, 13, 15, 17, 18, 19, 20 and 22 still fall through to
`o->behavior` / `bparam[]` and the `jg_scene_animate` skeleton (5 is the
path-follower, 8 the hide). Kind 19 has no shipped record; 22 is a verified
no-op. Moving 5 onto the record path needs `FUN_1000_1868`'s timer-B frame
counter and would retire the `path_dynamic` resolution (the original resolves
`+6/+8/+0xA/+0xC` once per enter, not per frame).
