# Sprite object struct + position ordinals (confirmed via Ghidra on JUNGS01.DLL)

Imported JUNGS01.DLL into Ghidra (NE, 219 functions) and decompiled the
sprite-object accessor ordinals. This pins the object layout the earlier
`dll_export_notes.csv` inferred. All offsets are byte offsets into the
sprite-object struct (the `param_3`/`param_4` object pointer in the S_* bodies).

## Object struct layout (word-pair fields)

| offset | field | set by |
|---|---|---|
| +0x04 / +0x06 | current rect LEFT / TOP | (not set by a direct S_* accessor seen so far) |
| +0x08 / +0x0A | current rect RIGHT / BOTTOM | S_033 |
| +0x0C / +0x0E | previous-rect erase cache | S_035 |
| +0x10 / +0x12 | previous-rect erase cache (2nd half) | S_050 |
| +0x14 / +0x16 | Timer B due-time | S_036, S_041, S_059 |
| +0x18 / +0x1A | Timer A due-time | S_036, S_040 |
| +0x1C / +0x1E | Timer interval | S_041 |
| +0x20 / +0x22 | second interval | S_036 |
| +0x28 / +0x2A | (S_043 reads) | |
| +0x2E | sub-part array (12-byte entries) | S_051 |
| +0x30 | animation-frame array (4-byte entries) | |
| +0x32/+0x34 | behavior array (allocator/register) | |
| +0x38 | group id | S_044 |
| +0x3C | word | S_034 |
| +0x40 / +0x44 / +0x46 | frame fields | S_043 |
| +0x4C | sub-part count | |
| +0x4E | status byte (active/visible) | S_025, S_043, S_063 |
| +0x50 | bool flag | S_046 |
| +0x56 / +0x57 | flags | S_025 |
| +0x58 | flag | S_049 |
| +0x5A | byte | S_004 |
| +0x450 | word | S_040 |
| +0x45C | busy word | S_030 |

## Decompiled bodies (key ones)

```c
void S_033(u16 a, u16 b, obj *o)   { o->w8  = a; o->wA = b; }          // right/bottom
void S_035(u16 a, u16 b, obj *o)   { o->wC  = a; o->wE = b; }          // prev rect
void S_050(u16 a, u16 b, obj *o)   { o->w10 = a; o->w12 = b; }         // prev rect 2
void S_040(u16 a, u16 b, u16 c, obj *o) { o->w18 = b; o->w1A = c; o->w450 = a; }
void S_034(u16 a, obj *o)          { o->w3C = a; }
void S_004(u8  a, obj *o)          { o->b5A = a; }
void S_046(int a, obj *o)          { o->b50 = (a == 0) ? 0 : 1; }
bool S_060(u16 *out, u16 u, obj *o){ out[0]=o->w4; out[1]=o->w6; out[2]=o->w8; out[3]=o->wA; return o!=0; }
bool S_054(u16 *out, u16 u, u16 *p){ out[0]=p[0]; out[1]=p[1]; return p!=0; }
```

S_036 sets +0x20/+0x22 then computes BOTH due-times from timeGetTime +
interval. S_041 sets +0x1C/+0x1E and Timer B due-time. S_051 is a composite
sub-part MOVE (calls FUN_1000_37ca, then adds deltas to +0x34 sub-part
offsets); it does not set the top-level rect directly.

## Conclusion for the rewrite

- The current rect is LEFT/TOP/RIGHT/BOTTOM at +0x04..+0x0A; S_033 sets
  RIGHT/BOTTOM. The LEFT/TOP setter was not found among the imported
  accessors, so it is likely written by the blit/present path or by an
  internal JUNGS01 routine rather than a script tag.
- v1 rendering should track `x,y` (LEFT/TOP) and `w,h` (RIGHT/BOTTOM) per
  object and update them from the S_* records the scripts actually emit
  (S_035/S_040/S_050/S_051 are imported by JUNGLE.EXE; S_033 is not).

## Script-tag -> S_* mapping for movement (confirmed via JUNGLE.EXE xrefs)

The move helper `FUN_1000_37ca` reads/writes the object's LEFT/TOP at word
offsets 0/1 (+0x00/+0x02) and RIGHT/BOTTOM at 2/3 (+0x04/+0x06), then shifts
the two prev-rect pairs by the same delta.

- **tag 0x24 (36)** -> S_051 -> `FUN_1000_37ca(relative=1)`: relative move.
  Record `{u16 tag, u16 uid, u16 dx, u16 dy}` (8 bytes).
- **tag 0x3F (63)** -> S_038 -> `FUN_1000_37ca(relative=0)`: absolute move.
  Record `{u16 tag, u16 uid, u16 x, u16 y}` (8 bytes).

In both, `uid` is resolved to the object handle via the usual uid->value
convention (var lookup or uid+0x7531), and `dx/dy` (or `x/y`) are resolved
likewise, with the handle case wrapping to int16. The engine implements this
in `jg_script_exec` (tags 0x24/0x3F) and `jg_runtime_var_get` now wraps
handles to int16.

## S_001 per-frame sprite animation (decompiled, not yet faithful)

`S_001(ctx)` is the sprite system's per-frame update. It:
1. increments a frame counter (ctx+0x882),
2. walks the object list (ctx+0 / ctx+1),
3. for each object, gates on `+0x34` (sub-part/type ptr), `+0x5B`, `+0x5C`,
4. calls `FUN_1000_4b16(obj)` — the **tick dispatcher**, a 22-entry table
   (`1000:4B38`) keyed by the record's u16 kind at `*(+0x34)`:

| type | behavior fn | notes |
|---|---|---|
| 1 | FUN_1000_35cc | |
| 2 | FUN_1000_0d3c | |
| 4 | FUN_1000_042a | |
| 5 | FUN_1000_1868 | (S_051 checks `==5`; common) |
| 7 | FUN_1000_41d6 | |
| 8 | S_025 | stop/hide |
| 9 | FUN_1000_3f34 | (S_051 checks `==9`) |
| 10 | FUN_1000_4022 | |
| 11 | FUN_1000_62c6 | |
| 12 | FUN_1000_4324 | |
| 17 | S_043 | |

5. then `FUN_1000_6130` (callback at ctx+8/ctx+10) and `FUN_1000_45b2`
   — the **enter/apply dispatcher**, a separate 16-entry table (`1000:45F6`)
   that advances via `FUN_1000_4164` and applies the next record. There is no
   17-case table; the two real tables are 16 (enter, kinds 1–16) and 22
   (tick, kinds 1–22). Kinds 3/4/6/8/10 return 0 from enter, which stops the
   same-frame chaining; 13/14/15/16 chain into the next record.

The timers feeding this are S_036/S_041 (set intervals + due-times) and
S_040/S_059 (set due-times), all internal to JUNGS01 (not script tags).

