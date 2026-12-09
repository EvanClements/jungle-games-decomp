# Input / event path — implementation-ready spec

> **2026-12-04: §2 and §13's input model is superseded.** The
> instruction-level pass in `input_path_p3.md` shows there is no per-frame key
> poller and no 4-slot `DS:0x4ADB` reader in that layer: `DS:0x40BA` is a
> 256-entry `{action, latch, state}` VK table derived from the builtin-107
> chord records, fed by the WndProc. Read that file before porting the mouse
> half; the rest of this dossier stands.

Status: **analysis only** (2026-07-26). Scope: (1) the `0x4ADB` event table and
its missing polling reader, (2) mouse-button slots and hot-spot routing,
(3) tag `0x1E` event posting + queue drain, (4) builtins 107, 137 and 120.

Evidence base: the shipped containers (`JUNGLE_DATA`), the repo findings, and
`tools/parse7l.py dis` / `tools/builtin_usage.py --sites`. Anything that needs
new disassembly is in **Ghidra questions** at the end. Existing engine
behaviour and exact line numbers are cited so the port can start without
re-reading this analysis.

---

## 1. The `0x4ADB` event table

### 1.1 Tag `0x0C` record layout (12 bytes)

`findings/stream_tag_ops.csv` (handler `0x29c4`, corrected from the old `0x3ba4`; "pure logic"):
256-entry × 11-byte table at `DS:0x4ADB`; the record sets **one of 4 u16
slots** or a **flag byte** per entry.

Verified record shape (all 355 tag-0x0C records found by
`parse7l.disassemble_stream` over the 13 type-14 corpora):

```
off  size field
+0   2    tag      = 0x000C
+2   2    idx      Windows VK code, 0 = all entries
+4   2    value    uid word; handler script = var_get(value) (see 1.3)
+6   1    selC     non-zero -> slot 2  (engine mapping)
+7   1    selB     non-zero -> slot 1
+8   1    selFlagLo
+9   1    selFlagHi  non-zero -> flag byte = (selFlagHi != 0)
+10  1    selD     non-zero -> slot 3
+11  1    (reserved; 0 in every shipped record)
```

Priority in the current engine (`engine/src/script/runtime.c:725-739`,
executor at `:1559-1565`): flag first (`sel[2]|sel[3]`, i.e. bytes 8/9),
then C (byte 6) → slot 2, B (byte 7) → slot 1, D (byte 10) → slot 3,
otherwise slot 0. This exact priority is an **engine convention** — the
original handler body is **`FUN_1008_29c4`** (executor case 0x0C -> `FUN_1008_29c4`),
decompiled in §13; it confirms this priority exactly.

### 1.2 What the corpus actually binds

