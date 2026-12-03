# Resource descriptor bank + the object-field builtins (2026-12-03)

Decoded from `JUNGLE.EXE` (Ghidra 12.2 headless, on a *copy* of the analysed
project) and `JUNGS01.DLL`. Every address below is `segment:offset`;
`[VERIFIED]` = read off disassembly/decompilation, `[INF]` = inference.

This supersedes the "descriptor banks" guesswork in `TODO.md`: the bank is
the **per-resource 8-byte entry array**, and tag `0x3B/0x3C` does **not**
populate it.

## 1. What the bank is

`FUN_1008_666a(handle)` (`1008:666a`, 49 bytes) — pure address arithmetic,
no allocation, no bounds check `[VERIFIED]`:

```c
/* 8-byte entry per open-file resource */
entry_far *bank_lookup(u16 handle) {
    u16 chunk = handle / 0x1FBD;                 /* 8125 entries per chunk */
    u16 off   = (handle % 0x1FBD) * 8;
    return MK_FP(*(u16 *)(0x10A6 + chunk*4),     /* chunk seg table */
                 *(u16 *)(0x10A4 + chunk*4) + off);
}
```

- Entry size **8 bytes** (`SHL AX,3`), index = the handle itself (0 is legal).
- Only two chunk pointers exist (`DS:0x10A4/0x10A6`, `DS:0x10A8/0x10AA`); the
  allocator loop stops at `0x10AC`, so chunk >= 2 is unrepresentable. Every
  shipped container has <= 2805 resources, so a flat array is faithful.
- Allocated with the file in `FUN_1008_b9fc` (`WINMALLOC(1, count*8)`,
  count = `DS:0x14CE` from `RESCOUNTRESOURCES`), freed in `FUN_1008_653a`.
- **No allocate-on-miss**: a miss is a zero entry.

### Entry layout

| off | type | meaning |
|---|---|---|
| +0 | u16 | loaded payload **offset** (far pointer low half) |
| +2 | u16 | payload **segment** |
| +4 | u16 | type 15: **JUNGS01 sprite-object offset**; types 1/8/10/16: live-reference count |
| +6 | u16 | type 15: byte "instantiated" flag; per-type union for 8/16 (a pointer/handle) `[INF]` |

Type-15 instantiation is the only writer of +4 (`FUN_1008_5e9a`): it creates
the JUNGS01 object (`S_009`), stores the object offset in `entry+4`, sets
`entry.byte6 = 1`. Types 1/8/10/16 instead inc/dec `+4` as a refcount
(`FUN_1008_5784`, `FUN_1008_e224`).

### `FUN_1008_6782(type, uid)` — the type gate (`1008:6782`)

```c
u16 type_gate(u16 type, u16 uid) {
    u16 h = resolve(uid);
    if (RESGETTYPE(h) != type) return fatal(0x6C);   /* MessageBox, not 0 */
    entry = bank_lookup(h);
    switch (type) {
    case 1: case 8: case 9: case 10: case 12: case 13: case 14:
        return (entry.w0 | entry.w2) != 0;           /* payload loaded */
    case 4: case 7:  return entry.w0 != 0;
    case 15:         return entry.w4 != 0;           /* object instantiated */
    case 16:         return entry.w6 != 0;
    default:         return 0;
    }
}
```

Type mismatch is a **fatal error**, not a false return.

### The value model (`resolve`, inlined ~60 times)

```c
u16 resolve(u16 v) {                 /* v = a script word */
    if (v < 0x13FE) return *(u16 *)(0x151E + v*2);          /* static slot  */
    if (v < 0x159F) return *(u16 *)(0x10AC + 0x27FC - v*2); /* frame local  */
    return v + 0x7531;                                      /* raw handle   */
}
```

So a raw handle `h` is stored in a script variable as `h - 0x7531` (landing
>= 0x8ACF); `v >= 0x159F` means "already escaped". This is why the builtin
wrappers compute `arg - 0x7531` before the type gate.

## 2. Tag 0x3B / 0x3C is INI load/save, not the bank

Record size 10 bytes (`FUN_1008_c298`); handler `FUN_1008_aa68` (`1008:aa68`).
It writes the **one-word uid slot**, and only for profile-backed keys:

| tag | byte 9 | file off -> seg | operation |
|---|---|---|---|
| 0x3B load | 0 | `0xBA7A` -> `1008:a89a` | `slot = atoi(profile[key])` |
| 0x3B load | !=0 | `0xB9FA` -> `1008:a81a` | `slot = profile[key]` (LSTRCPYN 0x7F) |
| 0x3C save | 0 | `0xBB7A` -> `1008:a99a` | `profile[key] = itoa(slot)` |
| 0x3C save | !=0 | `0xBAF2` -> `1008:a912` | `profile[key] = slot string` |