**v1 engine status:** `jg_scene_animate` re-arms object timers and advances
frame counters; per-type behavior bodies for 1/5/9 are ported (timer
structure). The type-13 blocks bound by tag 0x05 are now executed too:
`jg_runtime_behaviour_tick` runs the enter/tick tables above from
`jg_scene_animate` (ported 2026-12-09; kinds 1/3/5/6/7/8/9/10/11/12/13/14/15/
16/17 active, kinds 2/19/20/21/22 inert and counted). See
`descriptor_bank.md` §8 for the per-kind status. The blit primitives S_020/S_019 and the masked 0x21a6 variant are
now ported in `engine/src/res/blit.c` (`jg_blit_fill`/`jg_blit_indexed`/
`jg_blit_indexed_masked`) and `jg_scene_render` uses the indexed blit with the
correct RLE row count (`count-1`). **Frame resolution ported (2026-12-02):**
`jg_scene_render` now renders type-15 objects by loading their `{count,
uid[count]}` frame list and blitting the type-1 sprite selected by
`frame % count` (verified with `test_type15_frames` and a 5-frame GIF).
**Dirty-rect compositor landed (2026-12-02):** `jg_object` keeps current
(`r_*`) and previous (`pr_*`) bounding rects plus a `visual_dirty` flag
(set on bind/create, move records, and every animate frame/position change).
`jg_scene_render_dirty(s, frame, w, h, pitch, backdrop)` erases only the
changed rects (restores backdrop) and redraws only the objects overlapping a
dirty rect; the player uses it each frame. Full-frame `jg_scene_render` is
kept for tests. **Mirror wired (2026-12-02):** tag 0x19 (S_004) sets
`obj+0x5A`; the engine maps it to `jg_object.mirror` and passes it through
`jg_blit_indexed`. **Composite sub-part offset settled (2026-12-02):** the
sub-part array is `obj+0x2E` (12-byte entries) with count at `obj+0x4C` —
PROJECT.md was right; this file's old `+0x34` row was the behavior array,
not sub-parts. `obj+0x30` is a separate 4-byte animation-frame array (the
`0x1421` append helper). `0x852`/`0x854` is the composite **collision**
walker (compares two objects' sub-parts via IntersectRect, blitting the
overlap via `0x22fe`), and pins the 12-byte sub-part entry layout:

```
struct sub_part { u16 w0; u16 w1; i16 left, top, right, bottom; }  // 12 bytes
```

`left/top/right/bottom` is the object's own bounding rect (`obj+0x4..+0xB`,
copied into every entry by the type-15 constructor `0x0d3b`), NOT a per-part
offset; `w0`/`w1` are a **far pointer** to the frame's sprite data (the
blit `0x2306` does `LDS SI,[BP+0x14]` / `LES DI,[BP+0x18]`, so w0=offset,
w1=segment). Blit `0x2306(flags_a, flags_b, dy2, dx2, dy, dx, h, w, far
sprite_b, far sprite_a)` draws the overlap of two sprites' regions;
`flags_a/flags_b` come from each object's `obj+0x3A`.

**Far-pointer → uid resolution settled (2026-12-02):** the `w0:w1` sprite
far pointer is produced by resolving a **type-1 sprite UID** (constructor
`0x0d3b`): `uid <= 0x159E` → handle = sprite table `[0x0044]+0x044C` +
`uid*2`; `uid > 0x159E` → handle = `uid + 0x7531` (the engine's existing
convention); handle → far ptr via `obj+0x30` (4-byte entries at `handle*4`);
segment==0 falls back to `0x6070(uid, obj)`. This is the **same uid → type-1
resource resolution the engine already implements**
(`jg_container_find_uid(container, 1, uid, ...)`). The uids come from the
type-15 resource frame list at `+0x14` (count at `+0x2`; the word at `+0xC`
is the resource's own uid, `+0xE` a flag). **Conclusion: the `obj+0x2E`
array is the animation-frame sprite cache (one entry per frame), not a
"composite multi-part draw" — the engine's type-15 frame animation
(`frame % count` → uid → type-1 sprite) is already a faithful port, so no
separate composite renderer is required.** Correction: `0x1498` is the copy
loop inside the append helper `0x1421` (reallocs `obj+0x30` and appends
4-byte sprite pointers), NOT the redraw function the old PROJECT.md note
labelled `func_0x00001498`.

## Type-5 path-follow behavior (ported 2026-12-01)

Type 5 is a **smooth-path follower**. Full chain, all verified against
JUNGS01 disassembly:

**Constructor** `FUN_1000_54b8` (builtin 90/91 -> `S_067`/`S_069` ->
`FUN_1000_57d6` case 5). The param block is `{type, 6 words}`; the 6 words
are `ctrl_x, ctrl_y, end_x, end_y, max_frame, rel_flag`. It allocates a
behavior array via `FUN_1000_52c6(5, obj)` and stores it at obj+0x34.
Relative mode (builtin 90):
- `+0x0E` = obj.x, `+0x10` = obj.y (P0 = start)
- `+0x12` = ctrl_x, `+0x14` = ctrl_y (P1)
- `+0x16` = end_x, `+0x18` = end_y (P2)
- `+0x1C` = max_frame, `+0x1A` = 0 (frame counter)
- if rel_flag, P1 and P2 are offset by (obj.x, obj.y)
Absolute mode (builtin 91) writes +0x02..+0x0C instead (different variant).

**Timers** (armed separately, NOT by the constructor):
- `S_041(lo,hi,obj)`: interval_b (+0x1C/+0x1E) = (lo,hi);
  due_b (+0x14/+0x16) = now + interval_b; due_a = now + interval_a.
- `S_036(lo,hi,obj)`: interval_a (+0x20/+0x22) = (lo,hi);
  due_b = now + interval_b; due_a = now + interval_a.

**Per-frame** `FUN_1000_1868` (type 5 case) -> `FUN_1000_1810`:
1. if Timer B due: re-arm `due_b += interval_b`, then frame++.
2. if frame <= max: `x = interp(px0,px1,px2)`, `y = interp(py0,py1,py2)`,
   set object position (absolute).
3. return true when frame >= max (animation complete).

**Interpolation** `FUN_1000_1754(c0,c1,c2,frame,max)` (per coordinate):
```
t = (frame*1024 + max/2) / max        ; 0..1024 fixed point
s = 1024 - t
c = (t*t*(c2-c0) + t*s*((c1-c0)*4 - (c2-c0))) >> 20 + c0
```
The curve passes through c1 at the midpoint (frame == max/2) and c2 at the
end (frame == max). Ported as `jg_sprite_path_step` in src/res/sprite.c.

**Wiring for live animation (done 2026-12-02):** builtin 90/91 builds the
7-word param block and populates the object's path fields (see the
BuiltinFunctionDispatch note below), and the object timers are armed by the
`S_036`/`S_041`/`S_040`/`S_059` equivalents (`jg_object_arm_a/b`,
`jg_object_set_due_a/b`) reached through the `RT_035` equivalent
`jg_runtime_arm_timers(rt, uid, interval_a, interval_b, now)` — matching the
original chain `RT_035 -> S_041 -> S_036`. In the shipped title `RT_035` is
an export reachable only via the unused external-DLL bridge, so the engine
exposes it as a public API rather than a builtin; the type-5 path math +
behavior step are ported and unit-tested end-to-end.

