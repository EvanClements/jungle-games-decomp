# Script functions: frames, arguments and the short-circuit tokens (2026-12-04)

Two interpreter behaviours that shipped content depends on and the engine had
inverted. Both were silent: the scene layer dropped script-execution errors,
so the only symptom was a wrong object count and a runaway loop.

## 1. The locals window descends from the frame base

The uid resolver (three independent copies in `FUN_1008_1bf2` cases 0x02/0x04,
`FUN_1008_2020`, and the token-0x0D handler) is:

```
uid <  0x13FE : addr = 2*uid + DS:0x151E            (static slot, ascending)
uid >= 0x13FE : addr = [DS:0x10AC] + 0x27FC - 2*uid  (frame local, DESCENDING)
uid >=  0x159F : handle = uid + 0x7531 (mod 2^16), not an address
```

so **uid 0x13FE+k is the k-th word *below* the frame base**, not above it.
`FUN_1008_2020`'s decompiled body spells the local case out verbatim
(`piVar8 = (int *)(DAT_1020_10ac + uVar1 * -2 + 0x27fc)`), and
`findings/collide.md` §3 already recorded the same arithmetic for the
address-pushing token.

The call handler `FUN_1008_1b5e` (expr token 0x0D) is consistent with it:

```
frame = word0; argc = word1;
if (argc) {
    BX = DS:0x10AC - 2*(frame + argc) + 2;     -- lowest argument slot
    do { *BX = pop(); BX += 2; } while (--argc);
}
DS:0x10AC -= 2*frame;
```

Arguments are popped from the value stack (rightmost first) and written to
*increasing* addresses, so argument 0 lands on the **highest** address, which
is exactly the new frame base; argument k therefore lands on uid 0x13FE+k.
The frame is only `frame` words wide, so a callee that uses more slots than
that overlaps the caller's frame:

```
callee slot k   <->   caller slot (frame_size + k)
```

### Why it matters: JUNGHIPP

`JUNGHIPP` res2432 is a bounded 6-iteration loop:

```
v13fe = 0
L: if (v13fe < 6) {
       2427 v13fe 0 callscript(frame=1, argc=2)
       v07a2[v13fe] = 0
       v13fe++
       goto L
   }
```

`frame=1` with `argc=2` means the callee's slot 1 is the caller's slot 2, and
its slot 0 the caller's slot 1. With the engine's *ascending* copy the callee's
slot 1 landed on the caller's **slot 0** -- the loop counter -- which was reset
to 0 every iteration:

| | before | after |
|---|---|---|
| JUNGHIPP script calls (`run_main` + 3 ticks) | **200,127** | 133 |
| JUNGHIPP interpreter faults | 6 (3 of them the 1,000,000-step cap) | 0 |
| JUNGOPTS script calls | 195 (recursing through handle 0) | 33 |
| JUNGHIPP objects | 8 | 9 |

