# Builtin 124 (COLLIDE) — implementation-ready spec

Status: **decoded end-to-end at instruction level** (2026-12-04). Nothing in
this file is `[INFERRED]` unless it says so; every formula below was read out
of `JUNGU01.DLL` segment 1 / `JUNGLE.EXE` segment 1008 and the sine table was
byte-compared against a regenerated one (901/901 entries).

Segment/file mapping used for citations:

- `JUNGU01.DLL` NE segment 1 lives at file offset `0x07B0`, length `0x2E65`
  (NE header at `0x400`, `shift=4`), so **seg1 off = file off − 0x7B0**.
- `JUNGU01.DLL` DGROUP is NE segment 6 at file `0x6770` (len `0x2A82`); the
  DLL reaches it as `DS = 0x0ADB` / `0x0DAD` etc.
- `JUNGLE.EXE` segment 1008 is at file base `0x11E0` (`1008:o = file 0x11E0+o`).
- `JUNGLE.EXE` builtin dispatch: wrapper `1008:1AD4`, table `1008:0C72`
  (114 words, ids 27..140). Entry for 124 = word index 97 = `0x16FE`.

Addresses:

| what | address | notes |
|---|---|---|
| builtin 124 wrapper | `JUNGLE.EXE 1008:16FE` (file `0x28DE`) | pops 8 args, pushes 12 words, `lcall` the DLL |
| **COLLIDE** | `JUNGU01 seg1 0x0EBC` (file `0x166C`) | `enter 0x42`, `lret 0x18` (24 arg bytes) |
| COSINE | `seg1 0x14C8` | 1 word arg, `lret 2`; sine-table lookup ±10000 |
| SINE | `seg1 0x15C2` | 1 word arg, `lret 2` |
| NORMALIZEANGLE | `seg1 0x159C` | `a % 3600`, `+3600` if negative |
| GETANGLE (atan2) | `seg1 0x1526` | `(dx, dy)` 2 words, `lret 4` |
| fixed 32-bit divide | `seg1 0x1922` | 2 longs, `lret 8`, truncates toward zero |
| fixed 32-bit multiply | `seg1 0x19BC` | 2 longs, `lret 8`, low 32 bits |
| FSQRT thunk | `seg1 0x1B84` → `0x23B8`/`0x280C` | pops one long from the x87 stack |
| FPATAN thunk | `seg1 0x1BB0` → `0x2388`/`0x284E` | `atan2(ST1, ST0)` |
| FISTPL thunk | `seg1 0x1BB6` | sets FPU RC = **truncate**, returns long in DX:AX |
| sine table | DGROUP `0x38` (file `0x67A8`) | 901 `i16` entries, `T[900] = 10000` |
| angle scale | DGROUP `0x26A8` **and** `0x26B0` (file `0x8E18`) | 8-byte double `572.9746936176986` |

---

## 1. The 8 call sites (`tools/builtin_usage.py --sites 124`)

All eight are in **JUNGPINB.BIN** (the pinball minigame), all inside type-14
command streams, all in **statement position** (`124(...) ;` — the result word
is popped and discarded).

```
res0712 +0x0027 argc=8 [v13ff, 30000, 30000, 30000, &v1400, &(&v0769+v13fe*2), &v1400, &v1401]
res0713 +0x007e argc=8 [*(&v076c+v13fe*2), *(&v076f+v13fe*2), v13ff, v1400,
                        &v1402, &(&v0769+v13fe*2), &v1402, &v1401]
res0713 +0x0134 argc=8 [v1401, 30000, 30000, 30000, &v1402, &(&v0769+v13fe*2), &v1402, &v1401]
res0714 +0x007e argc=8 [*(&v076c+v13fe*2), *(&v076f+v13fe*2), v13ff, v1400,
                        &v1402, &(&v0769+v13fe*2), &v1402, &v1401]
res0714 +0x0144 argc=8 [v1401, 30000, 30000, 30000, &v1402, &(&v0769+v13fe*2), &v1402, &v1401]
res0715 +0x0035 argc=8 [*(&v076c+v13fe*2), *(&v076f+v13fe*2), v13ff, v1400,
                        &v1402, &(&v0769+v13fe*2), &v1402, &v1401]
res0724 +0x001c argc=8 [*(&v076c+v13fe*2), *(&v076f+v13fe*2), *(&v076c+v13ff*2), *(&v076f+v13ff*2),
                        &(&v0766+v13fe*2), &(&v0769+v13fe*2), &(&v0766+v13ff*2), &(&v0769+v13ff*2)]
res1103 +0x02aa argc=8 [v1402, 30000, 30000, 30000, &(&v0766+v13ff*2), &(&v0769+v13ff*2), &v1403, &v1402]
```

`v13FE`/`v13FF` are frame locals (script parameters); `&v0766 + v13fe*2` is a
**word-array element address** (expr token `0x06` *idx.addr*: `addr + 2*idx`),
so the same four arrays are indexed by an object/ball number.

### 1.1 What the four pointer literals name

The only site that uses `ptrA..ptrD` for both bodies, `res0724`, plus the
post-processing in the same stream, pins the field meaning. `res0724` (whole
resource, `tools/parse7l.py dis JUNGPINB.BIN --res 724`):

```
+0x0000 IF   expr[&v0766[v13fe] &v0766[v13ff] + 0 == ;] else goto L_001c
+0x001a END
L_001c: STMT 124 &v076c[v13fe] &v076f[v13fe] &v076c[v13ff] &v076f[v13ff]
              &v0766[v13fe] &v0769[v13fe] &v0766[v13ff] &v0769[v13ff] callfn(8)
+0x0061 STMT &v0766[v13fe] = 135(&v0766[v13fe], 89)     ; min(speed, 89)
+0x0080 STMT &v0766[v13ff] = 135(&v0766[v13ff], 89)
+0x009f STMT &v0769[v13fe] = &v0769[v13fe] - &v0769[v13fe] % 10   ; quantise angle to whole degrees
+0x00b9 STMT &v0769[v13ff] = &v0769[v13ff] - &v0769[v13ff] % 10
```