### BuiltinFunctionDispatch re-located (2026-12-02)

The PROJECT.md/`stream_builtins` address for the builtin library
(`0x1E32`, table `0x1E52`) is a rizin mega-blob artifact. The real
`BuiltinFunctionDispatch` is:

- **wrapper** `FUN_1008_1ad4` — reads `argc` from the expr stream word and
  the builtin id from `stack[SP-argc]`, then `cmp ax,0x8C`; `JA` routes to
  the (unused) external-function bridge, `JBE` calls `0x0c52`.
- **dispatch** `FUN_1008_0c52` — `SUB AX,0x1B; CMP AX,0x71` then
  `JMP CS:[BX+0x0c72]`, a **114-entry** word table for ids 27..140. Stub
  ids point at the shared exit `0x1acb`.

Corrected handler addresses for the ids that matter here (the full 114-word
map is recoverable by reading `1008:0c72`):

| id | handler |
|---|---|
| 90 | `1008:0f68` |
| 91 | `1008:0fbc` |

**Builtin 90/91 param-block construction** (JUNGLE.EXE side, ported):

1. `argc = expr stream word[1]`; `args` are the RPN stack words
   `[SP-argc+1 .. SP]` (arg0 = the object handle, pushed first).
2. `uid = arg0 - 0x7531`; `CreateDispatch(15, uid)` (ensure a type-15
   behavior object exists; 0 = fail).
3. `desc = HandleToDescr(arg0)`; `desc_field = desc[+4]`.
4. Call `S_067`/`S_069` with `(far &args[1], argc, desc_field, [0xe1e])`;
   `S_067` passes `flag=1` to `FUN_1000_57d6`, `S_069` passes `flag=0`.
5. `FUN_1000_57d6` reads `type = params[0]` and dispatches 21-case; type 5
   -> `FUN_1000_54b8(flag, params+1, obj)`.

The 6-word block after `type` is `{ctrl_x, ctrl_y, end_x, end_y, max,
rel_flag}`. Relative (builtin 90): raw values; P0 = obj.x/y, P1/P2 offset by
P0 when `rel_flag`. Absolute (builtin 91): ctrl/end/max are **uid handles**
(value `uid+0x7531`), recovered with `-0x7531` and resolved from the
variable store each frame. Ported as `builtin_cb` cases 90/91 +
`object_find_or_create_behavior`, with `jg_scene_animate` resolving
`path_dynamic` objects.

## 21-case behavior dispatcher (FUN_1000_57d6) constructor map

`FUN_1000_57d6(flag, argc, far params, obj)` reads `type = params[0]` and
jumps via a 21-entry table at `0x57fa`. Each case pushes a constructor's
args and calls it; the constructor's first act is `FUN_1000_52c6(type,obj)`
to allocate the behavior array (`obj+0x32`, type word at `+0`).

| type | case | constructor | signature | shipped use |
|---|---|---|---|---|
| 1 | 0x582a | 0x5344 | (flag, far params, obj) | hot |
| 2 | 0x583a | 0x53dc | (flag, argc, far params, obj) | rare |
| 3/6/10/18/19/20 | 0x5824 | — | default/no-op | — |
| 4 | 0x584e | 0x548c | (flag, obj) | — |
| 5 | 0x5860 | 0x54b8 | (flag, far params, obj) | ported, not shipped |
| 7 | 0x5870 | 0x55f0 | (flag, far params, obj) | rare |
| 8 | 0x5880 | 0x5694 | (flag, obj) | hot |
| 9 | 0x588c | 0x56c8 | (flag, far params, obj) | hot |
| 11 | 0x589c | 0x59d4 | (flag, far params, obj) | rare |
| 12 | 0x58ac | 0x5a1a | (flag, argc, far params, obj) | rare |
| 13 | 0x58be | 0x5aaa | (flag, far params, obj) | — |
| 14 | 0x58ce | 0x5b78 | (flag, far params, obj) | — |
| 15 | 0x58de | 0x5b04 | (flag, far params, obj) | some |
| 16 | 0x58ee | 0x5bec | (flag, argc, far params, obj) | hot |
| 17 | 0x5900 | 0x5cb6 | (flag, argc, far params, obj) | some |
| 21 | 0x5912 | 0x592e | (flag, argc, far params, obj) | hot (JUNGMAIN menu) |

**Param-block convention (verified):** relative (builtin 90, flag=1) passes
raw words; absolute (builtin 91, flag=0) passes uid handles and the
constructor subtracts `0x7531`. Exception: type 8 takes no params and is
`S_025` stop/hide (`obj+0x4E` status byte -> 0).

**Engine port status:** type 5 (path) fully ported; type 8 (hide) wired as
`visible=false`; every other type stores the decoded block in
`jg_object.bparam[]` (`bparam_count`) via builtin 90/91 but has no per-frame
behavior yet.

## Per-frame behavior dispatch (FUN_1000_4b16, 2026-12-02)

`FUN_1000_4b16(obj)` reads `type = *(obj+0x34)` and jumps via the table at
`0x4b38`. The 21-entry map (type -> per-frame fn), with the shipped usage:

| type | per-frame | notes |
|---|---|---|
| 1 | `0x35cc` | timer-A driven; hot |
| 2 | `0x0d3c` | rare |
| 4 | `0x042a` | |
| 5 | `0x1868` | path follower (ported) |
| 7 | `0x41d6` | rare |
| 8 | `S_025` (`0x3970`) | stop/hide (ported) |
| 9 | `0x3f34` | timer-B driven; hot |
| 10 | `0x4022` | |
| 11 | `0x62c6` | rare |
| 12 | `0x4324` | rare |
| 13/14/15/16/18 | default `0x4c08` | **no per-frame behavior** |
| 17 | `S_043` (`0x3a9e`) | some |
| 19/20/21 | `0x43be` | callback/emit (see below) |
| 22 | `0x4d86` | |

So of the hot types, **16 is a no-op per-frame** (its constructor stores a
block that other systems read). **21** (`0x43be`) copies the behavior array
into `ctx+0xA84` and invokes the module callback `ctx+0x0C` with
`(ctx+0xA84, obj+0x3C)` — a message/emit operation, not an animation, so the
engine v1 leaves it unanimated. **1** (`0x35cc`) is timer-A driven: when
`now >= due_a` it reads `behavior+6` (0 => done, return 1) and `behavior+8`
(`0xFFFF` guard) and updates the object via the remap table
`ctx+0x44C/0x44E`. **9** (`0x3f34`) is timer-B driven: when `now >= due_b` it
re-arms `due_b += interval_b` and conditionally sets `obj+0x51` when
`obj+0x55` and timer A is also due.