A full re-scan of the type-14 streams (`parse7l.disassemble_stream`) finds
**355** tag-0x0C records (PROJECT.md:274's "208" is an older, partial count).
Only **four** selector patterns occur:

| selector bytes (6..11) | slot (engine) | count | representative keys |
|---|---|---|---|
| `00 00 00 00 00 00` | 0 | 121 | ESC 0x1B, ENTER 0x0D, F1 0x70, numpad `*` 0x6A |
| `00 01 00 00 00 00` | 1 | 54 | HIPP F1–F10 0x70–0x79; BUGD/HIPP numpad `+`/`-` |
| `01 00 00 00 00 00` | 2 | 117 | HIPP F1–F5 + G/L/Q/W/1/2; BUGD/HIPP numpad `+`/`-` |
| `00 00 00 00 01 00` | 3 | 63 | ESC/SPACE bind **and** unbind in game screens |

No shipped record uses the flag bytes (8/9); the flag path is dead in this
corpus but must still be stored for fidelity.

Key families (all in `DS:0x4ADB` indexed by VK): ESC 0x1B, ENTER 0x0D, TAB
0x09, SPACE 0x20, digits 1–5, letters B/M/D/H/P/S/Q/W/G/L, numpad
`*`/`+`/`-` (0x6A/0x6B/0x6D), F1–F12 (0x70–0x7B), plus slot-3 pause keys.
Every scene's `res0001` binds numpad `+`/`-` on slots 0, 1 and 2 to small
audio toggles (handlers resolve to resources 4–9, e.g. BUGD res0001):
`1008:3c…` data is uniform boilerplate.

### 1.2a The menu's letters start the minigames (decoded 2026-12-08)

JUNGMAIN `res0001` — the same boilerplate every scene carries — binds **single
letters on slot 2**, and each handler is a one-record script that calls
`res32(index)`, i.e. exactly the endpoint the mouse click chain reaches
(`findings/scene_switch.md` §1):

| VK | key | value uid | resolves to | script | scene |
|---|---|---|---|---|---|
| 66 | `B` | 0x8AE3 | 20 | `res20` | 1 `jungburp.bin` |
| 68 | `D` | 0x8AE4 | 21 | `res21` | **2 `jungbugd.bin`** |
| 72 | `H` | 0x8AE5 | 22 | `res22` | 3 `junghipp.bin` |
| 80 | `P` | 0x8AE6 | 23 | `res23` | 4 `jungpinb.bin` |
| 83 | `S` | 0x8AE7 | 24 | `res24` | 5 `jungshot.bin` |
| 77 | `M` | 0x8AEB | 28 | `res28` | (menu/back: the ESC handler) |

`res20..24` are each a single 8-byte record `{uid-of-res32, uid-of-index}` —
`ef 8a 00 01 d0..d4 8a` — so `D` runs `res32(2)` and the scene switches to Bug
Drop. The rest of the menu's table: numpad `+`/`-` on slots 0/1/2 (audio),
numpad `*`, SPACE and ESC on slots 0/1.

**There are no arrow-key, TAB or ENTER bindings in JUNGMAIN at all.** Scanning
all 355 tag-0x0C records in the 13 containers finds no VK 0x25–0x28 anywhere;
arrows, X/Z/C, `,`/`.`/`/` appear only in the *player control* chords written by
builtin 107 (§4), which is gameplay input, not menu navigation. The menu is a
pointer surface with letter shortcuts bolted on — so "navigate with arrows or
TAB" does not exist in this game, but "press D for Bug Drop" does.

### 1.3 `value` resolution

`value` is a uid word, not a raw resource index. `jg_runtime_var_get`
(`runtime.c:87-105`) implements the same resolve the VM uses: uid < 0x13FE =
static global, 0x13FE..0x159E = current frame local, ≥ 0x159F = handle
`(uid + 0x7531) & 0xFFFF`. Example: `0x8B40 → 0x71 (113)`, so a tag-0x0C
record with value `0x8B40` runs resource 113. `value == 0` means *unbind*
(BUGD res56 writes `1b 00 00 00 …` to disable ESC, then
`1b 00 07 8b …` to re-enable resource 56).

`jg_scene_dispatch_key` (`scene.c:513-521`) already does
`slot[pressed ? 0 : 1] -> var_get -> scene_call_script(fn, NULL, 0)`.
It does **not** pass arguments. Whether the original passes the VK / a
button mask is unverified (Ghidra Q1).

### 1.4 Current engine model / gaps

- `jg_event_slot { uint16_t slot[4]; uint8_t flag; }`
  (`runtime.h:223`, array in `runtime.c:47`). The original entry is 11 bytes
  (4 × u16 + flag + 2 unknown bytes); the engine drops the 2 unknown bytes
  (Ghidra Q1/Q8).
- `idx == 0` must broadcast to all 256 entries (stream_tag_ops says "0=all"),
  but `jg_runtime_set_event` only writes `events[0]`. No shipped record uses
  idx 0, so this is latent only.
- `dispatch_key` only ever reads slots 0 and 1. Slots 2/3 are stored and
  never dispatched — that is the P3 gap (`TODO.md:574-579`).

---

## 2. The missing polling reader (hardware state -> 4 slots)

### 2.1 Original state layout (from the decoded notes)

| Object | Address | Evidence |
|---|---|---|
| Per-player key-state table | `DS:0x40BA .. 0x44BA` = 4 × 256 bytes | `findings/descriptor_bank.md:136`, `sprite_object_struct.md:354-365` |
| Player device slots | `DS:0x44BA + slot*0x200`, slot = 0/1 | `stream_builtins.csv:49`, PROJECT.md:402-403 |
| Device type byte | slot base `+0x1FB` (1/2/3) | same |
| Device status byte | slot base `+0x1FF` | same |
| Device dispatch | `0x4EE6` joystick capture, `0x61BE` key state, `0x85DE` rect | `stream_builtins.csv:49` |
| Key-binding pass | `FUN_1008_4fde` (registers keys into `DS:0x40BA..0x44BA`) | `descriptor_bank.md:134-137` |
| Action chord table | `DS:0x3C + slot*12`, 6 VK words | `descriptor_bank.md:115,134-135`; §4 below |
| Raw key query | builtin 47 = `GetKeyState(vk) < 0` | `stream_builtins.csv:4` |
| Device attach / detach | 137 `1008:1a3a` → `0x5A6E`; `FUN_1008_488e` releases | `descriptor_bank.md:141-142`, `stream_builtins.csv:49` |

Interpretation that fits all of the above: **each of the 4 table slots is one
input source/player**, and the reader walks the 4×256 key-state table,
edge-detects transitions, and runs `event_table[vk].slot[source]`.

The engine's best-effort mapping (`sprite_object_struct.md:354-365`) is
slot 0 = key down, slot 1 = key up. The remaining slots are the P3 "mouse
buttons (1/2/4) and joystick" slots (`TODO.md:574-579`). Windows VK codes
`VK_LBUTTON=1`, `VK_RBUTTON=2`, `VK_MBUTTON=4` make mouse buttons fall out of
the same 256-entry GetKeyState matrix naturally; joystick buttons have no VK
equivalent and need a synthetic index (candidate 1..4 — unverified).

### 2.2 Recommended port (conservative, faithful seams)

Add to `jg_runtime` (`runtime.c:34-60`):

```c
uint8_t key_prev[256];          /* previous frame, for edge detect */
uint8_t mouse_prev;             /* bit0=1(btn1), bit1=2(btn2), bit2=4(btn4) */
uint16_t input_device[2];       /* builtin 137: type+1 in high byte or separate */
```

Reader entry point (new, e.g. `jg_runtime_poll_input(rt)`), called from the
platform pump each iteration before `jg_scene_tick`:

```
for source in 0..3:
    state = source==0/1 ? keyboard_state[source] : ...
    for vk in 0..255:
        down = state[vk]
        if down != prev[source][vk]:
            slot = down ? 0 : 1          // verified mapping
            run_handler(event_table[vk].slot[slot], vk, down)
```

Mouse buttons: feed `jg_scene_dispatch_mouse_button(s, vk, pressed, x, y)`.
- Set the pointer position (same transform as `jg_runtime_set_mouse`,
  identity at 1:1; `scene.c:404-406`).
- Source slot = 2. Dispatch `event_table[vk].slot[2]` with
  `vk in {1,2,4}`.
- **Hot-spot semantics:** the handler needs the object under the pointer,
  not the raw VK. Run the same `hit_test` used by builtin 111
  (`jg_runtime_ops.hit_test` / `scene_hit_test`, `scene.c:892-905`), then
  pass the resulting object handle as the first script argument and the
  button/press state as the second — exactly the `c63e` convention (object
  in uid 0x13FE, flag in 0x13FF) used for the mouse-over queue. Corpus
  support for "v13FE is a button mask/handle": JUNGMAIN res49/res50 read
  `v13fe & 1`, `& 2`, `& 4` (bits = `VK_LBUTTON/RBUTTON/MBUTTON`), and
  res47 bridges a boolean to them. This is the closest shipped evidence for
  the argument convention; the exact original mapping remains Ghidra Q2.

Joystick: source slot = 3, index = joystick button number (candidate 1..4),
state from `joyGetPos`/SDL gamepad. If no joystick is opened at boot, the
slot simply never fires.

Keyboard: the current event-driven path (`main.c:53-58` → `jg_runtime_set_key`
+ `jg_scene_dispatch_key`) is behaviourally equivalent for normal keys and
can stay; keep `jg_runtime_set_key` as the state source so a future poller
sees the same bytes. The poller is required for (a) mouse-button slots,
(b) focus-loss key releases, and (c) the chord/action layer (§4).

Platform additions (`platform.h`, `sdl3.c:57-95`): a
`JG_EVENT_MOUSE_BUTTON` kind carrying `x, y` and a `button` in
`{1,2,4}` (SDL left→1, right→2, middle→4), and `main.c` forwarding it to
`jg_scene_dispatch_mouse_button`. JS/Escape handling stays as-is.

---

## 3. Tag `0x1E` event posting and the queue drain

### 3.1 Record layout and routing

`stream_tag_ops.csv:32` row 30: `8-byte; reads record+4 uid`. Executor case
0x1E routes to `FUN_1008_ea92`; `findings/scene_viewport.md:182-186` states
the call as `ea92(resolve(+4), resolve(+6), resolve(+2) - 0x7531)`.

Verified 8-byte record (65 records across the corpus):

```
+0  u16 tag  = 0x001E
+2  u16 target_word    (uid / local / var, resolved through the var store)
+4  u16 arg1_word      (resolved through the var store)
+6  u16 arg2_word      (resolved through the var store)
```

`ea92(target_uid, arg1_handle, arg2_handle)` where
`target_uid = (resolve(+2) - 0x7531) & 0xFFFF`. Evidence that the resolve
must go through the variable store (not a plain uid+0x7531):
- plain uid words: `0x8B40` → resource 113, `0x9592` → resource 2755,
  `0x9E15` → resource 4934, all type 14;
- **locals**: JUNGMAIN res576 has `target_word = 0x13FF` (frame slot 1);
- **globals**: JUNGMAIN res559 posts to `0x0021` (a static global that holds
  the next scheduler handle); INT1/INT2 res0054 post to `0x8AEB` (res 28).

Targets are overwhelmingly type-14 command streams. Two concrete chains:
- **HIPP res7053** `1e 15 9e 5e 9e ff 13` → target 0x9E15 = res4934,
  arg1 = resolve(0x9E5E) = res5007 (type 9), arg2 = resolve(0x13FF) = frame
  slot 1. res4934 stores `v1402 = 3`, emits tag 0x22, then calls
  `res4933(v13fe, v13ff, v1400, v1401)`. That is a pure cross-script event.
- **JUNGMAIN res547** self-posts when `v0023 == v0024` (`1e f2 8c 00 00 00 00`
  → uid 0x8CF2 = res547). The menu timeline's scheduler uses this loop;
  **res559** posts to global 0x0021. This is why the timeline cannot run
  today.

### 3.2 Queue and drain (original)

- `ea92` appends a 0x12-byte record `{u16 …, target uid @+2, arg1 @+6,
  arg2 @+8}` to a queue with cap **0x28 = 40** (fatal error 0x70 on
  overflow) — `builtin_port_status.md:190-233`.
- `FUN_1008_35de` drains it once per main-loop iteration (from `0000` at
  `1008:0085`), iterating the live count and clearing afterwards.
- `FUN_1008_c63e` resolves both arguments and parks them in frame slots 0/1
  (uids 0x13FE/0x13FF), then `cfe2`/`c418` run the target type-14 stream
  (recursion guard `DS:0x1514` = 30, fatal error 0x6A).
- The same queue/poster is used by the mouse-over path (`0x8ACF` = leave
  handle 0, `0x8AD0` = enter handle 1).

### 3.3 Engine today

**Ported 2026-12-04 (`051729e`).** The mouse-only queue was generalised:
`jg_script_event {target uid, arg1, arg2}` plus
`jg_runtime_post_event`/`jg_runtime_event_dispatch`; the mouse bridge posts
`H + 0x8ACF` so hover and tag-0x1E events share one queue and one drain.
Tag 0x1E is handled explicitly in `jg_script_exec` (8 bytes) and
`jg_scene_tick` drains before timers. Tests: `test_tag1e_queue` (plain
uid/local/global targets, re-entrant post, uid 0 and the leave uid skipped,
cap) and `test_tag1e_scene` (real type-14 target runs on the next tick with
its args). Divergence: overflow drops the 41st record instead of the
original's fatal 0x70.

### 3.4 Recommended port

1. In `runtime.c`, generalise the queue entry:
   ```c
   typedef struct { uint16_t target; uint16_t arg1; uint16_t arg2; }
       jg_script_event;
   jg_script_event event_queue[40];
   size_t event_queue_count;
   ```
2. Add `void jg_runtime_post_event(jg_runtime *rt, uint16_t target_word,
   uint16_t arg1_word, uint16_t arg2_word)` implementing the resolve above;
   skip when the resolved target handle is 0 or out of the caller's range.
   Keep the mouse path posting into the same queue (`target` = registered
   handler handle, `arg1` = hovered object handle, `arg2` = 1/0 or a button
   mask) so ordering between hover and script events is preserved.
3. Add `size_t jg_runtime_event_dispatch(jg_runtime *rt)` (the `35de`
   equivalent): iterate the live count, set uid 0x13FE = arg1 and
   0x13FF = arg2, `ops.call_script(target, args, 2)`, then clear. Re-entrant
   posts append to the live count (do not clear first) — the existing
   `jg_runtime_cursor_dispatch` comment/code already gets this right
   (`runtime.c:980-1001`); copy that pattern.
4. In `jg_script_exec`, handle tag 0x1E explicitly before the generic
   side-effect tail (`runtime.c:~1560`, next to the 0x0C case):
   ```c
   if (tag == 0x1E) {
       if (pos + 8 > len) return fail(...);
       jg_runtime_post_event(rt, rd16(buf,pos+2), rd16(buf,pos+4), rd16(buf,pos+6));
       pos += 8; continue;
   }
   ```
   Do **not** put it in `scene_effect`: the runtime owns the queue, and the
   runtime unit tests can then exercise it with a synthetic caller.
5. `jg_scene_tick` calls the general drain in place of
   `jg_runtime_cursor_dispatch` (or have cursor dispatch delegate).

## 4. Builtin 107 — action-key chord writer

`stream_builtins.csv:21`: 107 → helper `0x6246(a2, a3, byte a1)`;
`descriptor_bank.md:115`: `(slot, field, vk)` writes one of 6 VK codes of a
chord at `DS:0x3C + slot*12`; consumer `FUN_1008_4fde`.

All **60** shipped call sites (`--sites 107`) are identical in shape:

```
107 slot field &v06a5 slot*6+k arr[]     argc=3
```

5 containers × 12 calls (JUNGBUGD/JUNGBURP/JUNGHIPP/JUNGPINB/JUNGSHOT
res0447/0448/0449), e.g. BUGD res449:

```
107 0 3 v06a5[0]   107 0 5 v06a5[1]   107 0 7 v06a5[2]
107 0 6 v06a5[3]   107 0 1 v06a5[4]   107 0 2 v06a5[5]
107 1 3 v06a5[6]   ...                 107 1 2 v06a5[11]
```

`slot` is 0/1 (two players). `field` order is always `3,5,7,6,1,2` — field 4
is never used. `v06a5` is the 12-word player/key config table filled by the
res451 setup chain (tag 0x3B profile loads / slot-3 init defaults); values
are Windows VK codes (arrows 0x25–0x28, X/Z/C, 1/2, `,`/`.`/`/`).

Field → byte offset in the 12-byte chord record (`descriptor_bank.md:134-135`
"fields `{3,5,7,6,1,2}` -> `{+0,+2,+4,+6,+8,+10}`"):

| field | word offset | byte offset |
|---|---|---|
| 3 | 0 | +0 |
| 5 | 1 | +2 |
| 7 | 2 | +4 |
| 6 | 3 | +6 |
| 1 | 4 | +8 |
| 2 | 5 | +10 |

Implementation (runtime):
```c
uint16_t chord[2][6];          /* DS:0x3C mirrored */
case 107:
    if (argc < 3) return 0;
    slot = args[0]; field = args[1]; vk = args[2];
    if (slot > 1) return 0;
    switch (field) { case 3: w=0; break; case 5: w=1; break;
                     case 7: w=2; break; case 6: w=3; break;
                     case 1: w=4; break; case 2: w=5; break;
                     default: return 0; }
    rt->chord[slot][w] = (uint16_t)vk;
    return 0;                       /* original helper returns nothing */
```
Return value is unused at all 60 sites (statement position). Do not raise on
an unknown field; the original silently writes through a field table.

**Q3 answered (2026-12-04, decompiled).** `FUN_1008_4fde(handler, action)`
*is* the binding pass: it walks the 256 x 4-byte key table at
`DS:0x40BA..0x44BA`, clears every entry whose key byte equals `action`, then
(when `handler != 0`) clears `DS:0x48D1[action]`, reads the 12-byte chord at
`DS:0x3C + action*12` as six u16 VK codes, writes `{action, handler,
chord_byte@+1}` into `key*4`, and calls `FUN_1008_4e6e(key)` when
`GETKEYSTATE(key) < 0`. The chord writer is therefore pure data and portable
now; the **poller/dispatcher** that turns key state into handler runs is
`FUN_1008_4e6e` and the message pump, still open (Q2).

## 5. Builtin 137 — input-device select / attach

`stream_builtins.csv:49`: `1008:1a3a`, wraps `0x5A6E`; two 0x200-byte player
device slots at `DS:0x44BA (+slot*0x200)`, type byte `+0x1FB` (1/2/3),
status `+0x1FF`; type dispatch `0x4EE6` joystick capture / `0x61BE` key state
/ `0x85DE` rect; `FUN_1008_488e` releases a player binding
(`descriptor_bank.md:141-142`).

All **5** shipped sites are `(v13fe, 1)`:
`JUNGBUGD res0569`, `JUNGBURP res0567`, `JUNGHIPP res0568`,
`JUNGPINB res0569`, `JUNGSHOT res0567`, each at `+0x0000`:

```
137 v13fe 1 callfn(argc=2)
if (v13fe == 0) v000b = 1 else v000b = 2;   /* player count */
```

**DECODED (2026-12-04): the script order is `(player, mode)`; the helper's
parameter order is `(mode, player)`.** The wrapper is `FUN_1008_0c52` case
0x89: with the stack pointer `sp`, it calls
`FUN_1008_488e(word[sp-1], word[sp-2])`. Script arguments are pushed
left-to-right (first pop = last argument, cf. collide.md §2), so
`word[sp-1]` is `args[1]` (the mode) and `word[sp-2]` is `args[0]` (the
player). Hence the helper signature `FUN_1008_488e(mode, player)`, and the
shipped `137 v13fe 1` is `args[0] = player = v13fe`, `args[1] = mode = 1`.
`FUN_1008_488e` sets the type->player byte `DS:0x48CA[type+1]` from the
device slot's `+0x1FF` byte, and with mode != 0 first unbinds the *other*
player when that slot has a non-zero type and the map agrees, then binds the
requested player by dispatching on the device type byte at slot `+0x1FB`:
type 1 -> `FUN_1008_3d06`, type 2 -> `FUN_1008_4fde(1, type-1)`, type 5 ->
`FUN_1008_73fe`.

> An earlier revision of this block (and the parent's mid-flight correction
> to the 107/137 port) stated the reversed reading; the implementation's
> `(player, mode)` is the correct one, confirmed by the worker's independent
> headless-Ghidra pass over the same case.
The device *type* is not passed by the script — it comes from the WIN.INI
profile (`InputMethod1` / `InputMethod2` names are in every container's name
table, PROJECT.md / `parse7l info`). 137 stores that into
`device[slot].type (+0x1FB)` and the current state into `+0x1FF`.

Minimal port (script order `(player, mode)`):
```c
typedef struct { uint8_t type; uint8_t status; } jg_input_device;
jg_input_device input[2];

case 137:
    if (argc < 2) return 0;
    uint16_t player = (uint16_t)args[0];
    uint8_t  mode   = (uint8_t)args[1];   /* 1 = attach/init, 0 = release */
    if (player > 1) return 0;
    if (mode != 0) { input[player].status = 1; /* type from the profile */ }
    else           { input[player].status = 0; }   /* 0x488e release */
    return 0;
```
The actual capture (`joySetCapture`) and polling (`joyGetPos`/GetKeyState)
belong in the reader (§2), behind `jg_runtime_ops` so the runtime stays
platform-free. The shipped minigames only care that the player is attached;
until a joystick backend exists, type = keyboard is a safe default.

Q5 mostly answered: the script order is `(player, mode)` (helper order
`(mode, player)`) per the decompile above; the per-type binding dispatch is
decoded (3D06/4FDE/73FE). Still open: where the device type (`+0x1FB`) is
initialised (the profile `InputMethod1/2` path) and the exact return value
(the shipped sites discard it).

## 6. Builtin 120 (S_076 window/dialog) — bounded analysis

`stream_builtins.csv:32`: `1008:155a`, wraps JUNGS01 `S_076`
(USER.127/221/33/74/78 heavy). Only **5** shipped sites:

- `JUNGBUGD res0994 +0x0135` and `+0x0148`: `120 0 8` (twice, when a player
  has just lost / at the message branch);
- `JUNGBUGD res1022 +0x0137`, `+0x014a`: `120 0 8`;
- `JUNGPINB res0607 +0x004c`: `120 2 0` (when `v0758 == 4`, immediately
  followed by a script call and ESC/space rebinding).

**Implemented 2026-12-07 as an explicit no-op with a 0-based return**
(`runtime.c` `case 120`, `test_builtin_120`). The wrapper's calling convention
is now read off the image rather than inferred: flat `0x273a` pops the two
script words, pushes the module hwnd `DS:0x0E1E` and then them, and returns the
callee's AX; `S_076` ends `lret 6` (three args, far) and never assigns AX, so
the result is undefined and all five sites discard it (census:
`tools/builtin_usage.py --sites 120` = JUNGBUGD res0994/res1022 `120 0 8`,
JUNGPINB res0607 `120 2 0`, argc 2 each). The engine has no window or DC and
composites whole frames every tick, so the scroll has no observable effect; the
sprite-object fields it rewrites (`+0x862..+0x868`) are not modelled. Do not
turn it into a message box.

**Decoded 2026-12-04 (JUNGS01 seg1 0x6df8, headless Ghidra).** `S_076` is a
window scroll, not a dialog: it takes `(dx, dy, object/context)`, stores the
context in the module global, `GETCLIENTRECT`s, computes the exposed strips
from the object's `+0x862..0x868` rect fields, `COPYRECT`s them around
`INFLATERECT` when needed, then calls `SCROLLDC` three times (the second
with `-2*dx/-2*dy`), `VALIDATERECT`s the client rect and draws the exposed
borders through `S_028` for each axis. Port decision unchanged: **leave the
0-based return stub** -- a faithful port needs the window/scroll primitives
(`SCROLLDC`/`VALIDATERECT`/`S_028`) and is only used by the Bug Drop
player-out and Pinball milestone presentation. The body is recorded here so
the milestone work can resume without re-decoding. Do not guess a message
box.

## 7. Relationship to behaviour kind 21 (animation timeline)

`findings/sprite_object_struct.md:324` and `descriptor_bank.md:367-371`:
type-13 behaviour **kind 21** (`0x43BE`) copies the behaviour array into
`ctx+0xA84` and invokes the module callback `ctx+0x0C` with
`(ctx+0xA84, obj+0x3C)` — a message/emit, not an animation. The engine
currently skips it (`scene.c` animate loop: kinds 13/14/15/16/18/21 are
`continue`), so it is inert.

The menu timeline binds it in **res556**:
`91 579 21 559 v13fe` (builtin 91, object 579, type 21, stored script 559,
stored argument = the step). When kind 21 ticks it must **post an event to
script 559 with the step argument** — i.e. the same `ea92` queue/drain as
tag 0x1E. Then res559's `switch (v0024)` emits tag-0x18 pose swaps.

Implementation:
- `store_bparams` (`runtime.c:842-850`) already stores `args[2..]` in
  `bparam[]` for type 21; extend the animate loop's kind-21 branch to, when
  due, call `jg_runtime_post_event(rt, bparam[0], bparam[1], 0)`.
- **Caveat / Ghidra Q7:** `store_bparams` subtracts `0x7531` for fn 91
  (absolute mode), which would turn stored script handle `559` into a
  negative number. That looks wrong for kind 21's script handle. Verify
  whether type 21 stores a handle (fn 91 should not subtract for these
  params) or a uid before wiring it.

---

## 8. Step-by-step port plan

1. **Event-table struct fidelity** (`runtime.h:223`, `runtime.c:47`):
   keep `slot[4]` + `flag`; add `idx==0` broadcast and the missing
   `printf`-style unit coverage. No ABI break.
2. **General event queue** (`runtime.c:22-30`, `:918-1001`):
   rename/generalise `jg_cursor_event` → `jg_script_event`, keep one 40-record
   queue, add `jg_runtime_post_event`, expose `jg_runtime_event_dispatch`.
   Keep `jg_runtime_cursor_dispatch` as a thin wrapper or fold it in.
3. **Tag 0x1E executor case** (`runtime.c` next to `tag == 0x0C`):
   parse `{target, arg1, arg2}`, resolve through the var store, post.
   Add the 0x1E record to the size dispatch implicitly (size 8 is already in
   `parse7l`'s `RECORD_SIZES`; `jg_record_size_raw` must cover it).
4. **Drain in `jg_scene_tick`** (`scene.c:392-402`): replace the cursor-only
   drain with the general drain (before timer polling, preserving the
   original 0x0085 ordering).
5. **Builtin 107** (`runtime.c` builtin switch): add chord table + case 107.
6. **Builtin 137** (`runtime.c`): add player-device table + case 137;
   expose a getter for the reader.
7. **Polling reader** (`runtime.c` new `jg_runtime_poll_input` +
   `scene.c`/`platform.h`/`sdl3.c`/`main.c`): mouse-button event kind,
   hot-spot hit test, slot 2 dispatch; joystick slot 3 behind the device
   type; keep the existing keyboard event path as the state feed.
8. **Kind 21** (`scene.c` animate loop): emit via `jg_runtime_post_event`
   once Q7 is resolved.
9. **Builtin 120**: keep the stub; add a comment naming the 5 sites and the
   divergence.

Do not touch `TODO.md`/other findings from this task; the entries above are
the intended follow-up.

## 9. Tests

Runtime unit (`engine/tests/test_runtime.c`, next to `test_timers_events`
at :988):
- `test_event_slots`: each selector pattern (bytes 6/7/10) maps to slots
  0/1/2/3; flag bytes 8/9 set `flag`; `idx==0` writes all entries;
  `value==0` clears a slot.
- `test_tag1e_queue`: synthetic type-14 buffer
  `1e <target> <a1> <a2>`; runtime with a recording `ops.call_script`;
  assert one event queued, no immediate call; drain calls the target with
  args (a1, a2) and sets uids 0x13FE/0x13FF; a second post during the drain
  is appended and drained in the same pass; 41st post drops (document the
  original fatal 0x70 divergence).
- `test_builtin_107`: call `env->call_builtin(107, {slot, field, vk})` for
  all six fields and both slots; assert the chord words in the documented
  offsets; unknown field/slot is a no-op.
- `test_builtin_137`: attach player 0 and 1, verify device status; detach.

Scene/corpus (`engine/tests/test_scene.c`):
- extend `test_dispatch` (:899) with a mouse-slot case: creat a synthetic
  scene script? If corpus has no mouse binding, drive `jg_runtime_set_event`
  directly on the loaded runtime to bind `events[1].slot[2]`, then call
  `jg_scene_dispatch_mouse_button` over a menu object and assert the handler
  ran and `jg_scene_hit_object` returned the expected object.
- `test_tag1e_corpus`: execute JUNGHIPP res7053 (or JUNGMAIN res547 when its
  `v0023==v0024` guard is satisfied) and assert the queue gained a record
  targeting res4934/res547 with the expected arguments; drain and assert
  res4934's `v1402 == 3` (and that res4933 ran).
- `test_events_slot3_pause`: execute BUGD res56 and verify ESC/SPACE bind and
  unbind on slot 3 (val 0 ↔ 0x8B07), which pins the D-selector mapping.

Harness: `jg_dump_frame` currently has `--mouse` only; add `--mouse-button
N@x,y` once the platform event exists, so P4 frame comparisons can drive
menu clicks.

## 10. Dependency note — animation timeline (P4)

The menu animation timeline (`findings/scene_viewport.md:165-200`,
`TODO.md:652-660`) is **event-driven** and is blocked on exactly this work:

1. **tag 0x1E queue + drain** (this spec §3) — res547's self-post and res559's
   post to global 0x0021 are the scheduler's step mechanism;
2. **kind 21 host callback** (§7) — res556 → script 559 with the step;
3. **the starter** — what first reaches res551/res15/res16 is still unknown
   (candidates: the res16 global 0x14E6 registration, the tag-0x4E scene link
   in res32, the EXE message pump). This spec does **not** solve item 3.

Without (1) the scheduler loop dies after one step; without (2) the step
scripts never run. The current engine trace (`26 script calls, all from
run_main`) should become many tick-loop calls once both land — that is the
acceptance signal for P4.

---

## 11. Risks / known divergences

- The exact selector→slot and entry layout are engine conventions, not
  decompiled fact (Q1). If the original uses modifiers/players instead of
  keyboard/mouse/joystick, the stored slots are still correct (all 4 are
  kept) but the dispatch source assignment would need a one-line change.
- Mouse-button slot index space: `{1,2,4}` is inferred from VK_LBUTTON etc.
  and from JUNGMAIN res49/50's bit tests; no tag-0x0C record in the corpus
  binds them, so this path is exercised only by the new tests/harness.
- `idx==0` broadcast and the flag bytes are dead in shipped content; porting
  them is fidelity, not a visible fix.
- Tag 0x1E has many targets whose uid resolves out of range (e.g. the
  `0x0007` record in every res0016). The original likely ignores or errors;
  the port should silently drop so a bad scheduler record cannot crash a
  frame.
- Builtin 120 stays a stub; the two BUGD call sites run when a player is
  eliminated and may be visible as a missing message.
- Chord consumer (0x4FDE) unproven, so action keys are written but not yet
  consumed by the reader until Q3.

---

## 12. Ghidra questions

1. **Tag 0x0C handler `1008:3BA4`**: decompile to get the exact 11-byte entry
   layout, the meaning of the 5 selector bytes and the flag byte, `idx==0`
   ("all") semantics, the selector→slot priority, and what arguments (if
   any) are passed to the handler script.
2. **`0x4ADB` polling reader** (candidate `FUN_1008_4FDE` at `1008:4FDE`):
   confirm it reads `DS:0x40BA..0x44BA` + the event table, the edge-detect
   and slot precedence, how mouse buttons 1/2/4 and joystick buttons are
   indexed, and whether dispatch goes through `cfe2`/`c418` with the object
   handle parked in 0x13FE/0x13FF (hot-spot routing).
3. **`FUN_1008_5066` / helper `0x6246` and `FUN_1008_4FDE`**: confirm the
   107 field→offset table and whether `4FDE` consumes the 12-byte chord
   records to populate the event table (or only the key-state table), and
   how many chord slots exist.
4. **Executor case 0x1E** (the code that calls `FUN_1008_ea92`): confirm the
   argument order `(resolve(+4), resolve(+6), resolve(+2)-0x7531)` and the
   target/out-of-range guard, plus the 0x12-byte queue record layout.
5. **Builtin 137 `1008:1A3A` + `1008:5A6E` + `FUN_1008_488E`**: argument
   meaning (player, attach vs device type), where the device type comes from
   (WIN.INI `InputMethod%d`?), the `+0x1FB/+0x1FF` fields, the return value,
   and how the `0x4EE6/0x61BE/0x85DE` drivers poll.
6. **Builtin 120 `1008:155A` + JUNGS01 `S_076` (ordinal 77)**: identify the
   USER calls, so `120(0,8)` and `120(2,0)` can be classified or explicitly
   deferred.
7. **Type-21 behaviour**: how builtin 90/91 store the script handle and
   argument for kind 21 (the current `store_bparams` subtracts 0x7531 for
   fn 91, which may turn script handle 559 negative), and what `ctx+0x0C`
   does with `(ctx+0xA84, obj+0x3C)`.
8. **Table size**: `DS:0x4ADB + 256*11 = 0x55DB` overlaps the tag-4
   collision-group table at `DS:0x55D9`; confirm the event table stride/count
   (or that 0x55D9 is unrelated) before relying on the 11-byte entry.


---

## 13. Ghidra answers (resolved 2026-12-03, JUNGLE.EXE)

Q1, Q3 (reader side), Q4 and Q8 are now decoded; Q2's dispatch target remains.

### 13.1 Tag 0x0C handler = `FUN_1008_29c4`

Entry layout confirmed by the code that writes it (offsets from `DS:0x4ADB`):

```
+0  u16  slot 0        +6  u16  slot 3
+2  u16  slot 1        +8  u8   flag
+4  u16  slot 2        +9  u8   unused
                       +10 u8   unused
stride 0x0B, 256 entries, table ends at 0x55DB
```

Selector behaviour (record bytes +6..+10 = `sel[0..4]` after the tag/idx/value):

- `rec[8] != 0` → `flag = 0` (no slot write)
- `rec[9] != 0` → `flag = 1` (no slot write)
- otherwise write `value` to the slot chosen by: `rec[6]` → slot 2;
  `rec[7]` → slot 1; `rec[10]` → slot 3; default slot 0 — then `flag = 0`.

So the engine's `jg_runtime_set_event` mapping is exact. One divergence:
`idx == 0` in the original **applies the same write to all 256 entries**
(loop `0x4AE3` step 0x0B up to `0x55E3`); the engine writes slot 0 only.
No shipped record uses `idx == 0`, so the divergence is dead (documented).

**Q8 resolved:** the collision-group globals the tag-4 handler uses
(`DAT_1020_55D9` far pointer, `0x55DD` count, see `FUN_1008_27e0`) alias
bytes +9/+10 of the last event entry. Both writers agree to ignore them:
`FUN_1008_29c4` never touches +9/+10, so there is no conflict. The
11-byte/256-entry layout is correct.

### 13.2 Tag 0x1E poster = `FUN_1008_ea92`, queue at `DS:0x5771`

Confirmed widths from the assembly (16-bit stores, `RET 6`):

```
DS:0x40B2  u16 count (max 40 = 0x28; overflow -> fatal 0x70)
entry n = 0x5771 + n*0x12 (18 bytes)
+2  u16  handler uid      (stored as resolve(rec+2) - 0x7531)
+4  u8   frame_size       (0 for tag-0x1E posts)
+5  u8   argc             (0..2: count of non-zero args)
+6  u16  arg0             (resolve(rec+4) handle)
+8  u16  arg1             (resolve(rec+6) handle)
```

Executor case 0x1E calls
`FUN_1008_ea92(resolve(+6), resolve(+4), resolve(+2) - 0x7531)` — i.e. the
script word at +2 is the handler, +4 and +6 the two arguments. The queue is
drained once per iteration by **`FUN_1008_35de`**, which calls
`FUN_1008_c63e(entry, ss)` for every entry then clears the count.

`FUN_1008_c63e` is the "run script with args" path: it resolves the handler
uid at +2 to a handle, copies the `argc` word args into the callee's local
frame (descending from `DS:0x10AC`, i.e. uids 0x13FE+k), lowers `0x10AC` by
`frame_size*2`, calls `FUN_1008_cfe2(handle + 0x8ACF)` (the uid form) and
restores the frame. That is exactly the enter/leave delivery documented for
builtin 111, and it is the mechanism the animation scheduler needs.

### 13.3 Builtin 107 = `FUN_1008_5066` (chord table at `DS:0x3C+slot*12`)

Signature `(value, position, slot)` with per-position offsets inside the
12-byte action record (6 x u16 VK codes):

| position | offset |
|---|---|
| 3 | +0 |
| 5 | +2 |
| 7 | +4 |
| 6 | +6 |
| 1 | +8 |
| 2 | +10 |

Position 4 is unused. `FUN_1008_4fde(handler, action)` is the **binding
pass**, not the poller: it clears matching entries of the 256 x 4-byte key
table at `DS:0x40BA` (`{u8 key, u8 handler, u8 flag, u8 pad}`), then expands
the action's six VK codes into `key*4` entries and calls `FUN_1008_4e6e(vk)`
when `GETKEYSTATE(vk)` is down. The per-frame poller that turns key state
into dispatches (Q2) is still unidentified; `FUN_1008_4e6e` is the next
candidate to decompile.

### 13.4 Still open

- Q2: the actual poller/dispatcher (`FUN_1008_4e6e` + the message pump) and
  the edge-detect/precedence rules.
- Q5/Q6/Q7: builtin 137/120 internals and the type-21 `ctx+0x0C` callback.
