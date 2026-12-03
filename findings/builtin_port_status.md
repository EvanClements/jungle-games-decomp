# Builtin library port status (JUNGLE.EXE BuiltinFunctionDispatch)

The 114-entry dispatch is at `JUNGLE.EXE` segment `1008` (file base `0x11E0`),
table `1008:0c72`, dispatch `FUN_1008_0c52`, stub exit `1008:1acb`, shared
"push AX result" exit `1008:1ac1`. IDs run 27..140.

## Calling convention (decoded 2026-12-02)

- Value stack at `DS:0x070E`, stack index `[DS:0x40AC]`; one word per slot.
- Args are popped right-to-left: `DEC [0x40AC]` then read `[0x070E + SP*2]`.
  Engine equivalent: `args[0]` is the first-pushed (leftmost) argument.
- Result returned in `AX` (16-bit, sign-extended by the engine); the shared
  exit `0x1ac1` writes it to the freed top slot.
- Type-15 object references passed to/from builtins are **handles**
  (`uid + 0x7531`), matching builtins 90/91.

## Status

### DONE (ported, tested)

| ids | semantics |
|---|---|
| 46 | random(min,max) |
| 47 | iskeydown(vk) |
| 49 | angle(x1,y1,x2,y2) -> atan2 in degrees*10 |
| 65, 66 | cos/sin(angle deg*10) -> fixed-point *10000 |
| 68 | S_063 get object status/visible |
| 90, 91 | S_067/S_069 create type-15 behavior (21-case) |
| 95 | set current type-15 object: global `0x14DC` = uid, push success |
| 98 | abs(x) |
| 101 | create type-15 object by uid (RESGETTYPE gate), push handle |
| 102 | destroy type-15 object (hide + dead) |
| 105 | swap global `0x14E4`, push old |
| 108 | S_072 **hide** flag (`+0x5C`); operand 1 hides, uid 0 = all |
| 109 | pause/resume the clock (0xE04A); resume shifts timer deadlines |
| 110 | set bool global `0x5A57` = (arg >= 1) |
| 112 | A_025 audio play (scene `builtin` override) |
| 121 | fixed add: `{int,frac} += (a*10000 + b)` |
| 122 | fixed mul: `{int,frac} *= (a*10000 + b)` |
| 123 | fixed div: `{int,frac} /= (a*10000 + b)` |
| 126 | distance(x1,y1,x2,y2) integer |
| 131 | S_078: read the object scratch word `+0x3E` (type-15 gate) |
| 132 | S_079: write the object scratch word `+0x3E` |
| 134 | S_048 collision query, composite-aware (scene `builtin` override) |
| 138 | S_080 point hit test, composite-aware (scene `builtin` override) |
| 127 | reflect(angle, normal) = (2*normal - angle) mod 3600 |
| 128 | sqrt(x) integer |
| 129 | get global `0x14E2` (current object) |
| 130 | set bool global `0x5A58` = (arg != 0) |
| 133 | quadrant(angle deg*10) -> 0..3 |
| 135, 136 | min / max |
| 139 | get global `0x14D8` (CD drive index) |
| 140 | get global `0x10C4` (function/object handle) |

### Return-only stubs (already correct — return 0)

28-45, 48, 50-56, 59-64, 67, 69-89, 92-94, 96, 97, 103, 106, 113, 119.

### TODO — remaining

String: 57 (strcmp, 22 call sites), 58 (stricmp), 99/100 (indexOf),
116 (getchar), 117 (setchar), 118 (strcpy). Geometry: 124 (COLLIDE),
125 (binary op). Sprite/object wrappers: 107, 111, 115.
Window/GDI/input: 27, 104, 120, 137.
See the call-site census below before picking one — 10 of these are never
called by shipped content.

Perid semantics for this cluster are in `descriptor_bank.md` (2026-12-03):
107 is **not** a bank access -- it writes one of the 6 VK codes of an action
chord (`DS:0x3C + slot*12`); 111 attaches a type-14 cursor object to the
mouse; 114 is a lerp with **zero** call sites (dead code, skip it); 115 is
the 10-argument S_075 wrapper; 134/138 are the per-pixel hit tests (ported
2026-12-09, see the dedicated section below).

### Fixed-point 121/122/123 (decoded and ported 2026-12-03)