**Type 1 (updated 2026-12-08):** the constructor `FUN_1000_5344` now runs as
a **record** (`FUN_1000_52c6(1, obj)`, 10 bytes, appended; builtin 90 rewinds
the block first), and `FUN_1000_45b2` case 1 computes `behavior+6` with
`6364(last, first, first)`. The per-frame `0x35cc` resolves `behavior+8`, steps
the window (`obj+0x46`, wrapping at `obj+0x48/+0x4a`) and decrements the count;
the record advances when it hits 0. The engine's field-model copy
(`o->behavior == 1` in `jg_scene_animate`) was retired with the record port;
the shared sprite redraw (`0x36a2`/`0x370e` dirty-rect pipeline) is still the
one thing approximated by marking the object dirty.

**Type 9 (updated 2026-12-08):** the constructor `FUN_1000_56c8` builds a
22-byte record (`+2` speed or step count, `+4` arms `FUN_1000_44e8`, `+5`
relative target, `+6/+8` or `+0xA..+0x10` the endpoints, `+0x12` t, `+0x14`
steps). The per-frame body `0x3f34` is **timer B** driven: when
`now >= due_b (+0x14)` it re-arms by `interval_b (+0x1C)` and runs
`FUN_1000_3ee2` -> `3e82`, an absolute linear interpolate written through
`FUN_1000_37ca`. Timer A (`+0x18`/`+0x20`, armed by S_036/kind 14) is only a
secondary repaint gated by `obj+0x55`; it never advances the step. The engine
port (`beh_tick` case 9) follows this; the earlier field-model dual-timer loop
is gone, and kind 5 (`FUN_1000_1868`) moved onto timer B for the same reason.

## Event table (tag 0x0C) = key -> handler dispatch

Confirmed by histogramming tag 0x0C across the corpus: `idx` is a Windows
**VK code** (ESC 27, space 32, enter 13, 1/2, B/M/D/H/P/S, numpad +-*,
F1-F3, F11, ...). `val` is handle-encoded (`script_idx = (val + 0x7531) &
0xFFFF`), i.e. `jg_runtime_var_get(val)`. The 5 selector bytes pick one of
4 slots (A=0 all-zero, C=2 sel[0], B=1 sel[1], D=3 sel[4]) plus a flag
(sel[2]/sel[3]). v1 maps slot 0 -> key-down and slot 1 -> key-up (best
effort; the exact C/D semantics are still open). `jg_scene_dispatch_key`
resolves the bound handler and runs it; verified on JUNGBUGD (F2 fires its
handler, script-call count 57 -> 61).

---

# Corrections and additions (2026-12-03)

Re-derived with Ghidra headless on copies of the analysed projects
(`JUNGS01.DLL` at `1000:xxxx`; file offset = `addr + 0x850`). Everything
below is instruction-level unless marked `[INF]`.

## 1. Export ordinals are off by one

`S_NNN` = NE entry-table ordinal **NNN+1** (ordinal 1 is `WEP` at
`1000:3e6e`). `findings/dll_export_notes.csv` stores `N`, so e.g.
`S_079` is ordinal 80 at `1000:6a08`. This matters when resolving imports
by ordinal.

## 2. Argument order in the "Decompiled bodies" block above is reversed

These exports are `__far __pascal` (`RETF n`, callee pops) with arguments
pushed **left to right**, so Ghidra's `param_1..param_N` are in reverse
source order. Correct forms:

- `S_033(obj, right, bottom)`, `S_035(obj, x, y)`, `S_050(obj, x, y)`
- `S_034(obj, u16)`, `S_004(obj, u8)`, `S_046(obj, bool)`, `S_078(obj)`,
  `S_079(obj, value)`, `S_063(obj)`
- `S_060(obj, far u16 *out4)` / `S_054(obj, far u16 *out2)` — the "middle
  `u16 u`" is the segment half of the far out-pointer, not an argument
- `S_036(obj, long interval)`, `S_041(obj, long interval)`,
  `S_040(obj, long due, u16 at450)`
- `S_051(obj, dx, dy, ctx)`
- `S_072(ctx, obj, hide)` — `hide != 0` HIDES (`+0x5C = 1` makes the
  per-frame loop skip the object). **Builtin 108 passes its operand
  straight through**, so `108(uid, 1)` hides. The engine had this inverted
  until 2026-12-03.
- `S_080(ctx, obj, x, y)`; `S_048(A, B, forceA, forceB, sameGroup)`

## 3. Struct-table corrections

- `+0x2E` is a **near pointer** to the sub-part array (count at `+0x4C`),
  not an inline array. S_080 does `MOV DI,[SI+0x2E]` then `DI += 0xC`.
- `+0x28 / +0x2A` is the **far pointer to the object's current sprite**
  (offset/segment) and is what the pixel routines read. S_043 only tests it.
- `+0x3A` / `+0x3B` are the **flip-x / flip-y bytes**; both the pixel
  readers and the placement routine test them. `obj+0x5A` (S_004) is a
  different flag.
- `+0x38` is the collision/z-order **group**; S_044 and S_048 only *read*
  it, no studied export writes it.
- Additions (all confirmed): `+0x24/+0x26` dword "shown at" timestamp
  (`FUN_1000_60f0`), `+0x3E` script scratch word (only S_078/S_079),
  `+0x4F` committed byte, `+0x51` redraw request, `+0x52` on-screen flag,
  `+0x56` drawn-at-least-once, `+0x57` dirty/erase-pending, `+0x5B`
  participates-in-frame-loop, `+0x5C` **hidden**, `+0x5D` hit-test while
  status 0, `+0x5E` rect-only hit test, `+0x58` timer-A enable.
- S_043 is a **frame setter** `S_043(ctx, obj, frame, redraw)` (also used
  as the type-17 per-frame behaviour with `frame = *(u16*)(behavior+2)`),
  not a behaviour body: `+0x40` frame count, `+0x44` current frame,
  `+0x46` pending frame.
- S_048 is a **collision query**: `FUN_1000_2306` writes no pixels, it
  returns 1 as soon as both sprites have a non-zero palette index at the
  same spot over their intersect rect. The screen-compositing pair is
  `0x1956` (masked) / `0x2848` (plain).
- S_049 (arm animation clock) has **no caller at all** — dormant export.

## 4. Sprite placement formula (verified, `1000:61de`)

```
left   = x + (flip_x ? -hot_x : +hot_x) - (width  - 1) / 2
top    = y + (flip_y ? -hot_y : +hot_y) - (count  - 1) / 2
right  = left + width
bottom = top  + count
```

`(dim - 1) / 2` is arithmetic-shift floor division. The object anchor is
the **sprite centre** displaced by the hot spot; the engine used
`x - hot_x` (top-left semantics) until 2026-12-03.

Open: where a *bound* type-1 object's anchor (`obj+0x00/+0x02`) is
initialised. Type-1 instantiation (`FUN_1008_59d2`) only loads the payload
into the bank; the engine's binding path leaves x,y at 0, which puts
JUNGMAIN's title sprite off screen under the corrected formula. The old
formula hid that gap. Needs the descriptor/ctor decode.

## 5. Sprite row count (verified, all 11,478 RLE sprites)

