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
| 134 | `1008:1946` | `(hA, hB, allowA, allowB, group)` | gate both, then `S_048`: group check, visibility override, `IntersectRect`, then a **pixel** overlap test (composite-aware). Returns 1/0 | ported 2026-12-09 (scene override) |
| 138 | `1008:1a5e` | `(handle, x, y)` | gate(15), then `S_080`: rect test + per-pixel transparency test (or `+0x5E` rect-only). Returns 1/0 | ported 2026-12-09 (scene override) |
| 111 | `1008:127e` | `(handle)` | **install the mouse-over handler**: gate(14), returns the previous handler's handle; handle 0 detaches. Walks `3604` -> `23c8` (S_029 hit test) -> `ea92`/`35de` (deferred enter/leave events). **Nothing is drawn** | ported 2026-12-10 |
| 107 | `1008:11b6` | `(slot, field, vk)` | `FUN_1008_5066` = **write one of the 6 VK codes of an action chord** (`DS:0x3C + slot*12`); not a bank access at all | open (input model) |
| 114 | `1008:12de` | 8 | `S_074` lerp; writes two near-pointer results | dead code: **0 call sites** |
| 115 | `1008:138c` | 10 | `S_075` non-Bezier quadratic path point (see sprite_object_struct.md) | open, 3 sites |

`S_078`/`S_079` verified byte-for-byte (`1000:65aa` is `MOV BX,[BP+6]; MOV
AX,[BX+3E]; RETF 2`; `1000:6a08` the mirror setter). `obj+0x3E` is a
script-visible scratch word: no JUNGS01 render/collision code reads it.

### Related helper bodies

- `FUN_1008_3604` (`1008:3604`): **mouse-over handler install/detach** (not a
  cursor follower, and nothing is drawn). `DS:0x1518` holds the handler as a
  uid (`handle - 0x7531`), `DS:0x151A` the handle of the object last reported
  under the pointer; a non-type-14 handle is ignored, and a non-zero handle is
  primed with `GetCursorPos`/`ScreenToClient`/`26e2`/`23c8`. The enter/leave
  events are queued by `ea92` (record `{target @+2, arg1 @+6, arg2 @+8}`, cap
  0x28), drained by `35de` once per main-loop iteration and run by
  `c63e`/`cfe2`/`c418` with the object handle and the flag parked in frame
  slots 0/1 (uid 0x13FE/0x13FF). See `builtin_port_status.md`.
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
   reads one pixel; `FUN_1000_2306` compares two sprites over a rect. Ported
   in `scene.c` behind the builtin override (see `builtin_port_status.md`).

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
  behaviour (`S_039`) and run the two dispatchers: `FUN_1000_45b2`
  (16 kinds, apply-and-chain) and `FUN_1000_4b16` (22 kinds, per-frame tick).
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
  object, records `behaviour_res` and the flags byte, and (2026-12-09) copies
  the type-13 payload into runtime-owned storage and runs its record
  interpreters — see §8.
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


## 8. Type-13 behaviour blocks ported (2026-12-09)

Tag 0x05 now implements the `S_039` contract (`JUNGS01 1000:4c8c`) instead of
only recording the resource index:

- The payload is fetched through a new `jg_runtime_ops.res_data` hook (the
  scene resolves the behaviour word to a container type-13 resource) and
  copied into a **private mutable heap block** owned by the runtime, capped at
  `JG_BEHAVIOUR_MAX` (8192; the shipped maximum is 6454 bytes). The original
  `LocalAlloc`/`memcpy` at `1000:4caf–4cd2` has the same private-copy
  requirement because the interpreters rewrite resolved uids, counters and
  armed flags in place. A missing hook, an empty payload, an oversized payload
  or an allocation failure leaves the object unbound, matching S_039's silent
  failure; `behaviour_res` is still recorded.
- Record framing uses `tools/parse7l.py`'s per-kind sizes (kind 20 is the only
  variable-length record; its size is the u16 at +2). The DLL's kind-size
  table at `DS:0x0BCE` is BSS-zero in the shipped image with no writer, so the
  port deliberately does not depend on it.
- `jg_runtime_behaviour_tick(rt, now_ms)` is the per-frame `S_001` pass. It is
  called at the top of `jg_scene_animate`, is driven by the engine clock, and
  returns the number of anchors that moved. It honours `jg_runtime_paused`.