Wrappers are cases in the single `switch` in `FUN_1008_0c52`:
`1008:1584` (121), `1008:161e` (122), `1008:1696` (123), all ending in the
shared split tail at `1008:1600`.
The 32-bit helpers they call are `1018:05e6` (long multiply), `1018:054c`
(long quotient) and `1018:0618` (long remainder); both divide helpers take
absolute values, divide, then reapply the sign — i.e. **truncation toward
zero**, with the remainder carrying the dividend's sign (C `/` and `%`).

Arguments are `(a, b, &pi, &pf)`: `a`/`b` are the two halves of the operand
(`A = a*10000 + b`, sign-extended 16-bit words) and `pi`/`pf` point at the
`{int, frac}` destination pair, which is also the other operand. Each
handler re-splits the 32-bit result by 10000 (`*pi = t/10000`,
`*pf = t%10000`). Per-op arithmetic, all 32-bit signed and wrapping:

| id | op | t |
|---|---|---|
| 121 | ADD | `(a + *pi)*10000 + *pf + b` |
| 122 | MUL | `(a*10000 + b) * (*pi*10000 + *pf)` |
| 123 | DIV | `(*pi*10000 + *pf) / (a*10000 + b)` (dividend is the memory pair) |

So `Q = *pi*10000 + *pf` is the base-10000 number, and `A = a*10000 + b` is
the operand encoded the same way: 121 adds `A`, 122 multiplies by `A`, 123
divides by `A`. The *scale* of `A` does not follow from that encoding —
every one of the 35 shipped call sites passes `a == 0`, and `b` is used both
as a plain factor (`123(0,10,...)` = divide by 10) and as a ×10000 value
(`122(0,sin,...)`, where builtin 66 returns `sin*10000`, multiplies by
`sin*10000`). Reproduce the machine; do not "fix" the scale.

**Argument order (proof, 2026-12-03).** Ghidra's C for the helpers had the
123 operands inverted, and the earlier note here repeated that (it claimed
`arg0/arg1` was the numerator). The binaries push **right-to-left**: the
split tail pushes `10000` first and then `t`, and only `t/10000` makes sense
as a split, so the *second* push is parameter 1. For 123 that makes the
memory pair the dividend and `(a*10000+b)` the divisor. `0x054c`'s own body
(`param_1` = dividend) agrees.

**Port:** `engine/src/script/runtime.c` (`case 121/122/123`), tests in
`engine/tests/test_runtime.c` (`test_builtin_fixed_point`). Pointers are
uid-space words — the expression VM's `push.addr` pushes the uid and
`idx.addr` scales by the element size (verified at `1008:1bf2`, the real
`EvalExpression`, whose array/index cases multiply the index by 2), so the
engine's uid store is the address space the original dereferences. A zero
divisor leaves the pair untouched (the original would trap on `DIV`).

### 134/138 pixel hit/collision tests (ported 2026-12-09)

Both are the per-pixel half of the object model: palette index 0 is
transparent, samples are taken in each sprite's own coordinates with the
object's flip bytes applied, and a kind-2 composite is tested **part by
part** (each part box placed by the same `x + hot - (dim-1)/2` rule as the
renderer, honouring the flip flags), never by its union rect alone.

- **138 = S_080** (`1000:6798`, wrapper `1008:1a5e`; `(handle, x, y)`,
  gate(15) on the handle): status `+0x4E` gates unless `+0x5D` is set; then
  the object rect (union of the part boxes), then `+0x5E` rect-only, then
  the single sprite's pixel (source `flip_x ? w-1-x : x`,
  `flip_y ? h-1-y : y`) or, with parts, every part whose own box holds the
  point.
- **134 = S_048** (`1000:09be`, wrapper `1008:1946`;
  `(hA, hB, allowA, allowB, group)`, gate(15) on both handles): group check
  when `group != 0`, status overrides `allowA`/`allowB`, `IntersectRect`
  (`1000:5dd2`), then `1000:081e`: both composite -> every part pair
  (`0854`); one composite -> every part against the other's whole sprite
  (`0920`); neither -> the two whole sprites. The comparator (`1000:2306`)
  succeeds on the first spot where **both** sprites are opaque.

