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
| 68 | S_063 get object status/visible |
| 90, 91 | S_067/S_069 create type-15 behavior (21-case) |
| 95 | set current type-15 object: global `0x14DC` = uid, push success |
| 98 | abs(x) |
| 101 | create type-15 object by uid (RESGETTYPE gate), push handle |
| 102 | destroy type-15 object (hide + dead) |
| 105 | swap global `0x14E4`, push old |
| 108, 109 | S_072 show/hide (uid or all) |
| 110 | set bool global `0x5A57` = (arg >= 1) |
| 112 | A_025 audio play (scene `builtin` override) |
| 129 | get global `0x14E2` (current object) |
| 130 | set bool global `0x5A58` = (arg != 0) |
| 135, 136 | min / max |
| 139 | get global `0x14D8` (CD drive index) |
| 140 | get global `0x10C4` (function/object handle) |

### Return-only stubs (already correct — return 0)

28-45, 48, 50-56, 59-64, 67, 69-89, 92-94, 96, 97, 103, 106, 113, 119.

### TODO — math/trig (fixed-point, next batch)

49 (angle), 57 (strcmp), 58 (stricmp), 65 (cos), 66 (sin), 99/100 (indexOf),
116 (getchar), 117 (setchar), 118 (strcpy), 121 (fixed add), 122 (fixed mul),
123 (fixed div), 124 (collision), 125 (binary op), 126 (distance),
127 (reflect angle), 128 (sqrt), 133 (quadrant).

**Helper decode progress (2026-12-02):** the trig/geometry builtins call
`JUNGU01.DLL` exports (resident-name ordinals): COSINE=20, GETANGLE=21,
GETQUADRANT=22, SINE=24, COLLIDE=36, DISTANCE=37, REFLECTANGLE=38,
SQUAREROOT=39. They live in JUNGU01 segment 1 and use **x87 floating
point** (FSQRT at seg1 `0x14CB`, FPATAN at `0x1518`) plus a **cosine
lookup table** at seg1 `0x7C10` (16-bit fixed-point values, e.g. `0xd8aa,
0xd8cd, ...`). The remaining unknown before porting is the exact 16-bit
fixed-point scale/angle-unit used on input and output; the NE entry-table
bundle layout for JUNGU01 also needs a clean parser (2- vs 3-byte entry
ambiguity) to land the wrappers.

### TODO — sprite/object wrappers (S_xxx JUNGS01)

107 (helper `0x6246`), 111 (current-object getter/setter), 114 (S_074),
115 (S_075), 131 (S_078), 132 (S_079), 134 (S_048), 138 (S_080).

### TODO — window / GDI / input (low priority, mostly unused)

27 (debug output), 104 (print, unused in shipped scripts), 120 (S_076
window/dialog), 137 (input-device select).