`header+6` is the **display height and the offset-table entry count**: the
table has `count` entries, entry j = start of row j (entry[0] = `2*count`),
so rows `0..count-2` are table-bounded and the **last row has no entry** —
it ends at its own `0x00`, followed by exactly one more `0x00`. Verified:
`20 + 2*count + table[0]` is always the last row's start, that row decodes
to exactly `width` pixels, and the chunk ends with one `0x00`
(11,478/11,478). The engine and `tools/render7l.py` decoded `count-1` rows
and dropped a real bottom row of every sprite until 2026-12-03.

Scatter-form sprites (`flags 0x0000`) store the row count directly, as
already documented.

## 6. Composite (multi-part) objects are runtime-only

There is **no on-disk sub-part table**: every type-1 resource tiles exactly
(`20 + 2*count + rows + 1`), free space is zero in all 11,506 chunks, and
`+0x10..+0x13` is zero in all of them. The sub-part array is built at
runtime from a **script argument list of uids**:

- Producer: `1000:0d3c`, the per-frame function of **behaviour type 2**,
  reached from builtins 90/91 -> `S_067/S_069` -> `0x57D6` case 2. The
  type-2 constructor (`1000:53dc`) takes `(flag, argc, far params, obj)`
  where `params[0] = 2`, then n uid handles, then an interval handle, with
  `n = argc - 3` in **[2,4]**; it allocates `malloc(0x30)` = **4 entries of
  12 bytes**.
- Entry layout: `{u16 sprite_ofs, u16 sprite_seg, i16 left, i16 top,
  i16 right, i16 bottom}` — a far pointer to an *expanded bitmap* plus the
  part's absolute box; box = the placement formula above per part.
- Draw: `1000:0c48` (file `0x1498`), entries in ascending index order,
  clipped to the dirty rect, colorkey 0, masked blitter when the object is
  not the primary one; no per-part mirror/flags (the object's `+0x3A`
  applies to every part). The union of the part boxes becomes the object
  rect.
- 28 of 543 shipped builtin-90/91 sites pass type 2 (mostly JUNGPINB).

Earlier note "0x1498 is not a function, it is the copy loop inside 0x1421"
compared a *file offset* against *segment* offsets; the composite renderer
does exist at segment `1000:0c48`.

Related: type 10 (`{u16 uid, i16 dx, i16 dy}`, 6 bytes) is a uid->offset
bank with every uid resolving to a type-1 sprite, but it is **not** read by
the draw path — nearest thing in the files to a part-placement table, still
uninvestigated.

## The ctx walk, re-read from JUNGS01 (2026-12-08)

Everything below is instruction-level from `JUNGS01.DLL` segment 1 (file base
`0x850`, so `1000:XXXX` = file `0x850+XXXX`; `objdump -D -b binary -m i386 -M
intel,addr16,data16`), which is what `tools/oracle_objects.py` and
`tools/dbxy_ctx.py` now decode. It retires three earlier misreadings.

### 1. `ctx` is a DGROUP **offset**, not a far pointer

`S_001` (`1000:0024`) opens with `mov ax,0x103` -- an unrelocated DGROUP selector
the loader patches -- then:

```
10032  mov bx,[bp+6]        ; the caller's ctx word
10035  mov ds:0x44,bx       ; DAT_1008_0044 = ctx
```

One word, and the walk below indexes with `ds` throughout, so `ctx` is an offset
inside JUNGS01's DGROUP, **not** a linear address. On the measured boot that
DGROUP is the 0x42C0-byte segment at selector `1434` (base `0x73440`,
`findings/debugger.md` 3e), and the context struct begins at **DGROUP+0x4A** --
which is why the block's first 0x4A bytes are unrelated data.

### 2. The header fields

| offset | meaning | evidence |
|---|---|---|
| `ctx+0x000` | walk cursor (a DGROUP offset, `+= 2` per entry) | `1000:0052`, `:00d4`, `:00e4` |
| `ctx+0x002` | list **end** = `base + 2*count`, recomputed on every create | `1000:0057`, `:1178-1183` |
| `ctx+0x004` | list **base** (DGROUP offset; `0x8D4` on this content) | `1000:00ec`, `:1106`, `:117e` |
| `ctx+0x006` | extra-slot guard used by the sorted insert | `1000:1114-111a` |
| `ctx+0x87C` | live object count: `inc` on create, `dec` on destroy | `1000:11170`, `:116b3` |
| `ctx+0x882` | **walk nesting depth**, `inc` at entry / `dec` at exit -- *not* a frame counter | `1000:0048`, `1000:00f5` |

`ctx+0x882` is 0 or 1 in every sample for exactly that reason; the old "frame
counter" reading (and its `frame 0/1` confusion) was a name error.

### 3. The list is a **sorted array of distinct object offsets**

Create (`1000:110c8`-`11184`): `WINMALLOC`, store the caller's key at
`obj+0x38`, then scan backwards from `end-2` while `[bx+0x38] > key`, far-move
the tail up one slot (`call 0x133c:0x6f94`), store the new object's offset, then

```
11170  inc word [ctx+0x87c]        ; count++
11178  ax = count; ax <<= 1
1117e  ax += [ctx+0x004]           ; base
11181  [ctx+0x002] = ax            ; end = base + 2*count
```

So entries are ordered ascending by `obj+0x38` (the group id that `S_044` sets)
and are distinct. `S_001` then walks `cursor` from base to end, `+= 2` per slot,
restores `cursor = base` at the end (`1000:00ec`), and for each entry tests
`[obj+0x34] == 0`, `byte[obj+0x5b]`, `byte[obj+0x5c]` before calling out
(`0x14b16`, `0x16130`, `0x145b2`, patched far calls).

### 4. What the old "stale list" was

Both tools used to read the array at `ctx + base`. The engine reads
`DGROUP:base`. The two differ by `ctx`'s own DGROUP offset (0x4A), which lands
in unrelated scratch memory -- hence the "13 x 0x1ECC, 3 x 0x159C, 12 x 0"
pattern that `oracle_objects.py` documented as a stale list. With the shift
applied the same states decode cleanly: **52 entries / 52 distinct** at the
menu, **22 / 22** at the pre-roll, **26 / 26** on the card.

Object fields used when decoding: rect `LEFT,TOP,RIGHT,BOTTOM` at
`+0x04/+0x06/+0x08/+0x0A` (signed), group key `+0x38`, behaviour record offset
`+0x34`, status byte `+0x4E`, flags `+0x5B`/`+0x5C`.

## The group key `obj+0x38`, and the port does not write it (2026-12-08)

`+0x38` is the **group id** (`S_044`), and the create path sorts the object array
by it (`1000:1122-1162`), so it *is* the draw order. Measured on the device by
decoding the ctx list (`tools/dbxy_ctx.py --objects`, block dump at the
GDT-flat selector), the two Bug Drop states differ exactly in their key sets:

| state | objects | group keys (ascending = draw order) |
|---|---|---|
| pre-roll | 22 | 0, 30, 31, 40 x6, **1000**, **19000**, 28000 x8, 29000, 30000 |
| card (F1) | 26 | 0, 30, 31, 40 x6, 28000 x8, 29000 x7, 29001, 30000 |