So, with `v076C = X[]`, `v076F = Y[]` (they are the 3rd/4th arguments, i.e.
the point pair), `v0766` is the **speed/magnitude** array and `v0769` the
**angle (degrees x 10)** array. `res0713` confirms: `&v1401 = 49(v13ff, v1400,
&v076c[v13fe], &v076f[v13fe])` (49 = atan2 of the two points) and `&v1403 =
&v0769[v13fe] - v1401 + 2700 % 3600` (angle arithmetic on `v0769`), and
`&v0766[v13fe] = 135(&v0766[v13fe], v1402)` (speed clamp).

| script literal | field | array stride (uid words) | engine storage |
|---|---|---|---|
| `0x0766` | entity **speed / magnitude** (`ptrA` for body 1, `ptrC` for body 2) | 2 | uid slot `0x766 + 2*k`, `jg_runtime_var_get/set` |
| `0x0769` | entity **angle, degrees x 10** (`ptrB` body 1, `ptrD` body 2) | 2 | uid slot `0x769 + 2*k` |
| `0x076C` | entity **x** (argument 0 / 2) | 2 | uid slot `0x76C + 2*k` |
| `0x076F` | entity **y** (argument 1 / 3) | 2 | uid slot `0x76F + 2*k` |

The four arrays are 3 uid words apart = **6 bytes apart in DS**, and each
entity strides 2 uid words = 4 bytes. Records therefore look like
`DS 0x23EA..0x23FF` in the original (uid `u` < 0x13FE ⇒ DS `0x151E + 2u`).

**These are plain script variables, not object fields.** No `jg_object`
member is involved and 124 never resolves a handle (no `resolve()`, no
type gate, no descriptor bank access). The "DS-relative object-field
pointers" in the old notes are just `&v` addresses of the script's own
position/speed/angle arrays.

---

## 2. Calling convention (verified instruction-level)

Wrapper `1008:16FE` pops the 8 argument words right-to-left (first pop = last
script argument) and re-pushes 12 words for a `__far __pascal` call:

```
push args[0]            ; x1
push args[1]            ; y1
push args[2]            ; x2
push args[3]            ; y2
push ds ; push args[4]  ; far *ptrA
push ds ; push args[5]  ; far *ptrB
push ds ; push args[6]  ; far *ptrC
push ds ; push args[7]  ; far *ptrD
lcall JUNGU01 COLLIDE
jmp  1008:2CAB          ; shared "push AX as result" exit
```

- 4 + 4x4 = **24 bytes**, matching COLLIDE's `lret 0x18`.
- The wrapper **ignores argc** (it always pops 8), so a script `argc != 8`
  would corrupt the stack in the original; the engine should just require
  `argc >= 8`.
- The pointer arguments are pushed as `segment = DS`, `offset = the script
  argument word`. That word is what expr token `0x04` (**push.addr**,
  `1008:1CDC`) produced, and `1008:1CDC` pushes a **DS address**, not a raw
  uid: `uid < 0x13FE → uid*2 + 0x151E`, else `[0x10AC] + 0x27FC - 2*uid`.
  **The engine's equivalent address space is the uid itself**
  (`expr.c` push.addr pushes the uid), so a pointer argument dereferences
  with `jg_runtime_var_get(rt, (uint16_t)args[k])` /
  `jg_runtime_var_set(...)` — exactly what builtins 121/122/123 already do
  in `pair_at`/`pair_split` (`engine/src/script/runtime.c:900-937`).

  Two corrections from the 2026-12-04 frame decode
  (`findings/script_frames.md`): the local case **descends**, which the engine
  now mirrors (uid 0x13FE+k = the k-th word below the frame base), and
  `idx.addr` must therefore add `2*idx` bytes = **one uid word**, sign-flipped
  inside the locals region — `expr.c`'s `a + b*2` is wrong but currently
  unobservable (every shipped writer and reader shares the token pair).
- COLLIDE's prologue saves `AX` into `DS` (`mov $0x107B,%ax; mov %ax,%ds`);
  `AX` is never cleared, so the early `return` hands the caller the DLL's DS
  value (`0x107B`). On the normal path `AX` ends up holding the last
  `NORMALIZEANGLE` result, i.e. the new `*ptrD`. **All 8 shipped sites
  discard the result**; the port should return the new `*ptrD` on the normal
  path and `0` on the early-out, and document the `0x107B` divergence (a
  segment selector is not reproducible).

COLLIDE frame (args at `bp+6..bp+0x1d`, leftmost first):

```
bp+0x06 ptrD (off)  bp+0x08 (seg)
bp+0x0A ptrC        bp+0x0C
bp+0x0E ptrB        bp+0x10
bp+0x12 ptrA        bp+0x14
bp+0x16 y2
bp+0x18 x2
bp+0x1A y1
bp+0x1C x1
```

---

## 3. The exact algorithm

### 3.1 Prologue: the early-out (CORRECTION to earlier notes)

```
0EC8: les ptrA ; cmpw $0,%es:[bx] ; jne 0EDD      ; *ptrA != 0 -> continue
0ED1: les ptrC ; cmpw $0,%es:[bx] ; jne 0EDD      ; *ptrC != 0 -> continue
0EDA: jmp epilogue                                ; *ptrA == 0 AND *ptrC == 0
```

It is **`*ptrA == 0 && *ptrC == 0`** (both), *not* `||`. `findings/
builtin_port_status.md` and `TODO.md` say "if `*ptrC==0 || *ptrA==0` return 0"
— that is wrong. Nothing is written on this path. `res0724` repeats the same
guard in script form (`&v0766[i] + &v0766[j] == 0`), which is the AND
predicate (sum == 0 only when both are 0 for non-negative speeds).

### 3.2 The collision base angle