- `beh_cursor` stores current-record offset + 1 (0 = not started) and
  `beh_kind` exposes the current kind. Kind-6 loop control is consumed by the
  advance helper, including the count/reload/break semantics.

Ported record bodies:

| kind | enter (`FUN_1000_45b2`) | tick (`FUN_1000_4b16`) |
|---|---|---|
| 1 | frame window `[resolve(+2),resolve(+4)]` through `FUN_1000_6364` with **current = resolve(+2)**, so entry restarts on `first`; count (`|last-first|+1`, or 0 when rejected) written to +6 | deadline/count loop; interval from resolve(+8); completes at count 0 with interval 0 |
| 5 | arms P0=anchor, P1/P2 (+anchor when +4 ≠ 0), t=0, steps | timed curve step through `jg_sprite_path_step` (the builtin-90/91 interpolator), absolute move |
| 7 | mirror flags from resolve(+2/+4), optional relative move | same helper |
| 9 | arms P0/target/t/steps (relative flag at byte +5) | timed linear step with rounding, absolute move |
| 10 | — | timed relative step, gated on the animated flag (+0x55) |
| 11 | disarms +4 | arms once, then fires at the deadline |
| 12 | immediate move (relative flag at byte +6) | immediate move |
| 13 | latch byte, zero timers | no-op, advance |
| 14 | `S_036`-style interval: writes the interval the tick gates on (dueA) and rebases both deadlines | no-op, advance |
| 15 | frame window `[resolve(+4),resolve(+6)]` through `FUN_1000_6364` with **current = resolve(+2)**; no count write-back | no-op, advance |
| 16 | `S_041`-style interval (+ `S_036` when +4 ≠ 0) | no-op, advance |
| 3/4/6/8/10 | no enter body | 8 hides; 3/6 advance |
| 17 | — | no-op, advance (shipped `11 00 FF FF`) |

Caveats on "ported" (2026-12-09 review):

- Kind 13 stores the latch byte but nothing consumes it yet.
- Kind 17 is a frame setter; every shipped record carries uid `0xFFFF`, which
  the `frame < count` guard rejects, so it is a verified no-op on this corpus.
- Kind 4's tick is inert-counted rather than draw-and-destroy.
- `beh_loop_break` (`obj+0x5A`) has no writer yet, so the kind-6 break branch
  is unreachable.
- `findings/type13_record_kinds.csv` still labels kind 1 "uid-trigger"; the
  payloads say frame window + count + interval uid. The CSV is a DB snapshot
  and the DB is currently empty, so the fix is to re-export after rebuilding
  `ne_analysis.duckdb` (`3_review.py --export-findings findings/`).
- The S_036/S_041 timer-pair to `obj+0x14..0x22` mapping is inferred from the
  tick's gating (dueA is the compared deadline, interval at +0x20/0x22).
  Kinds 14 and 16 both arm dueA/intervalA so a chained mover steps at the
  recorded interval; the second pair is rebased per the decode table.

Still inert (counted by `jg_runtime_behaviour_inert`, never executed, never
crash):

- **kind 2** (multi-uid trigger): internals are `[INFERRED]` in the decode
  report, so the block waits at the trigger record. This is why the main
  scripts' natural moved-object counts do not change: every shipped main-script
  binding is either resource 44 (kind 1) or a kind-2 trigger table (JUNGMAIN
  resource 72).
- **kinds 19/20/21** (host script callback via `ctx+0x0C`) and **kind 22**
  (set sprite via host callback `ctx+0x10`): the callbacks are not wired in
  the engine. The tick returns "finished" so one inert record cannot stall a
  whole block forever — a documented divergence from the original, which
  returns 0 and continues through the callback's pending flag.
- Kind 4 (draw + destroy) is dead in the corpus and inert.
- Kind 1's tick reproduces the decode report's deadline/count body; who
  increments `obj+0x46` inside the configured frame window was unresolved
  until 2026-12-07 -- it is `FUN_1000_36a2` -> `FUN_1000_63ee`, which 35cc
  invokes after setting `obj+0x51`, and the engine steps in the same place
  (see the 6364 section below).

### `FUN_1000_6364`, the shared frame-window setter (decoded 2026-12-07)