So the pre-roll's two key-1000/19000 objects (rects 26x37 and 398x100 in
sprite-local coordinates) are the ones the card's state no longer lists, and they
are the two the port does not have: `jg_dump_frame --objects` now prints the
group column, and **every port object shows `grp 0`** -- the runtime never
writes `obj+0x38`. Consequences:

* the port's draw order is creation order; the device's is group order, which is
  what `findings/bugdrop_intro_timeline.md` 13 uses to compare object *sets*;
* the pre-roll count gap (port 20 vs device 22) is now bounded to those two
  objects, but their identity needs the descriptor bank (handle -> object), and
  that pointer is a **heap pointer that moves per scene load**
  (`DGROUP:0x10A4` read `0x08BF:0x1AEA` in the card state and something
  different in a menu dump), so it has to be read live: `EXEC LDT` to turn the
  far pointer's selector into a linear base, then one `MEMDUMPBIN 28:<linear>
  0x5118` (2595 x 8) and match `entry+4` against the ctx list.

### Pre-roll set, decoded live (2026-12-08)

`tools/dbxy_ctx.py`-style block read at the BUG Drop pre-roll (one break, after
the guest settled), DGROUP:0x44 re-read as **0x4A** in the same dump, 22 objects
in **key order** -- the sorted-array model confirmed on the device:

| key | n | what the rects say |
|---|---|---|
| 0 | 2 | small 36x30 marker + a 193x204 element |
| 10 | 1 | 156x122 |
| 30, 31 | 1 + 1 | 91x126 and 114x81 |
| 40 | 6 | 34x31 x5 (the "L 4"/"O" letters) + 24x31 |
| 28000 | 8 | 8 small 15-27 px pieces, the corner markers |
| 29000 | 2 | 455x394 (the curtains) and 197x75 |
| 30000 | 1 | 425x177 |

Two states from two boots do **not** share key sets (a logo-state dump also
carries keys 1000 and 19000 instead of 0/10/29000), so this table identifies a
*state*, not "the objects the card replaces". Any port comparison has to match
states first.

### The group key is a create-call argument, and the port drops it

The create routine's prologue takes it as a parameter:
`1000:110f5  mov cx,[bp+4]` then `1000:110f8  mov [di+0x38],cx`, before the
sorted insert. There is **no builtin-44 call site anywhere in BUGD's scripts**
(`grep '44 .*callfn'` finds none), so the key travels with the *create* record,
not with a separate S_044 call. The port's create primitive
(`object_create_from_word` -> `jg_runtime_object_create(rt, handle, handle, 15)`)
has no such parameter, which is why every port object prints `grp 0`.

### Descriptor-bank probe: negative (2026-12-08)

`DGROUP:0x10A4/0x10A6` reads `08BF:1AEA`; `EXEC SELINFO 08BF` gives base
`0x80980AE0`, limit `0x1FFF`. A flat 20,760-byte read at `0x809825CA` (2595 x 8)
contains **no** entry whose +4 or +6 matches any ctx object offset (0 of 22 and
1 of 22 for the two candidate layouts), and its first entries are
`14 00 10 00 10 00 17 00` -- not a resource table. So that far pointer is not
the descriptor bank (or the entry layout from `descriptor_bank.md` 1 does not
apply to this build), and handle->object mapping is still unavailable from the
host. Anything that needs a uid must come from the content side instead.

### The group key: `resolve(payload[+0x0C])`, ported (2026-12-08)

The two negatives in this note narrowed it to one word, and that word is right:

* `FUN_1008_5e9a` pushes `resolve(payload[+0x0C])` as `S_009`'s third argument
  (`1008:5f13` -> `5f4a`), and `S_009` (`1000:115b0`) hands it to the create
  routine as its key (`1000:115c3 push [bp+0xa]` -> `1000:110f5 mov cx,[bp+4]`
  -> `[di+0x38]=cx`), which then keeps the table sorted (`1000:1122-1162`).
* The word is the **container uid of the object's first frame**, so the uid rule
  turns it into the group: res109 (the card paper) has `+0x0C = 0xFC17` ->
  `0x7148` = **29000**, and that is exactly the group the device's ctx list shows
  for it. res2777 -> **29001**, res1047 (0x8AD9) -> **10**, res1172 (0x8ACF) ->
  **0**. Every key family in the two device states (0, 10, 30, 31, 40, 19000,
  28000, 29000, 29001, 30000) is a `+0x0C` word in some type-15 payload.
* Earlier "keys are not literals in BUGD" was a *disassembly-text* artefact: the
  byte pairs are common in the type-1 sprite payloads (res45) as pixel data, and
  the script records that carry them do not print all bytes.

**Ported:** `jg_runtime_object_create_keyed(rt, handle, res, type, group)` sets
`obj+0x38` and inserts in key order (`1000:1122-1162`'s back-scan), and both
create paths that go through the type-15 instantiation (`object_create_from_word`
for tag 0x02, `object_find_or_create_behavior` for 91/90/101) now compute the key
with `payload_group()`. `jg_runtime_object_create` keeps passing 0, which is what
synthesised objects and the tests use. Test: `test_group_key_from_payload`
(key-sorted insert, the payload word, and tag 0x02's path).

Measured effect on the Bug Drop card frame against
`refs/JUNGBUGD_f1_card.png`: **95.8 % -> 96.4 %** exact, coverage 100.4 ->
100.5 %. ctest 22/22.

Remaining key mismatch (next comparison, now expressible): the port's card state
still shows four objects at key `0xFFEC` (-20) and only two at 28000, where the
device lists eight at 28000 and one at 30000 -- i.e. those objects come from a
different `+0x0C` word than the device's, or from a path that does not pass
through the instantiation. The signed compare matters there: `1000:11124` uses
`jle`, so `0xFFEC` sorts first, not last.

### The key census, and the objects the two sides still disagree on (2026-12-08)

Every type-15 payload's `+0x0C` word, resolved through the uid rule, groups the
container's resources like this (JUNGBUGD, 211 type-15 resources):

| key | resources | | key | resources |
|---|---|---|---|---|
| 0 | 6 | | 1000 | 2 |
| 10 | 6 | | 19000 | 2 |
| 30 | 22 | | 28000 | **4** (466, 469, 471, 474) |
| 31 | 21 | | 29000 | **81** |
| 40 | 6 | | 29001 | 1 (2777) |
| 200 | 10 | | 30001 | 9 |
| 0xFC18 | 2 | | **0xFFEC** | **4** (2221, 2227, 2242, 2248) |
| 0xFFFF (unset) | 15 | | | |

Two mismatches remain, both now nameable:

1. **The port instantiates the four `0xFFEC` resources; the device does not.**
   Their payload `+0x0C = 0x8ABB`, which is *below* the type-1 uid base 0x8ACF, so
   the uid rule wraps it to handle **0xFFEC** (65516) -- far outside the
   container. Two candidate gates were tried and measured: `RESGETTYPE != 15`
   (they *are* type 15, so it does not fire) and the frame-list build
   (`object_acquire_frames` succeeds for them in the port, because the frame word
   is a different, valid one). Neither drops them, so the device must lose them
   elsewhere -- and note `56c2` *does* fire 24 times while the scene loads
   (`findings/debugger.md` 3i), which is exactly the shape of "these creates were
   torn down". Both experimental gates were reverted rather than shipped
   unvalidated.
2. **The device lists 8 objects at key 28000, but only 4 resources carry that
   key** -- so at least four of them are second instantiations (or come through
   the re-create path at `1000:1152b`, which *preserves* an existing key). The
   port creates the two 28000 resources that are visible at that state (469,
   474) and misses 466/471.

Neither is a key bug: the key arithmetic is verified against the device
(`test_group_key_from_payload`, res109 -> 29000). They are *set* questions, and
the census above is the table to resolve them against.

### Why the device drops those four: the first frame word is a type-13 (2026-12-08)

Decoded the payloads, which is the strongest lead so far:

| resource | +0x0C (key) | frame count | first frame word -> handle (type) |
|---|---|---|---|
| res2221 | 0x8ABB (0xFFEC) | 5 | `0x937D` -> 0x08AE, **type 13** |
| res2227 | 0x8ABB (0xFFEC) | 4 | `0x9383` -> 0x08B4, **type 13** |
| res2242 | 0x8ABB (0xFFEC) | 5 | `0x9392` -> 0x08C3, **type 13** |
| res2248 | 0x8ABB (0xFFEC) | 4 | `0x9398` -> 0x08C9, **type 13** |
| res109 (card paper) | 0xFC17 (29000) | 1 | `0x8B3D` -> 0x006E, type 1 |
| res466/469/471/474 | 0xF82F (28000) | 2/1/2/40 | type 10 |

So all four carry a **behaviour block (type 13) where a sprite frame belongs**,
and the device never instantiates them. `FUN_1008_5fdc` fits: with the payload's
`+0x10` flag 0 it sends every frame word through `FUN_1008_669c(type, word)`, and
a 0 return breaks the loop and makes the builder fail, which tears the object
down (`FUN_1008_56c2`).

**Decompiled `FUN_1008_669c` -- and it refutes the guess.** That is the per-type
loader `5fdc` calls for every frame word: it re-resolves the word, checks
`RESGETTYPE(handle) == type`, then dispatches type 1 -> `59d2`, 4 -> `5cf6`,
7 -> `621e`, 8 -> `5da4`, **9/0xC/0xD/0xE -> `5bb2`**, 10 -> `5a66`,
0xB -> `5c4e`, 0xF -> `5e9a`, 0x10 -> `6192`, and `default: return 0`.

Type 13 *is* 0xD, i.e. a case that loads (`5bb2`), so the type-13 first frame is
**not** why the device drops those four objects. What the decompile does give is
the exact set of types whose load succeeds -- and modeling *that* in the port
(`object_acquire_frames` now fails only for types outside
{1,4,7,8,9,0xA,0xB,0xC,0xD,0xE,0xF,0x10}, where 0xA is the "add a frame" type-10)
passes **all 22 ctest gates**, including `test_scene` and `oracle_menu`, which the
earlier blanket and first-word-only variants broke. It changes nothing in Bug
Drop (still 27 objects, card frame 96.4 %, pre-roll 92.6 %), so the four `0xFFEC`
objects are still unexplained -- but the loader's contract is now modeled instead
of guessed.

### Both set mismatches traced to scripts (2026-12-08)

**(1) The four `0xFFEC` objects are created and then destroyed by two scripts.**
`res2753` creates them with tag-0x05 sprite records:

```
+0x0013  sprite  7c 93 00 00 01 00     ; uid 0x937C -> handle 2221
+0x001b  sprite  91 93 00 00 01 00     ; 0x9391 -> 2242
+0x0023  sprite  82 93 00 00 01 00     ; 0x9382 -> 2227
+0x002b  sprite  97 93 00 00 01 00     ; 0x9397 -> 2248
```

and `res2745` destroys exactly those four:

```
+0x00f7  DESTROY-obj 82 93   ; 2227
+0x00fb  DESTROY-obj 97 93   ; 2248
+0x00ff  DESTROY-obj 7c 93   ; 2221
+0x0103  DESTROY-obj 91 93   ; 2242
```

So they are a show/hide pair (a "player logos" style overlay). **The port runs the
creating script but never the destroying one**, which is why its card state keeps
four objects at key 0xFFEC. Nothing in `5fdc`/`669c`/`S_003` rejects them -- all
three were excluded by reading them (669c loads type 0xD, `S_003` fails only on a
failed allocation, `5fdc`'s loop consumes every frame).

**(2) The 28000 family is per-player.** Four type-15 resources carry the key
(466/469/471/474), but the device lists eight objects: `res453` destroys
`0x8CA1`/`0x8CA4` (= 466/469), `res454` destroys `0x8CA6` (471) and then loops
over **two players** calling builtin `102` on `&v070b v13fe arr[]` /
`&v070d v13fe arr[]`, and `res455` is the matching per-player *create* loop:

```
+0x0048  sprite   02 14 04 14 01 14    ; tag 0x05 on a *variable* uid (array element)
+0x0050  456 v13fe 0 v13ff 56 + v1401 callscript(4)
```

i.e. the same four resources are instantiated once per player, giving 4 x 2 = 8
live slots. The port collapses them to one object per handle because
`object_find_or_create_behavior` returns the existing object for a known handle,
whereas the device's tag-0x05 path reaches the raw create routine
(`1000:110c8`, and the re-add variant at `1000:11514` which pushes the *existing*
object's `[di+0x38]`), which appends a new slot for the same handle.

**Consequences for the port (next work):** model the per-player duplication of
tag-0x05 creates, and make sure the show/hide script pairs both run (2745 after
2753) so overlays do not leak. Both are visible in the object count alone, which
is now cheap to check: `jg_dump_frame --objects` prints keys, and the device
reference for a state is `tools/dbxy_ctx.py --objects`.

### The clone is `S_007` -- and nothing imports it (resolved 2026-12-09)

**The entry table parses cleanly; the hand parse read the offset field
big-endian.** `tools/ne_entry.py` (new) reads JUNGS01's table through the
pipeline's own `microsoft_ne.py` and gets 82 records whose last byte is the
terminating count-0 bundle: `249 = 2 + 82*3 + 1`, every record `flags=0x03`,
every offset starting with the library's prologue (`B8 imm16` =
`mov ax,dgroup`). Ordinals are 1-based **and shared with the name tables**, so
`WEP` takes ordinal 1 and the first `S_` export ordinal 2 -- i.e.
`S_00k = ordinal k+1 = entry k+1` -- which is exactly what the three anchors
say (`S_001 = 0x0024`, `S_003 = 0x141E`, `S_009 = 0x15B0`); the hand parse
assumed ordinal 1 was the first `S_` export and got everything one slot out.

So the re-create path is:

    tools/ne_entry.py JUNGS01.DLL --offset 0x1514
    1:0x1514 = ordinal 8 S_007

`S_007(source object, ctx)` is the object **clone**: it pushes the source's
`[di+0x38]` group key into the raw create (`1000:110C8`), then copies the
source object's whole struct (`0x2F` words + 1 byte from `+0x00`), clears
`+0x30..+0x36` and `+0x4E`, and re-acquires the frame list (`1000:1278`). It is
a far function (`retf 4`) at the head of its own body, preceded by S_003's
`retf 0xA` and a pad byte, so it is a real function and not a continuation.

**Nothing calls it.** `tools/ne_entry.py JUNGS01.DLL --imports JUNGLE.EXE`:
69 of the 82 ordinals are imported, and `S_007` is one of the 11 named exports
that are not (`S_007, S_014, S_015, S_018, S_033, S_043, S_049, S_062, S_064,
S_068, S_073`). The other four modules do not reference JUNGS01 at all
(JUNGU01/JUNGA01/JUNGS01/JUNGR01 import only MMSYSTEM, WIN87EM, KERNEL, GDI,
USER and each other), and there are no imported-name fixups anywhere. Inside
the DLL the address appears nowhere either: no `E8` near call targets
`0x1514`, no `9A`/`EA` far call carries the literal, and `14 15` occurs in the
whole file only in the entry-table record itself. So `S_007` is a **published
but uncalled** member of the library: the 7th Level sprite library ships an
object clone the game never uses.

**Consequence: the per-player duplication is not a missing primitive.** The raw
create `1000:110C8` has exactly two callers in seg1 -- `0x152E` (`S_007`) and
`0x15C6` (`S_009`) -- so with `S_007` unreachable, **`S_009` is the only live
create**, and it always appends: `1000:10C8` allocates (`lcall 0x131E`, 0x5F
bytes), stores the key, and does the key-sorted insert with no lookup at all.
The duplicate guard lives one level up, in the app:

    FUN_1008_5e9a (tag-0x05 handler)              ; JUNGLE.EXE seg2
    5ed5  call 0x666a                            ; descriptor for the handle
    5ee2  cmp word ptr es:[bx+4],0               ; already instantiated?
    5ee7  je  0x5eec                             ;   no  -> create
    5ee9  jmp 0x5fd1                             ;   yes -> return 1 (no-op)
    ...
    5f46  push [0xe1e]                           ; ctx
    5f4a  push ax                                ; key = resolve(payload+0x0C)
    5f4f  lcall 0,S_009                          ; the create
    5fbe  mov word ptr es:[si+4],di              ; remember it in the descriptor

So the device *does* find-or-create -- but it keys on the **descriptor-bank
slot (`es:[bx+4]`)**, not on the live object table, and it writes the object
back there after the create. That is why the port's
`object_find_or_create_behavior` (keyed on the object table by handle) and the
device disagree about the key-28000 family: those four uids are the ones whose
bank entries read all-zero (`findings/debugger.md` 3j), so on the device the
guard never latches and each tag-0x05 run creates again -- 4 resources x 2
players = the eight slots -- while the port collapses them to one per handle.
Confirming *why* the write does not stick for those four uids needs one
breakpoint at `5EE2` on the second call (`tools/dbxy_debug.py`); the read side
is settled.

Port work that follows from this, in order:

1. **Settle `v0723` first** -- it is the gate in front of all four player-sprite
   families (`findings/sprite_object_struct.md`, "Measured 2026-12-09"). It
   reads 1 in the port when `res455` runs and the device's eight key-28000
   slots need `0x17`; the write that produces it is a computed-uid store inside
   `res452` (nothing writes the literal uid, and slot 3 does not carry it).
   Until that matches, the object *sets* cannot be compared at all.
2. **Then the duplicate guard.** The device finds-or-creates on the
   **descriptor-bank word `es:[bx+4]`** (`FUN_1008_5e9a` 5ee2, written back at
   5fbe), not on the object table; the four key-28000 uids have all-zero bank
   entries, so their guard never latches and the 2-player loop creates 8. A
   port with `v0723 = 0x17` and the current object-table lookup would create
   4, not 8 -- so model the guard as a per-uid instantiated word with those
   four exempt. `jg_dump_frame --objects` prints keys; the check is 8 at 28000.
3. **Run the show/hide pairs.** The four `0xFFEC` objects are created by
   `res2753` and destroyed by `res2745`, which is reached through a
   *behaviour*: `res2747`'s `L_007c callscript(2745)` and `res2747` itself is
   bound by `callfn 91 2793 21 2747` (builtin 91 appends a kind-21 record). The
   port never runs it, so its four survive -- the same "record 91 not
   dispatched" gap as the behaviour layer.

### Measured 2026-12-09: the port's pre-roll set, and `v0723` is the first gate

`jg_dump_frame ../JUNGBUGD.BIN --objects --ticks 1` now prints 21 objects at
the pre-roll: keys `0 x4, 30, 31, 40 x7, 19000, 28000 x2, 29000 x2, 0xFFEC x4`.
The device reference for the same state (`findings/debugger.md` 3e-3g, and the
state-dependence caveat in the TODO item) is 22 objects with
`0, 30, 31, 40 x6, 1000, 19000, 28000 x8, 29000, 30000`. So there are two
independent differences in the 28000 family alone, and only the second is the
duplicate guard:

1. **The port never reaches the create for three of the four resources.** A
   temporary `JG_TRACE_CREATE` probe in `object_create_from_word` shows **no**
   tag-0x05/tag-0x02 create for res 466, 469, 471 or 474 at all; the two live
   28000 objects (`0x1D5` = res469, `0x1DA` = res474) come from the *builtin*
   path (`object_find_or_create_behavior`, i.e. 90/91/101), which is exactly
   where the find-or-create collapse bites. The tag-0x05 path is gated out.
2. **`v0723` gates every one of the four families.** In `res452`/`res455` the
   four creates sit under `v0723 & {16,1,4,2}` -- bit 16 -> `&v070b[]` (res466),
   bit 1 -> `&v070d[]` (res469), bit 4 -> `&v070f[]` (res0754/res471),
   bit 2 -> `&v0711[]` (res474) -- and the same word gates `res453`/`res454`'s
   destroy loops, so the whole per-player sprite set is one config word. The
   port reads **0** at load, **0** on entry to `res452`, and **1** by the time
   `res455` is entered, i.e. the value is written at run time inside `res452`.
   The device needs bits `16|4|2|1 = 0x17` for its eight slots. Nothing in the
   shipped 13 containers writes `v0723` by literal uid (`grep v0723` finds only
   reads) and it is **not** in JUNGBUGD's slot 3, so the write is either a
   computed-uid array store (the `&v06f7 v13ff+k idx&` writes are the only
   candidates that can address that region) or a builtin -- and that, not the
   clone, is where the object-set mismatch starts.

Reproduce with an env-gated probe in `scene_call_script` printing
`jg_runtime_var_get(rt, 0x0723)` for `fn` 452/455, and one in
`object_create_from_word` printing `(word, resolve_word(word), type)`. Both were
temporary and are not in the tree; `--objects` alone is enough for the counts.