(Earlier notes recorded the quartet as *file offsets* `0xB9FA/0xBA7A/...`;
the segment offsets above are the same functions, `file = 0x11E0 + off`.)

The bank entry is filled later, when the resource is actually loaded
(`FUN_1008_6866` -> `RESLOADRESOURCE` -> `FUN_1008_669c` -> per-type
instantiate).

## 3. The object-field builtins

Calling convention: value stack `DS:0x070E`, index `DS:0x40AC`; the wrapper
reads `argc`, pops right-to-left (`args[0]` = leftmost).

| id | entry | args | semantics | engine status |
|---|---|---|---|---|
| 108 | `1008:11ee` | `(handle, hide)` | `S_072(ctx,obj,hide)` -> **hide flag `obj+0x5C = 1` means hidden** | ported 2026-12-03 (was inverted) |
| 109 | `1008:1250` | `(pause)` | pause/resume clock; resume shifts the pending-timer timestamps by the paused span | ported 2026-12-03 (was wrongly "show/hide") |
| 131 | `1008:18b2` | `(handle)` | gate(15) then `S_078(obj)` = **read `obj+0x3E`** | ported |
| 132 | `1008:18e8` | `(handle, value)` | gate(15) then `S_079(obj,value)` = **write `obj+0x3E`** | ported |
| 134 | `1008:1946` | `(hA, hB, allowA, allowB, group)` | gate both, then `S_048`: group check, visibility override, `IntersectRect`, then a **pixel** overlap test (composite-aware). Returns 1/0 | open (needs pixel test) |
| 138 | `1008:1a5e` | `(handle, x, y)` | gate(15), then `S_080`: rect test + per-pixel transparency test (or `+0x5E` rect-only). Returns 1/0 | open (needs pixel test) |
| 111 | `1008:127e` | `(uid)` | attach a **type-14 cursor object** to the mouse (`FUN_1008_3604`); returns the previous one; uid 0 detaches | open |
| 107 | `1008:11b6` | `(slot, field, vk)` | `FUN_1008_5066` = **write one of the 6 VK codes of an action chord** (`DS:0x3C + slot*12`); not a bank access at all | open (input model) |
| 114 | `1008:12de` | 8 | `S_074` lerp; writes two near-pointer results | dead code: **0 call sites** |
| 115 | `1008:138c` | 10 | `S_075` non-Bezier quadratic path point (see sprite_object_struct.md) | open, 3 sites |

`S_078`/`S_079` verified byte-for-byte (`1000:65aa` is `MOV BX,[BP+6]; MOV
AX,[BX+3E]; RETF 2`; `1000:6a08` the mirror setter). `obj+0x3E` is a
script-visible scratch word: no JUNGS01 render/collision code reads it.

### Related helper bodies

- `FUN_1008_3604` (`1008:3604`): cursor follower attach/detach (`DS:0x1518`
  handle, `DS:0x151A` uid, `GetCursorPos`/`ScreenToClient` re-position).
- `FUN_1008_5066` (`1008:5066`): VK-chord setter, fields 1..7 -> record words
  {3,5,7,6,1,2} -> {+0,+2,+4,+6,+8,+10}; consumed by `FUN_1008_4fde`, which
  registers keys into the 4-byte key-state table `DS:0x40BA..0x44BA`.
- `FUN_1008_e04a` (`1008:e04a`), builtin 109: pause snapshot `DS:0x10BE/0x10C0`
  + flag `DS:0x5A5E`; on resume adds the delta to every record of the
  14-byte-stride timer array `DS:0x55F1` (count `DS:0x1500`) and the
  13-byte-stride array `DS:0x5709` (count `DS:0x1502`).
- `FUN_1008_488e` (`1008:488e`), builtin **137** (not 120): releases a
  player-slot control binding (`DS:0x46B5 + slot*0x200`).
- `FUN_1008_632a` (`1008:632a`), builtin 125: sprite/type-16 overlap blit.

## 4. What the rewrite needs

1. **Bank**: one array per open container, `count` entries of
   `{u16 payload_ofs, u16 payload_seg, u16 instance, u8 live, u8 pad}`.
   A flat array is faithful (chunking is unreachable).