Port: `engine/src/script/scene.c` (`scene_hit_builtin`, behind
`jg_runtime_ops.builtin` like 112, because it needs the container); decoded
sprites are cached for one call and freed. Test: `test_hit_tests` (corpus)
walks all 13 containers after `run_main` + ticks and covers every composite
object the content builds -- **5 objects / 13 part instances** (JUNGMAIN 2
objects with 3 and 2 parts, JUNGSHOT 1 with 2, JUNGINT1 1 with 3, JUNGINT2
1 with 3) -- asserting 138 is 1 on an opaque pixel of every part and 0
outside the union rect, 134 self-collision is 1, and 134 is 0 for a
disjoint pair. The same test also compares both builtins against an
independent in-test ground truth (decode each piece, walk the pixels) over the
whole object box and over five relative offsets between object pairs, and it
*fails* if either all-hit or all-miss, so a rect-only implementation cannot
pass: 7,514 transparent-inside points and 45 hit / 725 miss collision pairs
are currently exercised. Both mutations were checked by hand (make 138
rect-only; make 134's compare rect-only): each one fails the suite.

**Unverified:** `1000:2306`'s per-pixel mapping when **exactly one** side of a
collision is mirrored. A first reading suggested it reverse-scans the mirrored
stream (pairing reversed screen columns); a second reading of the same body
suggests the port's "sample both at the same screen pixel" is equivalent. The
port does the latter. No composite object in the 13 shipped containers is
mirrored at run time, so no corpus case discriminates the two readings -- this
needs a direct disassembly trace of `1000:2306` before it counts as settled.

## Call-site census (2026-12-03)

Every `call.builtin` in all 13 shipped containers, counted by emulating the
RPN operand stack (the fn id is not in the token — it is the value pushed
below the args), over the records the disassembler frames (0x4C/0x59/0x4D/
0x4F): **1411 call sites, 0 unresolved fn ids.**

| id | calls | id | calls | id | calls |
|---|---|---|---|---|---|
| 90 | 403 | 91 | 140 | 46 | 111 |
| 68 | 66 | 102 | 60 | 107 | 60 |
| 105 | 51 | 101 | 48 | 131 | 43 |
| 108 | 39 | 49 | 37 | 135 | 35 |
| 111 | 34 | 109 | 33 | 112 | 33 |
| 136 | 29 | 132 | 28 | 134 | 27 |
| 57 | 22 | 123 | 16 | 140 | 13 |
| 129 | 12 | 121 | 11 | 124 | 8 |
| 98 | 8 | 138 | 8 | 122 | 7 |
| 120 | 5 | 137 | 5 | 126 | 5 |
| 133 | 5 | 115 | 3 | 66 | 3 |
| 65 | 2 | 127 | 1 | — | — |

(35 distinct ids; the other 79 of the 114 table entries were never called.)

**Never called by a shipped script** (10 of the 19 remaining open ids):
27, 58, 99, 100, 104, 114, 116, 117, 118, 125. The whole string cluster
*except* 57 is dead code in the shipped content, so the runtime string
table is only needed for `strcmp`; the rest can stay stubs with a documented
divergence. Of the ones that are called, the hot ids are 107 (60, action key
chords), 111 (34, cursor object), 134 (27) and 138 (8) (pixel hit/collision
tests), 124 (8) and 115 (3).

Method: `tools/builtin_usage.py` (`python3 tools/builtin_usage.py
/path/to/JUNGLE/`), which walks the type-14 records like `parse7l.py dis`
and evaluates each expression's operand stack. `--sites ID` lists the
individual call sites. A non-zero `unknown` count means the stack model
has drifted from the VM at `1008:1bf2`. Short-circuit skips are not
followed, so the per-id counts are an upper bound (which is why a zero is
trustworthy); one caveat: the walk uses `0x25`/`0x26` fall-through.

**124 (COLLIDE) decoded (2026-12-02), port pending field mapping:**
the wrapper pops 8 args and calls JUNGU01 COLLIDE (ord 36, seg1 `0x0ebc`):
`(x1, y1, x2, y2, ptrA, ptrB, ptrC, ptrD)` where the last four are
DS-relative object-field pointers. Flow: if `*ptrC==0 || *ptrA==0` return 0;
else `angle = normalize(atan2(y2-y1, x2-x1))`, subtract it from `*ptrB` and
`*ptrD`, then recompute each object's vector magnitude via
`cos/sin(angle)*speed` (fixed-point /10000) and write the new magnitude into
`*ptrC` and normalized angles back into `*ptrB`/`*ptrD` — a 2D two-body
collision response. Porting needs the DS-global addresses the scripts pass
as ptrA..ptrD plus the fixed-point helper targets (JUNGU01 `0x1726` mul;
that is a JUNGU01 helper, unrelated to builtin 123's `1008:1600` tail).

**Convention settled (2026-12-02):** angles are **degrees × 10** (full
circle = 3600) and cos/sin return **fixed-point × 10000**. Verified from the
JUNGU01 COSINE/SINE wrappers (subtract 900 = 90°, normalize against 3600,
then a table/FPU lookup; the cosine table at seg1 `0x7C10` stores 32-bit
values around ±10000). This unblocked 49/65/66/126/128/133, now ported.

**Helper decode (done):** the trig/geometry builtins call `JUNGU01.DLL`
exports (resident-name ordinals): COSINE=20, GETANGLE=21, GETQUADRANT=22,
SINE=24, COLLIDE=36, DISTANCE=37, REFLECTANGLE=38, SQUAREROOT=39. They live
in JUNGU01 segment 1 and use **x87 floating point** (FSQRT at seg1 `0x14CB`,
FPATAN at `0x1518`) plus a cosine lookup table at seg1 `0x7C10`. The NE
entry-table bundle uses 3-byte entries `{flags=0x03, WORD offset}` with the
bundle's segment byte applying to all entries.

### TODO — sprite/object wrappers (S_xxx JUNGS01)

107 (helper `0x6246`), 111 (current-object getter/setter), 114 (S_074),
115 (S_075). *(131/132 ported 2026-12-03; 134/138 ported 2026-12-09.)*

### TODO — window / GDI / input (low priority, mostly unused)

27 (debug output), 104 (print, unused in shipped scripts), 120 (S_076
window/dialog), 137 (input-device select).

## Remaining-cluster decode notes (2026-12-02)

**String builtins (57/58/99/100/116/117/118) — resolver decoded.** The
string handle is resolved by JUNGLE.EXE seg2 `0xe9c0`:

```
handle == 0            -> null
handle & 0x8000        -> resource string (clears bit 15, resource lookup)
else                   -> index = (handle & 0x7fff) - 1
```

The string table is a DS-global descriptor block at `[0x10A0]:[0x10A2]` with
count `[0x150C]` and 24-byte entries; the resolver reads a limit word at
`base + 24*count + 0x12` and the string-data far pointer at
`base + 24*count + 0x14/+0x16`, then returns `data + index*128` (128-byte
string slots). Porting needs (a) a runtime string table and (b) finding what
populates it (a startup tag or a container resource). The string ops
themselves are plain C: strcmp, stricmp, strstr/indexOf, getchar, setchar,
strcpy (KERNEL LSTRCMP/LSTRCMPI/LSTRLEN/LSTRCPY).

**125 (binary) and 111/107 (object getter/setter) are sprite-descriptor ops.**
125 resolves arg0 to a type-1 object (`uid = handle-0x7531`) and arg1 to a
type-1/16 resource, then runs a sprite composition helper — it needs the
sprite-descriptor model before porting. 111/107 operate on the current
object's descriptor fields via HandleToDescr, same dependency.

**121/122/123 (fixed-point) were closed on 2026-12-03** -- see the
dedicated section above. (This paragraph used to guess that 123's numerator
came from `arg0/arg1`; the push order proves the opposite, and the shared
tail is at `1008:1600`, not `0x15ff`.)

## Type-13 behaviour blocks (tag 0x05) — ported 2026-12-09

Not a builtin, but it shares the object model these builtins touch. `S_039`
(`JUNGS01 1000:4c8c`) now copies the type-13 payload into runtime-owned storage
and `jg_runtime_behaviour_tick` runs the `FUN_1000_4b16` tick +
`FUN_1000_45b2` enter dispatchers from `jg_scene_animate`.

Ported kinds: 1, 3, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17 (kind 6 is
consumed as loop control; 3/8 are the documented no-op/hide bodies). Movers
5/7/9/10/12 write the anchor through the `FUN_1000_37ca` equivalent; 5 and 9
reuse the same timers and curve/linear interpolators as the builtin-90/91
type-5/9 paths.

Inert (counted, never executed): kind 2 (trigger predicate is `[INFERRED]`,
so blocks wait there), kinds 19/20/21 (host script callback `ctx+0x0C`) and 22
(host set-sprite callback `ctx+0x10`); kind 4 is dead in the corpus. Inert
tick records return "finished" so a single unsupported record cannot stall a
block forever — the original instead returns 0 and resumes through its host
callback's pending flag. Kind 1's countdown is ported, but the writer of the
current frame inside its configured window is unresolved, so no frame step is
invented.

Status is detailed in `descriptor_bank.md` §8; tests are
`test_behaviour_delay_then_move`, `test_behaviour_timed_curve`,
`test_behaviour_unknown_inert` (runtime) and `test_type13_movers` (corpus).