```
0EDD: cmpw $0x7530, y1        ; 0x7530 = 30000
0EE2: jne 0EEA
0EE4: ax = x1                 ; **sentinel form**: base angle taken from x1, unnormalised
0EE7: jmp 0F03
0EEA: ax = x2 ; ax -= x1 ; push ax        ; dx = (int16)(x2-x1)
0EF1: ax = y2 ; ax -= y1 ; push ax        ; dy = (int16)(y2-y1)
0EFA: call 0x1526 (GETANGLE)              ; atan2(dy,dx) in degrees x 10
0F00: call 0x159C (NORMALIZEANGLE)
0F03: base = ax                           ; stored at bp-2
```

So: `y1 == 30000` ⇒ **base = x1 verbatim (not normalised, not wrapped into
0..3599)**; otherwise `base = normalize(trunc(atan2(y2-y1, x2-x1) * 1800/PI))`
with 16-bit wrapping subtraction on the deltas. Every shipped `30000` site
uses it as "caller supplies the collision angle directly in `x1`" (e.g.
`res0713 +0x134` passes 900 or 2700 to force a vertical bounce).

### 3.3 Rotate both angle fields into the collision frame

```
0F06: les ptrB ; sub ax,%es:[bx]      ; *ptrB -= base   (16-bit wrap, field updated in place)
0F0C: les ptrD ; sub ax,%es:[si]      ; *ptrD -= base
```

**The fields are decremented before they are read**, so aliasing matters
(`ptrB == ptrD` would subtract twice). No shipped site aliases them.

### 3.4 The four velocity components

Four identical blocks; each is `(magnitude * COS-or-SIN(angle)) / 10000` in
32-bit arithmetic:

```
0F12: push 0 ; push 0x2710          ; the long 10000 stays on the stack as the divisor
0F17: les ptrB ; push *ptrB
0F1F: call 0x14C8 (COSINE)          ; AX = +-10000-scale cos, K&R call that pops only 2 bytes
0F22: les ptrA ; imulw %es:[bx]     ; DX:AX = (int16)*ptrA * (int16)cos
0F28: push dx ; push ax             ; long dividend
0F2C: call 0x1922                   ; 32-bit / 10000, truncating
```

which yields (all `i16`/`i32` arithmetic, truncation toward zero):

```
cA = ((int16)*ptrA * COS(*ptrB)) / 10000      ; body 1, normal component
sA = ((int16)*ptrA * SIN(*ptrB)) / 10000      ; body 1, tangential
cC = ((int16)*ptrC * COS(*ptrD)) / 10000      ; body 2, normal
sC = ((int16)*ptrC * SIN(*ptrD)) / 10000      ; body 2, tangential
```

(The `push 0; push 0x2710` pair is not an argument of COSINE — `0x14C8` has a
one-word signature and `lret 2`; it is the divisor long that the *next*
`0x1922` call picks up. Reproduce the math, not the stack trick.)

### 3.5 Magnitudes: swap the normal components

```
0F9E..0FC4: sqrt( cC*cC + sA*sA )      ; 32x32->32 muls, ADD/ADC, fildl, FSQRT, FISTPL(trunc)
0FDF: les ptrA ; mov ax,%es:[bx]      ; *ptrA = that value (low word)
0FE2..1008: sqrt( sC*sC + cA*cA )
1023: les ptrC ; mov ax,%es:[bx]      ; *ptrC = that value
```

This is the cross pairing on purpose: body 1 keeps its own tangential
component `sA` and takes body 2's normal component `cC`; body 2 keeps `sC`
and takes `cA`. **It is a perfectly elastic equal-mass exchange of the
normal components** (in the rotated frame) — a head-on pair simply trades
speeds and reverses both headings (see vector V1).

### 3.6 Angles: rotate the new vectors back

```
1026: fildl sA ; fildl cC ; call 0x1BB0 (FPATAN)   ; atan2(sA, cC)
1033: fmull [DGROUP:0x26B0]                        ; * 572.9746936176986
103A: call 0x1BB6 (FISTPL, RC=truncate)
103D: add base,%ax
1043: call 0x159C (NORMALIZEANGLE)
1049: les ptrB ; mov ax,%es:[bx]                   ; *ptrB = normalize(base + atan2(sA,cC)*K)
104C..106F: same for atan2(sC, cA) -> *ptrD
```

### 3.7 Write order (matters)

`*ptrA` (0FDF), `*ptrC` (1023), `*ptrB` (1049), `*ptrD` (106F). All four
component/magnitude *reads* happen before the first store, but `ptrA` and
`ptrC` are separate stores — so when a script passes the **same** address for
`ptrA` and `ptrC` (`res0712`, and both `res0713/0714/0715` sites, which pass
`&v1402` twice), the `ptrC` write wins. The aliasing is used deliberately:
`res0713` then reads `v1402` as `| m * cos(theta - base) |` (body 2's
magnitude) and clamps the ball speed with it (`135(&v0766[i], v1402)`).

### 3.8 Full reference implementation (verified)

```c
/* JUNGU01 COLLIDE, seg1 0x0EBC. Constants/tables are the DLL's own. */
static void collide(uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2,
                    int16_t *ptrA, int16_t *ptrB,
                    int16_t *ptrC, int16_t *ptrD)
{
    if (*ptrA == 0 && *ptrC == 0) return;                  /* AX = DS garbage in the original */

    int16_t base;
    if (y1 == 30000) {
        base = (int16_t)x1;                                /* caller-supplied angle, NOT normalised */
    } else {
        int16_t dx = (int16_t)(x2 - x1);                   /* 16-bit wrapping deltas */
        int16_t dy = (int16_t)(y2 - y1);
        base = (int16_t)norm3600(getangle(dx, dy));
    }

    *ptrB = (int16_t)(*ptrB - base);                       /* wrap; read AFTER the decrement */
    *ptrD = (int16_t)(*ptrD - base);

    int32_t cA = div10000((int32_t)(int16_t)*ptrA * cos_tbl(*ptrB));
    int32_t sA = div10000((int32_t)(int16_t)*ptrA * sin_tbl(*ptrB));
    int32_t cC = div10000((int32_t)(int16_t)*ptrC * cos_tbl(*ptrD));
    int32_t sC = div10000((int32_t)(int16_t)*ptrC * sin_tbl(*ptrD));

    int32_t s1 = cC * cC + sA * sA;                        /* 32-bit wrap, then fildl */
    int32_t s2 = sC * sC + cA * cA;
    *ptrA = (int16_t)(int32_t)sqrt_trunc((double)s1);      /* FSQRT + FISTPL truncate */
    *ptrC = (int16_t)(int32_t)sqrt_trunc((double)s2);
    /* The original adds the base with a 16-bit `add`, so wrap first. */
    *ptrB = (int16_t)norm3600((int16_t)(base + atan2_deg10_trunc(sA, cC)));
    *ptrD = (int16_t)norm3600((int16_t)(base + atan2_deg10_trunc(sC, cA)));
}
```