2. **`resolve()`**: the uid/local/raw-handle union above. The engine's
   `jg_runtime_var_get` already wraps handles, but it models "handle" as
   `uid + 0x7531`, which is the *escape inverse*, not a bank index. Getting
   builtin handle arguments exactly right needs this model.
3. **`type_gate()`** with the per-type "exists" word and the 0x6C fatal.
4. **Object fields**: `attr3E`, `group@+0x38`, `status@+0x4E`,
   `hidden@+0x5C`, `hit_when_hidden@+0x5D`, `hit_rect_only@+0x5E`,
   `sprite far ptr@+0x28/+0x2A`, `blit flags@+0x3A`, rect `+0x04..+0x0A`.
5. **Pixel test**: both 134 and 138 need "is palette index non-zero at
   (x,y)" over raw *and* RLE rows, honouring the mirror flags. `FUN_1000_304e`
   reads one pixel; `FUN_1000_2306` compares two sprites over a rect.

## 5. Reproduce

Ghidra headless on a copy: program `JUNGLE.EXE` (`/tmp/verifyexe`), script
`Dump.java` (listing + decompiled C per `seg:off`).

```
1008:666a  bank lookup        1008:6782  type gate        1008:669c  type dispatch
1008:59d2  type-1 load        1008:5e9a  type-15 instantiate
1008:aa68  tag 0x3B/0x3C      a81a/a89a/a912/a99a  the four INI ops
1008:11ee  108   1008:1250  109   1008:11b6  107   1008:127e  111
1008:18b2  131   1008:18e8  132   1008:1946  134   1008:1a5e  138
1008:12de  114   1008:138c  115   1008:155a  120   1008:1a3a  137
1000:65aa  S_078  1000:6a08  S_079  1000:6798 S_080  1000:09be S_048
```

`tools/builtin_usage.py --sites ID` gives the shipped call sites
(107=60, 111=34, 114=0, 115=3, 131=43, 132=28, 134=27, 138=8).

## 6. Object creation, the anchor, and tag 0x3B/0x3C (2026-12-03, second pass)

Answers "where is a sprite object's position initialised": **nowhere.** The
anchor (`obj+0x00/+0x02`) starts at **0** and only ever changes through a
move. Evidence below is instruction-level from `JUNGS01.DLL` (stores
enumerated over all 219 functions) and `JUNGLE.EXE`.

### 6.1 The only anchor writers