200,000 calls is not a coincidence: each iteration costs 5 interpreter steps,
so the loop hit `MAX_STEPS = 1,000,000` exactly. The TODO's open item
"JUNGOPTS's option menu recurses through handle 0" is the same defect
(`frame=0, argc=1` calls were delivered one word *above* the base, onto the
caller's slot 1, and the recursion counter lived in slot 1).

### Engine mapping

The engine keeps uid as its address space, so the flat locals window is
indexed **downward** (`locals[fp - (uid - 0x13FE)]`) and `fp` starts at the
top of the array. Reads/writes outside the window are ignored (the original
would run past its local area; there is no such memory to corrupt here).
`test_script_call_nested` pins the documented overlap and
`test_script_call_frame_overlap` replays the shipped `frame=1, argc=2` shape.

### Corollary: the array stride

`0x06 idx.addr` computes `base_byte + 2*idx` on a *byte* address. Converted to
the engine's uid space that is **one uid word**, and the local region's
direction flips the sign:

- global base (`uid < 0x13FE`): `uid + idx`
- local base (`uid >= 0x13FE`): `uid - idx`

`expr.c` used `a + b*2` in both cases, which was wrong but not observable at
the time: every shipped writer and reader of a script array went through the
same token pair, so the two errors cancelled, and no shipped site indexed a
window that overlapped a live variable.

**Fixed 2026-12-04** with the tag/token order unchanged: `0x06`/`0x03` step
`+idx` for a global base and `-idx` for a local base (`0x13FE..0x159E`), and a
handle base (`>= 0x159F`) degenerates to `+idx` because the original's
byte-address arithmetic has nowhere else to go. `test_expr` now pins all
three cases (written before the fix, as the note asked); the corpus counts
and the menu oracle are unchanged, as predicted, because the shipped pairs
still cancel -- the difference only shows where the buffer is handed to a
*builtin* (JUNGHIPP res0463 fills `&v072e`.. and passes it to builtin 90, which
reads consecutive uids rather than re-indexing).

## 2. Tokens 0x25/0x26 (`||skip` / `&&skip`) are peeks, and their distance
counts from the opcode

`FUN_1008_1bf2` case 0x25 (`'%'`) and case 0x26 (`'&'`):

```
case 0x25:                                   case 0x26:
  if (*top != 0) {                             if (*top != 0) {
      pc = opcode + 1 + skip;                      pc = opcode + 3;      /* fall through */
      push(1);   ++sp;                         } else {
  } else {                                         pc = opcode + 1 + skip;
      pc = opcode + 3;                             push(0);   ++sp;
  }                                            }
```

Three details, all of which the engine had wrong:

1. the top of stack is **peeked**, never popped, and the constant is pushed on
   top of it when the operator short-circuits (net **+1** stack slot);
2. the skip distance counts **from the byte after the opcode**, so it includes
   its own 2-byte operand;
3. the target is normally the `&&` / `||` that recombines the two values,
   not the end of the expression.

Shipped JUNGHIPP res0463 (record at `+0x0094`, `size=0x21`):

```
... 16 26 09 00 02 fe13 01 0000 16 1c 26 06 00 02 03 14 0f 1c 00
        ^opcode ^skip=9                   ^target (0xAB = opcode+1+9)
```

The pre-fix engine popped the operand (so the following `&&` underflowed the
expression stack) and skipped 2 bytes short (into the middle of the next
token), which failed 6 times per corpus run with `expr: stack underflow`.

`test_expr`'s older short-circuit vectors were written to the engine's off-by-two
convention and passed by accident (their target landed on a `0x00` byte inside
the skipped immediate); they now use the shipped encoding, plus a verbatim
copy of the res0463 shape.

## 3. Interpreter faults are now counted, not dropped

`scene_call_script` used to ignore `jg_script_exec`'s status. JUNGHIPP's
step-cap loop and JUNGOPTS's recursion were therefore invisible to every test.
The scene now splits them:

| counter | meaning | shipped content |
|---|---|---|
| `jg_scene_script_errors` | started then failed: bad record, stack underflow, step cap; plus the 0x1E nesting cap (original: fatal error 0x6A) and locals-window exhaustion | **0 in all 13 containers** |
| `jg_scene_script_noops` | call through a word that is not a type-14 handle; `FUN_1008_cfe2` -> `FUN_1008_669c(0xE, uid)` returns 0 and the original runs nothing | 2 (JUNGHIPP, e.g. fn 0xA63E = uid of res 7023) |

`test_scene` asserts both columns for all 13 containers, and
`jg_dump_frame` prints `script_calls=`/`script_errors=` and fails loudly.

## 4. Menu residual: absent sprites, not animation phase

`tools/compare_frames.py --clusters` (new) groups wrong-index pixels into
connected regions. At tick 0, 20,922 px disagree; the largest regions are:

| px | box | what |
|---|---|---|
| 6,892 | (138,336)-(245,456) | Pumbaa -- **no engine object paints in the box** |
| 5,844 | (188,133)-(291,294) | waterfall = object 0, type-15 `res 71` |
| 1,644 | (335,234)-(395,300) | the frog on the HIPPO HOP sign |
| 974 | (19,85)-(59,139) | parrot at the left edge (palette 221, never painted) |

`res 71` has 15 frames and **frame 0 is a type-13 resource**, so an object
stopped on frame 0 draws nothing; frame 10 is the 101x159 hot(-80,-26) sprite
whose box is `(189,134)-(290,293)`, i.e. the waterfall. Sweeping ticks gives
that box 64.5% at tick 0 and 85.7% at ticks 22/34/76, so the object does
animate -- just not to the reference's frame. 98 of JUNGMAIN's 132 type-15
resources name at least one frame uid that is not type-1 (the original
dispatches frame uids per type through `FUN_1008_669c`), and
`frame_sprite_resolve` only accepts type-1/type-10.

So the next fidelity step is **who advances `obj+0x46` inside a kind 1/15
window** (the open P2 loose end) and the unwired kinds 19/20/22 host
callbacks, not a global animation phase.

`jg_dump_frame --per-object` was measuring non-black pixels *including the
backdrop*, so it printed 307200 for every object; it now diffs against a
backdrop-only frame and reports 15 of JUNGMAIN's 43 objects as painting
nothing.