`div10000`, `sqrt_trunc`, `atan2_deg10_trunc` all **truncate toward zero**
(FPU control word is forced to RC=truncate before every `FISTPL`), unlike the
existing `jg_cos_deg10`/`jg_atan2_deg10`/`jg_isqrt` in `runtime.c` which use
`llround`. Do not reuse those for 124 if bit-exactness is wanted.

---

## 4. The JUNGU01 helper at "0x1726" — what it really is

The old note ("the `0x1726` fixed-point multiply") is a mis-addressed call
site, not a function. `seg1 0x1726` lands **inside COLLIDE** on
`mov %dx,-0x0C(%BP)` (the high word of `cC`'s store). The helpers that must be
replicated exactly are:

| helper | exact semantics |
|---|---|
| `0x1922` (long divide) | 2 longs → long, **truncating toward zero**; sign extracted, magnitudes divided, `NEG` if signs differ. Here always `… / 10000`. |
| `0x19BC` (long multiply) | 2 longs → low 32 bits; fast path when both high words are 0 (`MUL`), else 4-word shift/add. Inputs here are ≤ 32767, so plain `(int32_t)a * b`. |
| `0x159C` (normalize) | `r = a % 3600` (C remainder, sign of dividend); `if (r < 0) r += 3600`. |
| `0x1526` (GETANGLE) | `filds dy; filds dx; FPATAN; * [DGROUP:0x26A8]; FISTPL(trunc)`; `if (a < 0) a += 3600`. **Only one** `+3600` correction (atan2 range is ±1800). |
| `0x14C8` (COSINE) | `a = norm(a - 900)`; `r = a % 900`; `neg = a < 1800`; `if (!neg) a -= 1800`; `if (a >= 900) r = 900 - r`; `v = T[r]`; `return neg ? -v : v`. |
| `0x15C2` (SINE) | `a = norm(a)`; `neg = a >= 1800`; `if (neg) a -= 1800`; `r = a % 900`; `if (a >= 900) r = 900 - r`; `v = T[r]`; `return neg ? -v : v`. |
| `0x1B84` / `0x1BB0` / `0x1BB6` | FSQRT / FPATAN / `FISTPL` with RC = truncate (32-bit signed result in DX:AX). |

**The table** (`DGROUP:0x38`, i.e. file `0x67A8`, 901 × `int16`) is exactly

```
T[i] = (int16_t) floor(10000 * sin(i * PI / 1800) + 0.5),  i = 0..900,  PI = 3.1415
```

Verified 901/901 against the DLL bytes (naive `trunc` differs in 334 entries,
`round` with exact `pi` in 93, `round` with `PI = 3.1415` in **0**). Values:
`T[0]=0, T[1]=17, T[2]=35, T[450]=7071, T[898..900]={10000,10000,10000}`.

**The angle scale constant** is the 8-byte double at `DGROUP:0x26A8` (GETANGLE)
and `DGROUP:0x26B0` (COLLIDE's atan2), byte-identical:
`572.9746936176986 == 1800 / 3.1415`. It is *not* `1800/pi` (572.9577951) —
the original uses **PI = 3.1415** throughout (table and angle scale alike).
Using exact pi shifts results by up to ~0.05 degrees x 10 on large angles.

`findings/builtin_port_status.md` says "cosine table at seg1 `0x7C10` stores
32-bit values around ±10000" — the real table is 16-bit, in DGROUP at `0x38`,
and `0x7C10` is not it. COSINE/SINE are **table lookups with no
interpolation** (quantisation up to 1 unit, i.e. 0.0001).

---

## 5. Corrections to the earlier decode (2026-12-02 note)

1. Early-out is `*ptrA == 0 && *ptrC == 0`, not `||`.
2. The angles are decremented in place *before* the cos/sin reads (so aliasing
   `ptrB == ptrD` double-subtracts).
3. The magnitude rewrite **exchanges the normal components**:
   `*ptrA = |(cC, sA)|`, `*ptrC = |(cA, sC)|`, and the angle rewrites use the
   matching atan2 pairs `atan2(sA, cC)`, `atan2(sC, cA)` — a cross pairing,
   not "recompute each object's own vector".
4. The `y1 == 30000` sentinel (base angle = `x1`, unnormalised) was missing.
5. Rounding is **truncation**, and the angle constant is `1800/3.1415`.
6. The result word is `*ptrD` (normal path) / the DS selector `0x107B`
   (early-out); no shipped site reads it.
7. `0x1726` is not a helper (see §4).
8. `*ptrC`'s magnitude result overwrites `*ptrA`'s when the two pointers are
   equal — used deliberately in five of the eight sites.

---

## 6. Edge cases the port must survive

| case | original behaviour | port |
|---|---|---|
| `*ptrA == 0 && *ptrC == 0` | return, **no writes** | same |
| sentinel `y1 == 30000` with \|x1\| near 32000 | `base + atan2` wraps in 16 bits before NORMALIZEANGLE | the engine wraps; unreachable from the 8 shipped sites (they pass 900/2700/`v1401`), and the earlier §3.8 text had missed the wrap |
| pointer word >= 0x159F / an index crossing 0x13FE | unreachable | engine uid store: handle-space writes are dropped, reads synthesised, and the local window starts at 0x13FE -- documented divergences, no shipped site does either |
| only one magnitude 0 | runs; the 0 side yields `cA/sA = 0`, `atan2(0,0) = 0` (x87 FPATAN of (0,0) = 0) | `atan2(0,0)` must yield 0, not NaN (C `atan2(0,0)` is 0 — OK) |
| `y1 == 30000` | base = `x1` raw; `x2`,`y2` never read | same |
| base out of `0..3599` (sentinel misuse) | `*ptrB/ *ptrD` wrap mod 65536; cos/sin normalise internally; the final angles add the raw base and then normalise | keep base as `int16_t` and normalise only at the end |
| angle fields negative after the subtraction | `norm()` inside COS/SIN; final `norm()` | `a % 3600 + 3600 if < 0` |
| magnitudes > 32767 | `imulw` treats them as signed; `FISTPL` result may exceed 32767 → low word wraps | keep `int16_t` casts on the loads/stores |
| `cC*cC + sA*sA` overflow (`|m|` near 32767 on both) | 32-bit wrap can go negative → FSQRT invalid → `FISTPL` stores `0x80000000`, low word = 0 | cast through `int32_t` and accept the same garbage; do not clamp |
| `sqrt` non-integer | truncates (e.g. `sqrt(9805) = 99.02 → 99`) | truncate, never round |
| aliased `ptrA == ptrC` | `ptrC` written last | preserve store order |
| aliased `ptrB == ptrD` | both decremented, then read twice | preserve order (or document divergence) |
| pointer word ≥ `0x159F` (handle space) | plain DS write | engine `jg_runtime_var_set` **drops** it — document; no shipped site does it |
| pointer arithmetic crossing `0x13FE` | original stays inside the static table (`0x151E+2u`, continuous); engine's uid space would jump into the local window | only reachable with an out-of-range index; note it in a comment |

---

## 7. Port plan

**Where:** `engine/src/script/runtime.c`, a new `case 124:` in `builtin_cb`
(after `case 131/132`, before `135`), plus static helpers next to the
existing `jg_cos_deg10`/`jg_atan2_deg10` block (`runtime.c:840-880`).
No scene override is needed: 124 touches nothing but the runtime's variable
store (`scene_builtin` in `scene.c:260` should stay untouched).

**Reaching the storage.** No new plumbing: `args[4..7]` are uid-space
addresses exactly like 121/122/123's `&pi`/`&pf`:

```c
case 124: {                          /* COLLIDE (JUNGU01 ord 36, seg1 0x0ebc) */
    if (argc < 8) return 0;
    uint16_t aA = (uint16_t)args[4], aB = (uint16_t)args[5];
    uint16_t aC = (uint16_t)args[6], aD = (uint16_t)args[7];
    int16_t m1 = (int16_t)jg_runtime_var_get(rt, aA);
    int16_t m2 = (int16_t)jg_runtime_var_get(rt, aC);
    if (m1 == 0 && m2 == 0) return 0;          /* nothing written */
    ...                                        /* §3.8 */
    jg_runtime_var_set(rt, aA, nm1);
    jg_runtime_var_set(rt, aC, nm2);           /* last writer wins when aA == aC */
    jg_runtime_var_set(rt, aB, n1);
    jg_runtime_var_set(rt, aD, n2);
    return n2;                                  /* the original returns *ptrD here */
}
```

Careful details:

- Read `*ptrB`/`*ptrD` **after** writing the decremented values back (the
  original stores the decrement into the field, then dereferences it). Either
  write the decrement with `jg_runtime_var_set` and read it back, or keep the
  decremented `int16_t` locally and use it for the cos/sin — but then the
  intermediate values differ if `aB == aD`. Simplest faithful order:
  `var_set(aB, r1); var_set(aD, r2);` then `var_get(aB)`, `var_get(aD)`.
- Scalar arguments must be word-truncated: `(int16_t)args[0..3]`.
- New helpers (keep them `static`, ~30 lines total):
  `jg_pi_jg = 3.1415`, a lazily-built `static int16_t sine_tbl[901]`
  (`floor(10000*sin(i*3.1415/1800)+0.5)`), `cos_tbl`, `sin_tbl`,
  `atan2_deg10_trunc` (`(int32_t)(atan2(dy,dx) * 1800/3.1415)`, C cast =
  truncation), `sqrt_trunc` (`(int32_t)sqrt((double)x)`).
  `libm` is already linked (`#include <math.h>` is in the file).
- Keep `jg_runtime_var_set`'s int16 truncation (it is a word store) and
  `jg_runtime_var_get`'s int32 return; cast at both ends.
- Do **not** change 49/65/66/126/128/133 in this task. They currently use
  `llround` + exact pi; a follow-up could point them at the new table
  helpers (the existing `test_builtin_math` windows are ±1 so they would
  still pass), but that is a separate change with its own review.

---

## 8. Test vectors (hand-checkable, generated from §3.8)

`(x1,y1,x2,y2 | m1,a1,m2,a2)` → `(m1',a1',m2',a2')`; addresses
`ptrA=&m1, ptrB=&a1, ptrC=&m2, ptrD=&a2`.

| # | input | expected | why it is interesting |
|---|---|---|---|
| V1 | `100,100,200,100 \| 1000,0,1000,1800` | `1000,1800,1000,0` | head-on: speeds trade, headings reverse |
| V2 | `0,0,100,100 \| 800,0,800,1800` | `799,2700,799,900` | diagonal normal (base 450); 799 shows the `(800*7071)/10000 = 565` truncation |
| V3 | `100,100,200,100 \| 1000,900,500,2700` | `1000,900,500,2700` | pure tangential pair: nothing changes |
| V4 | `500,-300,100,100 \| 1200,600,900,2400` | `1181,337,922,2053` | asymmetric: base 1350, negative atan2 wraps to 337 |
| V5 | `100,100,200,100 \| 0,0,500,0` | `500,0,0,0` | only one magnitude zero: still runs (NOT an early-out) |
| V6 | `100,100,200,100 \| 0,0,0,0` | unchanged | early-out, no writes at all |
| V7 | `900,30000,30000,30000 \| 40,0,40,0` | `40,0,40,0` | sentinel "set velocity", no-op |
| V8 | `1800,30000,30000,30000 \| 5,2700,5,0` | `7,3150,0,1800` | sentinel + `sqrt(50)=7.07 → 7` quantisation; `m2 = 0` |
| V9 | `30000,30000,30000,30000 \| 100,1000,100,1000` | `99,1000,99,1000` | base = raw `x1` (30000); magnitude 100 → 99 proves the truncating fixed point |
| V10 | `0,0,0,0 \| 1000,1000,20000,2700` | `984,900,20000,2696` | `atan2(0,0)=0` base, 32-bit path, negative `atan2` truncation |

Worked example, V2 (`tools/parse7l.py`-free, all integers):

```
base   = GETANGLE(dx=100, dy=100)                     = trunc(atan2(1,1)*1800/3.1415) = trunc(450.013) = 450
a1'    = 0 - 450    = -450        a2' = 1800 - 450 = 1350
COS(-450) = T[450] = 7071         SIN(-450) = -T[450] = -7071
COS(1350) = -T[450] = -7071       SIN(1350) = +T[450] = +7071
cA = 800*7071/10000 = 565 (trunc 565.68)   sA = -565
cC = -565                                  sC = +565
m1' = sqrt(565^2 + 565^2) = sqrt(638450) = trunc(799.03) = 799
m2' = 799
a1' = norm(450 + trunc(atan2(-565,-565)*572.9746936)) = norm(450 - 1350) = 2700
a2' = norm(450 + trunc(450.013*... )) see above                          = 900
```

Unit test skeleton (`engine/tests/test_runtime.c`, alongside
`test_builtin_fixed_point` at line 1649; use the existing `e_imm`/`e_addr`/
`e_call` helpers and an eight-argument `collide_call()` in the same style):

```c
static int collide_call(jg_runtime *rt, int32_t x1,int32_t y1,int32_t x2,int32_t y2,
                        uint16_t aA, uint16_t aB, uint16_t aC, uint16_t aD);
/* V1: */ var_set(rt,0x200,1000); var_set(rt,0x201,0); var_set(rt,0x202,1000); var_set(rt,0x203,1800);
          collide_call(rt,100,100,200,100, 0x200,0x201,0x202,0x203);
          CHECK(var_get(rt,0x200)==1000 && var_get(rt,0x201)==1800);
          CHECK(var_get(rt,0x202)==1000 && var_get(rt,0x203)==0);
/* V6 early-out: */ ... CHECK(words unchanged) and CHECK(result == 0);
/* V9 aliasing: */ pass aA == aC for a 1000/1000 head-on pair and CHECK the
          single cell ends up holding the *ptrC* result (1000).
```

Also worth asserting `test_builtin_collide` covers: exactly the ten vectors
above (exact equality, no tolerance), the early-out leaving all four cells
untouched, and the aliased-`ptrA == ptrC` order.

### Corpus test idea

`engine/tests/test_scene.c` already has the precedent for an independent,
corpus-wide check (`test_hit_tests` runs over every composite object). For
124 the harness can be much cheaper, and it protects the *address plumbing*
(which is where a port silently breaks):

1. Open `JUNGPINB.BIN` and walk every type-14 resource with the same operand
   stack model as `tools/builtin_usage.py` (a ~60-line C helper, or export a
   table with `python3 tools/builtin_usage.py /home/evan/Games/Jungle --sites 124`
   -- pasted into the test as a fixture with a regeneration comment) and
   assert **8 sites** are found, with the per-site `(resource, offset, argc)`
   triples matching. The count is the regression alarm: if the operand-stack
   model or the record framing drifts, this test goes red before the builtin
   does.
2. For each site, resolve the four pointer tokens through `idx.addr`
   arithmetic and assert they land in the shipped ranges
   (`0x766/0x769/0x76C/0x76F + 2k` or `0x1400..0x1403`) and that
   `0x76C[k]`/`0x76F[k]` are read as x/y, i.e. the mapping in §1.1.
3. Run the builtin with recordered input pairs (magnitudes 0..120, angles
   0..3599, positions on a small grid) through both the C builtin and a
   ~40-line C re-statement of §3.8 written *independently* in the test
   (like `gt_collide` in `test_hit_tests`), then compare exactly. This is the
   cheap, exhaustive version of the vector table (e.g. 121 x 361 x 4 cases).
4. Invariants over the same sweep (these catch a wrong pairing without any
   golden model): (a) both angles in `0..3599`; (b) both magnitudes in
   `0..46340`; (c) `|m1'^2 + m2'^2 - (m1^2 + m2^2)| <= 8*(m1+m2) + 8`
   (the exchange preserves the velocity sum-of-squares exactly in exact
   arithmetic; only the four `/10000` truncations and the two `sqrt`
   truncations perturb it); (d) when `ptrA == ptrC` and `ptrD`'s angle equals
   the base angle, body 1's angle is *unchanged* and its new magnitude equals
   `|m * cos(theta - base)| / 10000` recomputed independently — this is the
   exact idiom `res0713 +0x134` relies on.

---

## 9. Ghidra questions

1. **`0x1B84` / `0x1BB0` / `0x1BB6` are x87 thunks into the FPU emulator**
   (`jmp 0x23B8` with `dx=0x23CC`, `jmp 0x2388` with `dx=0x242C`,
   `jmp 0x2388`… then `0x280C`/`0x284E`). Semantics inferred from argument
   count and use (sqrt for the one-operand case, atan2 for the two-operand
   case, `FISTPL` with RC=truncate for `0x1BB6`). A decompiler pass over
   `0x2388/0x23B8/0x280C/0x284E` would confirm the opcode mapping.
2. **Decode `seg1 0x0EBC` with Ghidra and paste the decompiled C** into this
   file: the instruction-level reading in §3 is complete, but a reviewer
   wants the high-level form (in particular the cross pairing in §3.5/3.6).
3. **Token numbering check.** `1008:1CDC` (expr token 4 = push.addr) pushes a
   computed *DS address*, `1008:1D0A` (token 5) does `addr += idx*2`, and
   `1008:1D22` (token 6) is a **write through an address**. That ordering does
   not match `engine/src/script/expr.c` (0x05 = deref, 0x06 = idx.addr).
   Confirm the real token table (39 entries at `1008:1C2A`) — 124's port
   depends only on *push.addr* (settled), but if 0x05/0x06 are swapped in the
   engine, every array-pointer call site miscomputed its address and the
   port would faithfully reproduce garbage.
4. **COSINE range check**: confirm `DGROUP:0x38` really holds 901 entries and
   that nothing between `0x38` and the next symbol is another table form
   (a 32-bit variant was previously claimed at "seg1 0x7C10").
5. **Where `v0766/v0769/v076C/v076F` are initialised** (which stream writes
   the ball arrays) — not needed for the port, but it would let the corpus
   test run the real pinball values instead of a synthetic sweep.

---

## 10. Evidence appendix (raw disassembly, seg1 / 1008 offsets)

COLLIDE `seg1 0x0EBC` — prologue, early-out, base angle, frame rotation:

```
0EBC: b8 7b 10            mov    $0x107b,%ax          ; this AX value is what the early return hands back
0EBF: c8 42 00 00         enter  $0x42,$0x0
0EC3: 57 56 1e            push di; push si; push ds
0EC6: 8e d8               mov    %ax,%ds
0EC8: c4 5e 12            les    0x12(%bp),%bx        ; ptrA
0ECB: 26 83 3f 00         cmpw   $0x0,%es:(%bx)
0ECF: 75 0c               jne    0x0EDD
0ED1: c4 5e 0a            les    0x0a(%bp),%bx        ; ptrC
0ED4: 26 83 3f 00         cmpw   $0x0,%es:(%bx)
0ED8: 75 03               jne    0x0EDD
0EDA: e9 95 01            jmp    0x1072               ; both zero -> epilogue
0EDD: 81 7e 1a 30 75      cmpw   $0x7530,0x1a(%bp)    ; y1 == 30000 ?
0EE2: 75 06               jne    0x0EEA
0EE4: 8b 46 1c            mov    0x1c(%bp),%ax        ; base = x1
0EE7: eb 1a               jmp    0x0F03
0EEA: 8b 46 18            mov    0x18(%bp),%ax        ; x2
0EED: 2b 46 1c            sub    0x1c(%bp),%ax        ; - x1
0EF0: 50                  push   %ax
0EF1: 8b 46 16            mov    0x16(%bp),%ax        ; y2
0EF4: 2b 46 1a            sub    0x1a(%bp),%ax        ; - y1
0EF7: 50                  push   %ax
0EFA: e8 79 fe            call   0x1526               ; GETANGLE(dx,dy)
0EFD: 50                  push   %ax
0F00: e8 e9 fe            call   0x159c               ; NORMALIZEANGLE
0F03: 89 46 fe            mov    %ax,-0x2(%bp)        ; base
0F06: c4 5e 0e            les    0x0e(%bp),%bx        ; ptrB
0F09: 26 29 07            sub    %ax,%es:(%bx)        ; *ptrB -= base
0F0C: c4 76 06            les    0x06(%bp),%si        ; ptrD
0F0F: 26 29 04            sub    %ax,%es:(%si)        ; *ptrD -= base
```

Component block 1 (`cA`); blocks 2/3/4 are byte-identical with `0x0e`/`0x06`
(ptrB/ptrD) for the angle and `0x12`/`0x0a` (ptrA/ptrC) for the magnitude,
and `0x14c8` (COSINE) swapped for `0x15c2` (SINE) in blocks 2 and 4:

```
0F12: 6a 00               push   $0x0                 ; long 10000 ...
0F14: 68 10 27            push   $0x2710              ; ... divisor, left on the stack
0F17: c4 5e 0e            les    0x0e(%bp),%bx        ; ptrB
0F1A: 26 ff 37            push   %es:(%bx)
0F1F: e8 f6 fd            call   0x14c8               ; COSINE (pops 2 bytes only)
0F22: c4 5e 12            les    0x12(%bp),%bx        ; ptrA
0F25: 26 f7 2f            imulw  %es:(%bx)            ; dx:ax = *ptrA * cos
0F28: 52 50               push dx; push ax
0F2C: e8 43 02            call   0x1922               ; /10000 by the long left above
0F2F: 89 46 fa            mov    %ax,-0x6(%bp)        ; cA low
0F32: 89 56 fc            mov    %dx,-0x4(%bp)        ; cA high
```

Magnitude 1 (`sqrt(cC^2 + sA^2)`) and magnitude 2, then the two angle
rewrites:

```
0F9E: push -0x0c; push -0x0e; push -0x0c; push -0x0e   ; cC, cC
0FAC: e8 5d 02            call   0x19bc               ; 32x32 -> 32 multiply
0FAF: push -0x08; push -0x0a; push -0x08; push -0x0a   ; sA, sA
0FB5: c4 5e ...           (mov ax,si / mov dx,di = keep product 1)
0FC1: e8 48 02            call   0x19bc
0FC4: 03 f0               add    %ax,%si
0FC6: 13 fa               adc    %dx,%di              ; si:di = cC^2 + sA^2
0FCE: 9b db 46 de         fildl  -0x22(%bp)
0FD4: e8 fd 03            call   0x1b84               ; FSQRT
0FD9: e8 2a 04            call   0x1bb6               ; FISTPL (RC = truncate) -> DX:AX
0FDC: c4 5e 12            les    0x12(%bp),%bx        ; ptrA
0FDF: 26 89 07            mov    %ax,%es:(%bx)        ; *ptrA = new magnitude
0FE2: push -0x10; push -0x12; push -0x10; push -0x12   ; sC, sC
0FF0: e8 19 02            call   0x19bc
0FF3: push -0x04; push -0x06; push -0x04; push -0x06   ; cA, cA
1005: e8 04 02            call   0x19bc
1008: 03 f0               add    %ax,%si
100A: 13 fa               adc    %dx,%di              ; si:di = sC^2 + cA^2
1018: e8 b9 03            call   0x1b84               ; FSQRT
101D: e8 e6 03            call   0x1bb6
1020: c4 5e 0a            les    0x0a(%bp),%bx        ; ptrC
1023: 26 89 07            mov    %ax,%es:(%bx)        ; *ptrC = new magnitude
1026: 9b db 46 f6         fildl  -0x0a(%bp)            ; sA
102A: 9b db 46 f2         fildl  -0x0e(%bp)            ; cC  -> FPATAN(ST1,ST0) = atan2(sA,cC)
1030: e8 cd 03            call   0x1bb0               ; FPATAN
1033: 9b dc 0e b0 26      fmull  0x26b0               ; * 572.9746936176986
103A: e8 c9 03            call   0x1bb6               ; truncate
103D: 03 46 fe            add    -0x2(%bp),%ax        ; + base
1043: e8 a6 fd            call   0x159c               ; NORMALIZEANGLE
1049: 26 89 07            mov    %ax,%es:(%bx)        ; *ptrB  (bx = ptrB from 1046)
104C: 9b db 46 ee         fildl  -0x12(%bp)            ; sC
1050: 9b db 46 fa         fildl  -0x06(%bp)            ; cA
1056: e8 a7 03            call   0x1bb0               ; atan2(sC,cA)
1059: 9b dc 0e b0 26      fmull  0x26b0
1060: e8 a3 03            call   0x1bb6
1063: 03 46 fe            add    -0x2(%bp),%ax
1069: e8 80 fd            call   0x159c
106F: 26 89 07            mov    %ax,%es:(%bx)        ; *ptrD  (bx = ptrD from 106C)
1072: 1f 5e 5f c9         pop ds; pop si; pop di; leave
1076: ca 18 00            lret   $0x18
```

Wrapper tail (`JUNGLE.EXE 1008:16FE`, file `0x28DE`) — the 8 pops and the
12-word push that proves the argument order:

```
1775: a1 ac 40            mov    0x40ac,%ax ; dec ax ; mov %ax,0x40ac   ; 8th pop = x1
1780: ff b7 0e 07         push   0x70e(%bx)        ; x1  (first pushed -> leftmost arg)
1784: ff 76 f6            push   -0x0a(%bp)        ; y1
1787: ff 76 f8            push   -0x08(%bp)        ; x2
178A: ff 76 fa            push   -0x06(%bp)        ; y2
178D: 1e / ff 76 fc       push ds ; push -0x04(%bp)  ; ptrA
1791: 1e / ff 76 fe       push ds ; push -0x02(%bp)  ; ptrB
1795: 1e / 57             push ds ; push di          ; ptrC
1797: 1e / 56             push ds ; push si          ; ptrD
1799: 9a ff ff 00 00      lcall  0x0000:0xffff      ; the DLL thunk (lret 0x18 pops 24 bytes)
179E: e9 2a 03            jmp    0x2cab             ; shared exit: push AX as the builtin result
```

The pop sequence at `1008:16FE..0x1775` is `si`, `di`, `-0x2`, `-0x4`,
`-0x6`, `-0x8`, `-0x0a`, then the stack word — i.e. first pop = script arg 7
(`ptrD`), last pop = `x1`.

Table / constant provenance (checked against the file bytes):

```
sine table   DGROUP:0x0038 (file 0x67A8), 901 x i16, T[i] = round(10000*sin(i*3.1415/1800))
             T[0]=0 T[1]=17 T[2]=35 T[450]=7071 T[898]=T[899]=T[900]=10000
             (0 mismatches vs the formula; exact-pi round differs in 93 entries)
angle scale  DGROUP:0x26A8 == DGROUP:0x26B0, 8 bytes 15 dd 2a 2c cc e7 81 40
             = 572.9746936176986 = 1800/3.1415
```


---

## 11. Ghidra answers (2026-12-03)

**Q3 (token numbering) — RESOLVED: the engine is correct, the concern was a
mis-read address.** The expression VM is `JUNGLE.EXE 1008:1BF2` (file
0x2DD2 — the old "0x2DD2" citation was a file offset). Decompiled, its
token dispatch gives:

| token | body |
|---|---|
| 0x03 | `stack--; [top] = *(u16*)((base) + (idx)*2)` — indexed **read** |
| 0x04 | `push 0x151E/0x27FC + uid*2` — push **address** |
| 0x05 | `[top] = *(u16*)*[top]` — **deref** |
| 0x06 | `stack--; [top] = base + idx*2` — **element address** |
| 0x08 | `*(u16*)[top] = next; [top] = value` — **store through address** |

So tokens 4/5/6 are exactly `push.addr` / `deref` / `idx.addr` as in
`findings/stream_expr_tokens.csv` and `engine/src/script/expr.c`; 0x08 is the
store (the "write" the raw disassembly at 1D22 shows). No engine bug, and
the 124 port need not treat array-pointer call sites as suspect.

**Q1/Q2 (x87 thunks, seg1 0x0EBC decompile) — not answerable here.**
JUNGU01.DLL is not loaded in the active Ghidra project (JUNGLE.EXE only), so
no decompiler pass is available. The instruction-level decode, the
regenerated 901-entry sine table (901/901) and the reference implementation
in §3.8 are the authoritative record until the DLL is imported.

**Q4 (COSINE range) — already settled by the scout:** DGROUP `0x38` holds
901 `i16` entries, `T[900] = 10000`, byte-compared against a regenerated
table; no 32-bit variant exists at "seg1 0x7C10" (that was a file offset).

**Q5** (where the pinball arrays are initialised) — not needed for the port;
the synthetic sweep in §8 covers the formula.