| writer | address | what |
|---|---|---|
| `FUN_1000_10c8` | `1000:10e2` | the allocator: `LocalAlloc(LMEM_ZEROINIT, 0x5F)` -> whole object zero, **anchor = 0** |
| `FUN_1000_37ca` | `1000:3815/381a` | the move helper: `x = arg` (abs) or `x += dx` (rel), same for y, then shifts the rect by the delta |
| `S_045` | `1000:6dc4` | state transfer on a type-15 re-bind (copies another object's fields) |
| `S_007` | `1000:1563` | template byte-copy; **no caller at all** (dormant) |

`FUN_1000_61de` and `FUN_1000_1278` write only the **rect** (`+0x04..+0x0B`)
from the anchor, with the same formula:

```
left = x + hot_x - (w-1)/2      top = y + hot_y - (h-1)/2
right = left + w                bottom = top + h
```

`S_009(ctx, group, sprite_ofs, sprite_seg)` (`1000:15b0`) is the sprite-object
constructor. With `(0,0)` — which is what the type-15 instantiator always
passes — it allocates a zeroed object, binds no sprite, and leaves the rect
zero. So **"initial anchor" does not exist as a concept**; the hot spot plus
explicit moves do all the placing.

### 6.2 Creation paths that matter (the model the engine still lacks)

- **tag 0x02** `{u16 tag, u16 uid}` (4 B): `resolve(uid)` -> handle ->
  `RESGETTYPE` -> `FUN_1008_669c(type, uid)` -> per-type instantiate;
  type 15 -> `FUN_1008_5e9a` -> `S_009(ctx,0,0,resolve(payload+0x0C))`.
- **tag 0x05** `{tag, obj_uid, behaviour_uid, flags}` (8 B): `FUN_1008_a312`
  -> instantiate the type-15, optionally `S_025`, then bind the type-13
  behaviour (`S_039`) and run the 17-case behaviour dispatcher.
- builtin **101** (create type-15 by uid) is a third path.
- Type-15 instantiation then builds the frame list: each uid in
  `payload+0x14` is loaded (`669c`), and `S_003` appends `{ofs,seg}` to
  `obj+0x30` (4-byte entries, `obj+0x40` = count); the **first** batch calls
  `FUN_1000_1278` to compute the box once, and every later frame change
  recomputes it via `FUN_1000_63ee` -> `61de`.
- **type-10** `{u16 uid, i16 dx, i16 dy}` is a **hot-spot override**: the
  loader copies the referenced type-1's 20-byte header into a fresh block and
  replaces `+0x0A/+0x0C` with `dx/dy` (`1008:5a66`). It never sets x/y.

### 6.3 Consequence for JUNGMAIN (the concrete case)

`uid 0x13A6` is not a sprite: it is a **profile-backed settings slot**
(`0x3B 00 A6 13 52 80 08 80 00 00` = load int from profile key). The
101x159 / hot(-80,-26) sprite is `res 82` = **frame 10 of the type-15
animation `res 71`** (`uid 0x8B16`), whose script object is created by
`05 00 16 8B 17 8B 00 00` in `res 62`. `JUNGMAIN` contains **zero**
`0x24`/`0x3F` move records and an empty slot 3, so that object's anchor
really is `(0,0)` and its box really is `(-130,-105)-(-29,54)` for frame 10.
Negative/off-corner boxes are normal here (JUNGHIPP/JUNGBURP pass literal
negative coordinates encoded as `coord - 0x7531`).

**Therefore the engine's current object table is a misreading**: it creates
objects from tag 0x3B/0x3C records (INI ops) and renders type-1 resources
directly. The faithful model is: objects come from 0x02/0x05; type-1 is a
frame; positions come only from 0x24/0x3F (absolute/relative, operands
`resolve()`d, and the move force-instantiates the object). Until that is
ported, JUNGMAIN's menu will not render correctly by any placement tweak —
the earlier "anchor init" puzzle was an artefact of the wrong object model.

### 6.4 Reproduce

```
1000:10c8  zeroed alloc        1000:15b0  S_009 ctor      1000:1278  creation box
1000:61de  per-frame box       1000:37ca  the only mover  1000:0178/022c  S_051/S_038
1008:c724  record executor     1008:c874  tag 0x02          1008:c926  tag 0x05
1008:669c  type dispatch       1008:5e9a  type-15 instantiate
1008:a312  tag 0x05 handler    1008:5a66  type-10 hot override
1008:9a2c  tag 0x3F            1008:9444  tag 0x24
```

## 7. Ported into the engine (2026-12-03)

`engine/src/script/runtime.c` now implements the model above:

- **`jg_runtime_object_create(rt, handle, res_index, res_type)`** — the object
  table is keyed by **handle = resource index**; `uid = handle − 0x7531`
  (≡ `handle + 0x8ACF`). Objects start `alive`, `visible`, position `(0,0)`,
  zero rect, exactly like the zeroed `LocalAlloc` in the original.
- **tag 0x02** `{tag, uid}` → `object_create_from_word()`: `res_type(word)` via
  the scene's container lookup, `resolve(word)` for the handle, create only
  when the type is 15 (type 1's dispatcher slot is dead code).
- **tag 0x05** `{tag, obj_uid, behaviour_uid, flags}` → creates the type-15
  object and records `behaviour_res` (the type-13 resource) and the flags
  byte. The type-13 payload is not executed yet (open item).
- **tag 0x03** destroys through `resolve()`; **tags 0x24/0x3F** resolve the
  object and both coordinates, and force-instantiate the object when the move
  is its first reference (the original's `1008:9a2c → 669c(15,uid)`).
- **tag 0x3B/0x3C** are profile slot load/save: they no longer create objects
  and leave the slot at its script-set value (documented divergence — the
  shipped data always presets the slot with a preceding `0x4C` statement).
- `resolve_sprite()` was already frame-aware for `res1_type == 15`, so a
  created object renders its type-15 animation frames.

Measured effect on the shipped containers (first frame, 640×480):

| scene | objects before → after | painted pixels before → after |
|---|---|---|
| JUNGMAIN | 6 → 50 | 0 → 31,460 |
| JUNGHIPP | 14 → 17 | 515 → 56,909 |
| JUNGSHOT | 11 → 37 | 515 → 82,750 |
| JUNGBUGD | 12 → 22 | 77,361 → 31,646 |

Tests: `test_objects`, `test_create_and_bind`, `test_profile_ops` (runtime) and
`test_created_objects` (corpus — asserts JUNGMAIN's `05 00 16 8B 17 8B 00 00`
record produces handle 0x47 bound to type-15 resource 71 with behaviour 72).