Kind 1 and kind 15 both go through one routine, `1000:6364`. Its arguments are
pushed **rightmost first**, so the callee's `param_1..4` are `last, first,
current, obj` -- reading the push blocks at `1000:46ab` (kind 1) and
`1000:4a6d` (kind 15) rather than the record layout is what settles it:

| kind | record | call |
|---|---|---|
| 1 | `{1, first@+2, last@+4, count@+6, interval@+8}` (10 bytes) | `6364(resolve(+4), resolve(+2), resolve(+2), obj)` |
| 15 | `{15, current@+2, first@+4, last@+6}` (8 bytes) | `6364(resolve(+6), resolve(+4), resolve(+2), obj)` |

So kind 1's *current* argument is its own `first`: entering a window always
restarts the animation there, it is **not** a clamp of whatever frame the
object was showing (the pre-decode port kept an in-window frame). Kind 15's
window lives one word later than the old port read it: a shipped record like
`0f 00 cf 8a cf 8a e8 8a` is `[0,25]`, not `[0,0]` (all 40 shipped kind-15
records have `current == first`).

Body, in order:

1. **Gate.** If `first >= obj+0x40` or `last >= obj+0x40` the call returns 0
   and writes **nothing** -- no window, no frame, no animated/redraw flag
   (`1000:636f`-`637a`). `obj+0x40` is the frame count of the object's current
   sprite bank (the type-15 header's word at +2; 1 for a bare type-1).
2. `obj+0x48 = first`, `obj+0x4a = last`, `obj+0x53 = (first <= last)`,
   `obj+0x55 = (last != first)`, `obj+0x51 = 1` (redraw request).
3. `obj+0x46 = current` clamped into the window (to `first` when it falls
   outside, in either direction).
4. Return `|last - first| + 1`.

Consequences for the callers: kind 1 always writes the return to record `+6`
(**0 when the window was rejected**, `1000:46ba`), clears `obj+0x4F` and does
not chain; kind 15 ignores the return and always chains (`1000:4a77` ->`49aa`).

The engine implements both in `beh_frame_window` (`runtime.c`) with the bank
count from a new `jg_runtime_ops.frame_count` hook (`scene_frame_count` in
`scene.c`); a NULL hook means "cannot tell" and skips the gate. Tests:
`test_frame_window_contract` (kind-15 field order, clamping, rejection, kind
1's count-on-rejection) and the corrected `test_frame_window_step`. The menu
frame is unchanged by the fix (`oracle_menu` still measures 95.53 / 95.73 /
96.60 %, the same as before it; byte-identical frames for all 13 containers at
tick 30): every shipped kind-15 window is followed by a record that re-arms
its own window, and JUNGMAIN's only kind-1 windows are `[10,10]` (res44) and
`[0,1]` (res105), where "reset to first" and "keep the current frame"
coincide. Its value is the contract, not pixels -- and it is
what disproves the first B1 hypothesis (see `findings/oracle.md`).

Corpus evidence (`test_type13_movers`): the main scripts bind no
mover-bearing payload, so the test binds the scene's own type-13 mover
resource through the shipped tag-0x05 path and runs two seconds of frames:

| scene | payload | result | nonzero objects before → after / total |
|---|---|---|---|
| JUNGMAIN | res 481 | (−7,−6) | 0 → 1 / 51 |
| JUNGHIPP | res 4175 | (45,0) | 1 → 2 / 18 |
| JUNGBUGD | res 2772 | (27,−50) | 1 → 2 / 23 |
| JUNGSHOT | res 1182 | (450,0) → (−475,0) | 1 → 2 / 38 |

The natural baseline (after `jg_scene_run_main` only) remains JUNGMAIN 0/50,
JUNGHIPP 1/17, JUNGBUGD 1/22, JUNGSHOT 1/37.

### The host staging (kinds 19/20/21) and kind 22's sprite bind (2026-12-07)

Decoded from JUNGS01 seg1 (file = seg offset + 0x850; objdump on the raw DLL
prints *file* offsets, so a `call 0x4c0e` is seg 0x43be) and JUNGLE.EXE.

**Tick table** `FUN_1000_4b16` (jump table at seg `0x4b38`, 22 entries,
`bx = (kind-1)*2`):

| kind | body |
|---|---|
| 19, 21 | `FUN_1000_43be(obj, size-table[record+0])`, then the body sets `di = 0` → **return 0 (stay)** |
| 20 | `FUN_1000_43be(obj, record[+2])` → returns its AX |
| 22 | `FUN_1000_4d86(obj)` → returns its AX |
| 3, 6, 13, 14, 15, 18 | the advance stub at seg 0x4c08 → return 1 |
| 1, 2, 4, 5, 7..12, 16, 17 | their own bodies (ported, §8) |

**`FUN_1000_43be`** (file 0x4c0e) is the shared staging routine behind
19/20/21: it returns 1 early when neither `ctx+0x0C` nor `ctx+0x0E` is set, has
**two** latches (`ctx+0xA7F`, `ctx+0xA80`), copies `size` bytes from the
object's behaviour array into `ctx+0xA84`, sets `obj+0x5B = 0`, `obj+0x59 = 1`,
`obj+0x54 = 1`, then `lcall far [ctx+0x0C]` with `(far ptr ctx+0xA84, obj+0x3C)`
and clears the latch. JUNGLE's callback `FUN_1008_c59e` (flat 0xd77e) switches
on the staged record's first word:

| staged | action |
|---|---|
| 0x12 (18) | import `0:0xbe56/0xe6e6` with staged word +2 |
| 0x13 (19) | import `0:0x8c29` with `(0x0E2A, 0x04C8, 0, 0, 0)` — **not identified** (5 args; the ordinal is not in the repo's import notes) |
| 0x14 (20) | the command-stream runner (flat 0xd904) — this is what the engine runs inline |
| 0x15 (21) | run-script (flat 0xd686) — this is the engine's per-frame callback |
| 0x16 (22) | not in this switch: kind 22 does **not** use `ctx+0x0C` |

**`FUN_1000_4d86`** (file 0x55d6) is kind 22, "bind a preloaded sprite". Record
is 12 bytes `{22, uid@+2, 0@+4, sprite_off@+6, sprite_seg@+8, gate@+0x0A}`:
a zero gate byte or a null far pointer returns 0 (no advance); otherwise it
stores the pointer at `obj+0x28/+0x2A`, derives the placement from the sprite
header (`+2` width, `+6` height) and its hot spot against `obj+0x04..0x0B`,
sets `obj+0x52` (clipped), `obj+0x51 = 0`, `obj+0x4E = 1`, optionally repaints
(`0x4cd2`) and refreshes (`0x3ef2`), and **always returns 0**.

**Corpus census** (all 13 containers, type-13 resources, 2026-12-07):
kinds 18/19/21 = **0** records, 20 = **2339**, 22 = **1**. The single kind-22
record is JUNGLE.BIN res87 `16 00 03 8b 00 00 00 00 00 00 00 00` — gate byte
`+0x0A = 0`, null pointer — so shipped content exercises only the gated path,
which is a verified no-op that does not advance.

Ported: kind 22's gate in `beh_tick` (stay, no inert count) plus a
`beh_enter` case so the enter pass stops on it without blaming the tick; kind
19 stays inert with the census recorded; kind 21 is unchanged (its records are
appended at runtime by builtin 90/91, never stored). Tests:
`test_behaviour_kind22`.

## 9. Type-13 kind 2: dynamic composite parts (reversed 2026-12-09)

**Correction to the earlier note.** The 2026-12-03 decode called kind 2 a
"multi-uid trigger ... fires when one satisfies the test". It is not: there is
no predicate over other objects. `FUN_1000_0d3c` (905 bytes, the only body
behind `4b16` case 2) is the **parts updater** that the older
`sprite_object_struct.md` note described as the composite producer. Both
descriptions were of this function; the "fire" is a *change* in the part set.

### Record layout (14 bytes, `TYPE13_SIZES[2]`)

```
+0   u16 kind = 2
+2   u16 frame index 0   \  up to 4 frame-bank indices, each encoded as a
+4   u16 frame index 1    } script word (literal index i is stored as
+6   u16 frame index 2    } i - 0x7531, so resolve() yields i)
+8   u16 frame index 3   /
+A   u16 interval, as a uid (0xFFFF = keep the current interval)
+C   u8  "evaluated" flag  (cleared by the enter body, set at the end)
+D   u8  index count (0..4)
```

### Body (`1000:0d3c`), instruction-level

```c
u16 kind2_tick(obj *o) {
    u32 now = timeGetTime();
    if (now < o->dueA) return 0;                       // 0d4e: timer gate
    rec = o->beh_cursor;                               // +0x34
    if (rec->byte[0xC] != 0) return 1;                 // already evaluated -> advance

    if (rec->word[0xA] != 0xFFFF) {                    // 0d62: interval update
        o->intervalA = resolve(rec->word[0xA]);        // obj+0x20/0x22
        o->intervalB = 0;                              // +0x22 = 0
    }
    if (o->latch58 == 0 || o->dueA == 0) o->dueA = now;
    o->dueA += o->intervalA;                           // 0d9x: 32-bit add

    saved = o->rect;                                   // +0x04..+0x0A

    if (!o->parts) o->parts = LocalAlloc(0x1010, 0x30);   // 4 * 12 bytes
    if (!o->parts) { ... tail ... }

    /* 1. resolve the record's indices through the object's frame bank */
    n = 0;
    for (i = 0; i < rec->byte[0xD]; i++) {
        u16 h = resolve(rec->word[2 + 2*i]);            // uid table ctx+0x44C
        if (h == 0xFFFF) continue;                      // 0xFFFF = skip
        if (o->frameCount <= h) return 1;               // +0x40 bounds -> advance
        far = o->frameBank[h].far;                      // +0x30, 4-byte entries
        if (!far.seg) far = expand_frame(far.ofs, o);   // 1000:606e lazy build
        if (!far) return 1;
        newfar[n++] = far;
    }

    /* 2. "unchanged" = object not dirty (+0x57 clear) AND same count */
    unchanged = (o->b57 == 0 && o->partCount == n);

    /* 3. write the far pointers; count how many were already equal */
    same = 0;
    for (i = 0; i < n; i++) {
        if (!unchanged || o->parts[i].far != newfar[i]) { o->parts[i].far = newfar[i]; unchanged = 0; }
        else same++;
    }
    if (o->partCount == n) changed = (same != 0); else o->partCount = n;

    /* 4. rebuild every part box from that part's own sprite header, then
          either test the object rect against the saved one, or union the
          boxes of the parts whose far pointer was unchanged */
    build_part_boxes(o);                                // 1000:0b30
    if (!changed) o->onScreen = IntersectRect(o->rect, saved);   // +0x52
    else { for (i = same; i < n; i++) union_rect(part[i].rect, running); }

    o->dirty57 = 1; o->status4E = 1; rec->byte[0xC] = 1; o->redraw51 = 0;
    if (o->b50) refresh_clip_list(o);                   // 1000:4482
    if (!changed) { if (n - same) commit(o); }          // 1000:36a2
    else { erase(saved); o->prevRect = o->rect; o->b56 = 1; }

    return (o->intervalA || o->intervalB) ? 0 : 1;      // stay if scheduled
}
```

Enter body (`45b2` case 2, `1000:46c8`): `o->moved4F = 0; rec->byte[0xC] = 0;`
— clears the evaluated flag so the next pass re-evaluates.

### Engine-relevant summary

- **No trigger, no other objects involved.** The parts are *frames of the same
  type-15 object*, selected by index out of its frame bank (`obj+0x30`,
  count `obj+0x40`), i.e. the same uid list the renderer already walks.
- Up to **4 parts** (the allocation is `0x30` = 4 * 12); `0xFFFF` entries are
  skipped; a bad index aborts the evaluation and advances.
- It is **interval-driven**: at most one evaluation per `intervalA`; with a
  zero interval it evaluates and advances in the same tick, otherwise it
  evaluates, sets `+0xC`, and advances on the next due tick.
- Part boxes are always recomputed from each part's own sprite header (same
  `x ± hot − (dim−1)/2` placement as a single sprite), and the object rect
  becomes their union.
- The rect/erase bookkeeping (`0b30`, `5dd2`, `5e42`, `36a2`, `3712`, `4482`)
  is the dirty-rect pipeline; a rewrite can use its own compositor as long as
  the *part set* and the union rect match.

Reproduce: `1000:0d3c` (body), `1000:4b6c` (`4b16` case-2 thunk), `1000:45b2`
case 2 (`1000:46c8`), `1000:0b30` (part boxes), `1000:5dd2` (rect intersect),
`1000:5e42` (rect union), `1000:606e` (lazy frame expand), `1000:4482` (clip
list refresh).
