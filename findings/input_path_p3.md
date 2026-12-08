# P3 input path — poller / mouse-button half: port plan

Scope: the `DS:0x40BA` key-action layer (`4fde` bind, `4e6e` key-down, `1008:4efc` key-up, `1008:4fae` settle), the pump `FUN_1008_0000`, and how mouse buttons reach it.
**Address convention.** Flat `objdump -D -b binary -m i8086` of JUNGLE.EXE. `1008:xxxx (flat 0xNNNN)` with **flat = 1008 + 0x11e0**; bare `0xNNNN` values below are flat objdump offsets. objdump's *near* targets are flat: `0x604e`=1008:4e6e, `0x51c4`=**1008:3fe4**, `0xef86`=1008:dda6, `0xf09e`=1008:debe, `0x4ee6`=1008:3d06, `0x85de`=1008:73fe, `0x4fae`=1008:3dce. Calibration: 1008:488e calls flat 0x784a/0x7a46/0x6bb2 = 1008:666a/6866/59d2, exactly the bank/type-1 entries in `descriptor_bank.md`. `lcall $0x0,$0xNNNN` = import thunk (names = inference); `lcall $0xffff,$0xNNNN` = same-segment, offset already 1008-relative.

## 1. Function map (call order + arguments)

### 1.1 `FUN_1008_0000` (flat 0x11e0..0x1275) — message pump + per-iteration passes. Only caller found: 1008:0096 at flat 0x12b8.
- 1008:0006 `lcall 0:0xffff(ss:&msg,0,0,0,1)` → **PeekMessage(&msg,0,0,0,PM_REMOVE)** *(inferred: arity + PM_REMOVE=1)*; msg = 0x12-byte local `[bp-0x12]`.
- 1008:0017 `if (ax==0) goto 1008:0037`.
- 1008:001d `if (word[bp-0x10]==0x12)` (msg+2) → **WM_QUIT** → 1008:008e returns `word[bp-0x0E]` (msg+4 wParam).
- 1008:0023 `lcall 0:0xffff(ss:&msg)` → **TranslateMessage** *(inferred)*.
- 1008:0032 `lcall 0:0xffff(ss:&msg)` → **DispatchMessage** *(inferred — the WndProc, hence all input, runs here)*.
- 1008:0037 `if (DS:0x5A62 == 0) goto 1008:0006` (no frame work this iteration).
- 1008:003e `if (DS:0x5A5D != 0) goto 1008:0006` — **global disable**, the same flag 4e6e/4efc test.
- 1008:0045 `lcall 0:0xffff(word DS:0x0E1E)` — 1 arg = window handle global (**UpdateWindow**, inferred).
- 1008:0055 `if (DS:0x1500) lcall 0x64:0xdf36` (timer table A, array DS:0x55F1).
- 1008:0061 `if (DS:0x1502) lcall 0x70:0xdfca` (timer table B, DS:0x5709).
- 1008:006c `if (DS:0x55E9) lcall 0x7c:0x347e` (list pass).
- 1008:0078 `if (DS:0x405A) lcall 0x88:0x7ebe` (list pass).
- 1008:007e `if (DS:0x40B2) lcall 0xFFFF:0x35de` — **event-queue drain** (count DS:0x40B2, records DS:0x5771) → back to PeekMessage.

Segment words 0x64/0x70/0x7C/0x88 are unrelocated NE numbers: four cross-segment passes, unresolved (Q5). **Nothing in the pump reads `DS:0x40BA` — there is no per-frame key poll.** Input enters via `DispatchMessage` → WndProc → 4e6e/4efc.

### 1.2 `FUN_1008_0096` (flat 0x1276) — pump wrapper
`DS:0x0E00 = arg3` (1008:00a3); if `arg2 != 0` one 1-arg import call is tried (1008:00ac); `lcall 0xFFFF:0x071c(arg1,arg2,arg3)`; `call 1008:0000`; `lcall 0xFFFF:0x019b(result)`; returns 0. *(A "run a phase loop" helper; 1008:071c / 1008:019b not dumped — Q6.)*

### 1.3 `FUN_1008_4fde` (flat 0x61be..0x6243) — binding pass, `ret 4`; args `[bp+4]`=handler (`cmpb $0,0x4(bp)`: low byte only), `[bp+6]`=action (byte).
1. Unbind sweep (flat 0x61c6-0x6202 = 1008:4fe6-0x5022): `for (si=0x40BA; si<0x44BA; si+=4) if (e.action==(u8)action) { e.latch=0; e.state=0; }` — byte0 kept, byte3 never touched.
2. `if (handler==0) return;` (flat 0x61e4) — the pure-release entry 488e uses.
3. `DS:0x48D1[action]=0` (flat 0x61ef) — per-action held-mask reset.
4. Chord expansion (flat 0x61f3-0x623c): `si = 0x3C + action*12` (`*3` then `<<2`, flat 0x61f5-0x61ff), `di=6`; for each of six `{vk,state}` byte pairs at `+0,+2,+4,+6,+8,+10`: `vk=(u8)*si`, `bx=vk*4`, write `DS:0x40BA[bx]={(u8)action,(u8)handler,(u8)*(si+1)}` (flat 0x6211/0x621b/0x6222), then `if (GetKeyState(vk)<0) FUN_1008_4e6e(vk)` (import `lcall 0:0x3011` 0x6229, `or ax,ax/jge` 0x622e, `call 1008:4e6e` 0x6235); `si+=2`. Order = record order = script field order 3,5,7,6,1,2.

### 1.4 `FUN_1008_4e6e` (flat 0x604e..0x60d9) — key-**down**, `ret 2`, arg = key
`(1)` `if (DS:0x5A5D) return 1`; `(2)` `if (arg>0x100) return 1` (unsigned `ja` at 0x6067, so 0x100 is accepted — §2.4); `(3)` `si=0x40BA+arg*4`; `(4)` `if (e.latch==0) return 1` (0x6074); `(5)` `e.latch=0` — **consume** (0x607a); `(6)` `state=e.state; action=e.action` (0x607e-0x6086).
`(7)` if `state ∈ {0x10,0x20,0x40,0x80}` (0x6089-0x609d): `bit=state>>4`; `DS:0x48D1[action] |= bit` (0x60ab); `FUN_1008_dda6(action)` (0x60b2); `state = DS:0x54[DS:0x48D1[action]]` (0x60bb); `if (state==0x88) return 0` (0x60c2). `(8)` `FUN_1008_3fe4(action+1, state)` (0x60c6-0x60d0); return 0.

### 1.5 `1008:4efc` (flat 0x60dc..0x618b) — key-**up**, `ret 2`
`if (e.state==0) return 1` (0x6102); `e.latch=1` — **re-arm** (0x6108); modifier path `DS:0x48D1[action] &= ~(state>>4)` (0x6143) and **if other bits remain** → `FUN_1008_debe(far 0000:3dce, dx:ax=0x000000C8, action)` (0x6149-0x6159: push arg, 200, callback, `call 0xf09e`) — a 200-unit settle timer *(0xC8 evidenced; ms inferred)*; then dda6 + the same `DS:0x54[mask]/0x88/3fe4(action+1,state)` tail (0x615e-0x6182). Non-modifier states dispatch **`~state`** (0x612d `notb -0x2(%bp)`).

### 1.6 `1008:4fae` (flat 0x618e..0x61bb) — settle callback, `ret 2`: `state=DS:0x54[DS:0x48D1[action]]`; `if (state!=0x88) FUN_1008_3fe4(action+1,state)` (0x619c-0x61b5). No latch bookkeeping.

### 1.7 `FUN_1008_488e` (flat 0x5a6e..0x5b10+) — device attach/release, `ret 4`; args `[bp+4]`=**mode**, `[bp+6]`=**player** — confirms "script order (player,mode), helper order (mode,player)": the 1008:1a3a wrapper (flat 0x2c1a) reads DS:0x40AC/DS:0x070E and pushes `args[0]` then `args[1]`.
`si=0x44BA+player*0x200`; `sb=slot[+0x1FF]`; `DS:0x48CB[sb]=(u8)player` (0x5a8d); `if (mode==0) return` (release only, 0x5a95); `other=(player-0xFF)&1`, return unless `other[+0x1FF]!=0` and `DS:0x48CB[other[+0x1FF]]==other` (0x5a97-0x5abf); dispatch on the *other* slot's kind `+0x1FB` (0x5ac1-0x5ad1): 1→`FUN_1008_3d06(0, sb-3)`, 2→`FUN_1008_4fde(0, sb-1)` (**unbind the other player's action**), 5→`FUN_1008_73fe(0, sb-5)`, else ignored; tail `return (saved_own_state==5)`.
→ **action id = `slot[+0x1FF] - 1`**, i.e. the builtin-107 chord slot (0/1 ↔ +0x1FF = 1/2). Direct evidence; this ties 107 and 137 together.

## 2. Data layout

**2.1 Key-action table `DS:0x40BA`, stride 4, 256 entries, ends `0x44B9`.** `+0 u8 action` (chord slot / action id, 0/1 shipped), `+1 u8 latch` (1 = armed), `+2 u8 state` (per-VK code from the chord pair: 0x10/0x20/0x40/0x80 or a plain code), `+3` never written or read by 4fde/4e6e/4efc (pad or foreign). Index = VK (0..0xFE). BSS-zero; bound iff `latch != 0`.

**2.2 Chord record `DS:0x3C + slot*12` = six `{u8 vk, u8 state}` pairs.** Builtin 107 (`FUN_1008_5066`, flat 0x6246) switches on the *position* byte (chain 0x624e-0x6261) and stores **one byte**: 1→+0x08, 2→+0x0A, 3→+0x00, 5→+0x02, 6→+0x06, 7→+0x04 (stores 0x627a/0x6296/0x62b2/0x62ce/0x62ea/0x6306); position 4 and everything else fall to 0x630a. The field→offset table in the existing findings is **confirmed byte-for-byte**, but 107 writes only the **vk** byte; each pair's **state** byte is written by other code (Q3). Slot = byte `[bp+8]`, `slot*12` on an 8-bit register.

**Ported 2026-12-07** (`runtime.c` case 137 + `jg_runtime_input_set_device`).
Two details the body settles that the earlier note had loose:

- 488e's own dispatch tail (flat `0x5b13`) runs for **both** modes: a mode-0 call
  still writes the owner map *and* re-binds the own action through its kind's
  binder. "Mode 0 = release only" refers to skipping the other player's unbind,
  not to skipping the own bind.
- The kind byte `+0x1FB` is the binder selector and the *keyboard is 2*, not 1
  (kind 1 → `3d06`, 2 → `4fde`, 5 → `73fe`); the engine's earlier keyboard stub
  wrote 1, which is the joystick binder. The engine now uses
  `JG_INPUT_KIND_KEYBOARD = 2` and keeps 1/5 as stubs. `488e` never writes
  `+0x1FB`; the engine's attach still records the keyboard kind because it has
  no device-open path (builtin 120's `S_076` window), and it dispatches on the
  kind the slot had on entry.
- Shipped sites are all `137 v13fe 1` with `+0x1FF` still 0 (nothing opens a
  device yet), so the port writes owner map slot 0 and binds action 0xFF, which
  names no chord: the corpus counts are unchanged. Tests:
  `test_builtin_137_semantics` (owner write on both modes, other-player unbind,
  the owner-byte guard, own bind on release, joystick stubs on both sides).

**2.3 Masks / tables / globals.** `DS:0x48D1[action]` = held-modifier mask (bits 1/2/4/8), cleared by 4fde (flat 0x61ef), OR'ed by 4e6e (flat 0x60ab), AND-cleared by 4efc (flat 0x6143). `DS:0x54[mask]` = 16-entry byte table mask→code, `0x88` = "no dispatch" (data, not in this dump — Q4). `DS:0x48CB[state_byte]` = 256-byte device-owner map `+0x1FF → player` (flat 0x5a8d = 1008:48ad; `stream_builtins.csv`'s `0x48CA` is off by one). `DS:0x5A5D` = input **and** frame-logic disable; `DS:0x5A62` = "do frame work".

**2.4 What clears what, when**

| operation | effect |
|---|---|
| `4fde(handler≠0, action)` | sweep `.action==action` → `.latch=.state=0`; `48D1[action]=0`; six pairs rewritten `{action, handler, pair.state}`; immediate `4e6e(vk)` per held key |
| `4fde(0, action)` | sweep only |
| `4e6e(vk)` | `.latch=0` (consume), mask OR, dispatch |
| `4efc(vk)` | `.latch=1` (re-arm), mask AND-clear, optional settle, dispatch |
| `4fae(action)` | none; re-reads `DS:0x54[mask]`, dispatches |
| `488e` | `device_owner[+0x1FF]=player`; `4fde(0, other+0x1FF-1)` for kind 2 |

Latent original bug (dead): key 0x100 passes the range check → `si=0x44BA`, the first device slot's first 4 bytes; Windows VKs stop at 0xFE.

## 3. Behaviour spec (enough to write C)

**Per frame.** No poller. Per pump iteration: PeekMessage/Translate/Dispatch (all input), then — only if `DS:0x5A62 != 0` and `DS:0x5A5D == 0` — window update, two timer-table passes, two list passes, and **last** the `DS:0x40B2` event drain (1008:007e). `main.c`'s `poll→audio→tick→animate→render` is a valid superset; only the event step matters here.

**What it reads.** Not INT 33h, not INT 9/BIOS `0x41A`. Two Windows sources: (a) **GetKeyState** (name inferred) — import `lcall 0:0x3011` at flat 0x6229 with the VK, then `or ax,ax/jge` (0x622e) = "negative = down", used **only at bind time** to catch held keys (`GetAsyncKeyState` fits the call shape equally; the builtin-47 convention says GetKeyState); (b) **the Windows message queue** (1008:0006/0x0032 → WndProc) — steady-state input is event-fed, 4e6e on key-down, 4efc on key-up. The WndProc is **not in this dump** (Q1).

**Edge vs level.** Level is sampled once per key per bind (4fde step 4); afterwards the table is a one-shot latch — a press dispatches at most once (latch cleared by 4e6e) and is re-armed only by a release (4efc). A release with no prior press still dispatches (no "was down" test beyond `.state != 0`: 0x6102/0x6108 vs 0x6074/0x607a), so releases are not deduped — matters if the engine synthesises focus-loss key-ups.

**Chord order / state combination.** Record order `+0→+10` (= field order 3,5,7,6,1,2); each entry is written *before* its `GetKeyState` test, so a repeated VK is overwritten and its immediate `4e6e` returns 1 (latch already consumed). Mask `|= bit` on down, `&= ~bit` on up, `code = DS:0x54[mask]`, `0x88` suppresses. `FUN_1008_dda6(action)` runs between mask update and lookup (call sites 1008:4ed2 and 1008:4f81 = flat 0x60b2 / 0x6161; purpose unknown, Q2). Sink = `FUN_1008_3fe4(action+1, code)` (1008:3fe4, not dumped, Q2).

**Mouse buttons.** No mouse-button slot exists in this layer: `DS:0x40BA` is VK-keyed, nothing here writes 1/2/4, and **no dumped code reads the `DS:0x4ADB` tag-0x0C table**. (a) *Proven*: scripts read buttons as VK codes through builtin 47 (`GetKeyState`), so `VK_LBUTTON=1/RBUTTON=2/MBUTTON=4` must reach `jg_runtime_set_key` for `iskeydown(1/2/4)`. (b) *Inferred*: the WndProc maps `WM_*BUTTONDOWN/UP` to VK 1/2/4 and calls 4e6e/4efc, which would let a `107` chord bind a button to an action — unproven (Q1). There is **no** synthetic button index; the "joystick buttons 1..4" guess in `input_path.md` §2.2 is unsupported (the range check is VK-shaped).

## 4. Port plan and open questions

Existing surface: `rt->keys[256]` + `jg_runtime_set_key`/`_key_down` (47), `rt->chord[2][6]` + `jg_runtime_chord_word` (107), `rt->input_device[2]` (137), `rt->events[256]` + `jg_scene_dispatch_key`, `jg_runtime_ops`. **Missing:** key-action table, latch, held mask, code table, dispatcher hook, owner map.

1. State: `struct { uint8_t action, latch, state; } keyact[256]` (byte3 dropped, documented), `uint8_t action_mask[256]` (48D1), `mask_code[16]` (0x54), `device_owner[256]` (48CB), `chord_state[2][6]` (the pairs' odd bytes).
2. `jg_runtime_input_bind(rt, u8 handler, u8 action)` = 4fde (sweep, mask reset, six-pair expansion, held-key hook). Keep 107 writing only VK bytes; add `jg_runtime_chord_state_set()`.
3. `jg_runtime_input_key_down/up(rt, u16 vk)` = 4e6e / 1008:4efc, returning the original 1/0, plus two `jg_runtime_ops` hooks for the unresolved bodies: `input_mask_normalise(ctx, action)` (dda6) and `input_dispatch(ctx, action_plus_1, code)` (3fe4). Defaults: no-op / record-only — do not guess.
4. Level seed: `bool (*key_is_down)(ctx, u16 vk)` in `jg_runtime_ops`, default `jg_runtime_key_down`, so 4fde stays platform-free.
5. Settle timer: `{u8 action; bool live; u32 deadline;} input_settle[8]` serviced in `jg_scene_tick` before timers (the script timer table carries handles only); document the ms assumption.
6. ~~Fix `case 137` to real 488e semantics~~ **ported 2026-12-07** (below), so player
   switches no longer leave stale bindings.
7. Platform (`platform.h`, `sdl3.c`, `main.c`): KEYDOWN/KEYUP → `jg_runtime_set_key` + `jg_scene_dispatch_key` (existing) **and** `jg_runtime_input_key_down/up`. MOUSEBUTTONDOWN/UP → map SDL left/right/middle to VK 1/2/4 and feed `jg_runtime_set_key` (proven) plus the action handlers (inferred; gate/comment, Q1).
8. Focus loss (existing `jg_scene_focus`): synthesise key-up + `set_key(false)` for every held VK so latches re-arm and nothing sticks.
9. Do **not** port the `DS:0x4ADB` 4-slot model for mouse buttons; leave slots 2/3 stored-but-undispatched and record the contradiction (§5).
10. Tests (`engine/tests/test_runtime.c`): bind/unbind sweep incl. the stale `.action` entry; expansion order + duplicate-VK overwrite; latch consume/re-arm and the double-`4e6e` no-op; mask OR/AND + `0x88` suppression via a table override; 488e other-player unbind and the 0x48CB guard; key 0x100 (engine rejects, original writes 0x44BA — documented divergence).

**Open questions for Ghidra MCP**
- **Q1 (blocks the mouse half):** find the WndProc; which cases for `WM_KEYDOWN 0x100 / KEYUP 0x101 / LBUTTONDOWN 0x201 / LBUTTONUP 0x202 / RBUTTON / MBUTTON`, do they call 4e6e/4efc, with which key value; and who writes `DS:0x5A5D` / `DS:0x5A62`.
- **Q2:** bodies of `FUN_1008_3fe4(action+1, code)` and `FUN_1008_dda6(action)`.
- **Q3:** who writes chord state bytes `DS:0x3C+1,+3,+5,+7,+9,+11`, and with what values.
- **Q4:** contents/size of `DS:0x54` and `DS:0x48D1`; the `0x88` sentinel; the `~state` inversion on key-up for non-modifier states.
- **Q5:** the four cross-segment pump passes (`0x64:0xdf36`, `0x70:0xdfca`, `0x7c:0x347e`, `0x88:0x7ebe`) — do any read input or `DS:0x4ADB`?
- **Q6:** `1008:071c`, `1008:019b`, import `0:0x3011` (GetKeyState vs GetAsyncKeyState), the four `0:0xffff` calls in 1008:0000, `0:0x08e6`.
- **Q7:** who reads the tag-0x0C table `DS:0x4ADB`, and can a mouse/joystick source ever land in slots 2/3?
- **Q8:** `FUN_1008_3d06` (kind 1) / `FUN_1008_73fe` (kind 5) semantics; `FUN_1008_debe` timer units.

## 5. Contradictions and confidence

- `input_path.md` §2.1/§13.3 reads 4fde as registering keys for the `DS:0x4ADB` event table and §2 recommends slot0=down, slot1=up, slot2=mouse, slot3=joystick with a 4×256 edge-detecting poller. The disassembly shows entries `{action, latch, state}` derived from the **chord** table, action id = `slot[+0x1FF]-1`, dispatch to `1008:3fe4(action+1, code)`, and **no reader of `DS:0x4ADB` in this layer**. Do not build mouse dispatch on that model (Q7 may find another reader).
- `descriptor_bank.md`/`TODO.md` "4fde = binding pass, poller still unknown" is right in spirit, but the polarity is: 4fde = bind + level seed, **4e6e = consume on press**, `1008:4efc` = re-arm on release; no poller exists.
- `stream_builtins.csv` `DS:0x48CA` → actually `0x48CB` (flat 0x5a8d).
- Confidence: **high** (instructions) for table shape/stride/clear rules, the 107 field→offset map, latch polarity, mask OR/AND, the 200-unit timer + callback 1008:3dce, 137/488e argument order and unbind path, pump ordering, absence of a key poll. **Medium** for the pump import *names* (inferred from arity, `0x12`/`+4` MSG offsets, PM_REMOVE=1) and the settle timer's ms unit. **Low/unresolved:** 3fe4 sink, dda6, `DS:0x54` contents, chord state-byte writer, WndProc mouse mapping.

## 6. Q1 answered (2026-12-04, JUNGLE.EXE window proc `FUN_1008_f1c8`)

`FUN_1008_f1c8` dispatches on the message (`param_4`) as follows:

| message | handler | action-layer? |
|---|---|---|
| `0x100` WM_KEYDOWN | `FUN_1008_2f72(wParam)` | yes, if `DS:0x5A53 != 0` -> `4e6e(vk)` |
| `0x101` WM_KEYUP | `FUN_1008_304e(wParam)` | yes, if `DS:0x5A53 != 0` -> `4efc(vk)` |
| `0x200` WM_MOUSEMOVE | `FUN_1008_30ae` | no |
| `0x201` WM_LBUTTONDOWN / `0x204` WM_RBUTTONDOWN | `FUN_1008_2b04` | **no** |
| `0x202` WM_LBUTTONUP / `0x205` WM_RBUTTONUP | `FUN_1008_2d2a` | **no** |
| `0x102` WM_CHAR | `FUN_1008_dc3c` | no |

**Key path** (`2f72`/`304e`): after the optional action-layer call, and only
when `DS:0x5A5D == 0`, the key script is read from the tag-0x0C table
`DS:0x4ADB + vk*11` (vk < 0x100):

```
+0  key-down script     +2  Shift-down script (GetKeyState(VK_SHIFT) < 0)
+4  Ctrl-down script    +6  key-up script       +8  disabled byte (skip all)
```

with `FUN_1008_2696(vk)` as an extra filter and `DS:0x14E4`/`0x14DE` gates.
ESC (`0x1b`) with `DS:0x5A66 != 0` calls `FUN_1010_0f0c(1)` (quit) instead.
So the engine's existing "SDL VK -> tag-0x0C table" path is the right model;
the two gates are scene-level flags (`0x5A53` written by `FUN_1008_c15a`,
`FUN_1008_454c` and the loader `FUN_1008_bd72`; `0x5A5D` by `FUN_1008_2776`,
the pause/ESC handler).

**Mouse buttons never enter the action layer.** `2b04` does SetCapture,
sets `DS:0x5A59` (left) / `0x5A61` (right), hit-tests through `S_029`/`S_022`
and then posts `FUN_1008_ea92(0, object_uid, click_script)` -- a click event
whose **target is the hit object's click-script handle** and whose arg 1 is
the object uid. The click script comes from the object record (`FUN_1008_666a`
result: byte `+0x11` flag, word `+6` script). `2d2a` releases capture, clears
the same flags, and runs the drag tail (`FUN_1008_26e2`/`FUN_1008_2628`).
Middle button (`0x207`/`0x208`) is not in the window proc's chain.

Port consequence: the "mouse-button slots" item is a phantom. Buttons need
(a) `jg_runtime_set_key(1/2/4)` (already done; proven reachable through
builtin 47 `GetKeyState`) and (b) a click event to the hit object's click
script, using the existing event queue. No chord binding for buttons.

### 6.1 The click path, decoded and ported (2026-12-07)

`FUN_1008_2b04` (flat `0x3ce4`) is the whole button-down handler; the flat
addresses below are `0x11e0` above the 1008-segment offset.

1. Gates: `DS:0x5A54`, `DS:0x5A44`, `DS:0x5A5D`, `DS:0x5A66`; then
   `DS:0x5A59 = 1` for `WM_LBUTTONDOWN` / `DS:0x5A61 = 1` for `WM_RBUTTONDOWN`
   (middle is not in the window proc). The point is the *message's* position
   transformed by `26e2`.
2. Hit test through the JUNGS01 imports at `0x23da` / `0x23f6` (S_029 sprite,
   S_022 owner id), then `resolve(owner)` -> `FUN_1008_666a` bank entry -> the
   type-15 **payload** (`les (bx),bx` loads `entry+0`/`entry+2`):

   ```
   payload+0x11 != 0  ->  script = payload+6               (never set: 0 of 1304
                                                           shipped type-15s)
   payload+0x0E != 0  ->  no script for this object
   else               ->  script = payload+0   (what tag 0x04 writes)
   ```

3. No script from the object -> scan the region table (see below) from the
   **last** entry backwards for the first enabled rect containing the point;
   the object uid is discarded (`xor di,di`), so that event's argument 0 is 0.
4. `ea92(target, slot0, slot1)` -- the caller pushes the script uid, the
   object uid and 0 in that order; `ea92` stores them at record `+2` (target),
   `+6` (uid 0x13FE) and `+8` (uid 0x13FF), which is the same parking the
   hover path uses.
5. `FUN_1008_2d2a` clears the capture flags and runs the drag tail (`26e2` /
   `2628`); no shipped script reads the drag state.

**The region table** (`DS:0x55D9` far pointer, `DS:0x55DD` count) is *not* the
tag-0x04 collision tuple that `input_path.md` §13 Q8 guessed at: it is a
12-byte array `{left, top, right, bottom, script, disabled, ...}` and tag 0x04
is its only writer (`FUN_1008_2dc0`, flat `0x3fa0`). The 18-byte record is
`{tag, uid_a, uid_b, w0, w1, w2, w3, f0, f1, f2, pad}`:

| branch | effect |
|---|---|
| `f0 != 0` | control: `f1` -> disable every region and object (`0x3788(1)`), `f2` -> re-enable (`0x3788(0)`), else replace every region's script with `uid_b` (`0x346e(uid_b)`); `uid_b == 0` frees the table |
| `uid_a == 0` | register/refresh: the rect is `w0..w3` **read through the uid resolver** (coordinate = word + 0x7531, so `0x893f` = -400), script = `resolve(uid_b) - 0x7531`; entries are matched by rect |
| `uid_a != 0` | `payload[0x0E] = 0`; `f2` sets it to 1 (not clickable), `f1` leaves it 0 and keeps the script, otherwise `payload[0] = uid_b` |

JUNGMAIN uses it exactly as the menu wiring: res533 writes the eight menu
items' click scripts (`0x8D05..0x8D0E` at handles 104..126), res129/res1743/
res2429/res852/res936 register ten rectangles, res142/143/144 set and then
clear handle 268's script. The engine ports this as a handle-keyed click table
(`jg_click_slot`, cap 128; the original's payload storage is unbounded) plus a
bounded region table (cap 32), and `jg_runtime_mouse_button` for the post.
Documented divergences: the `payload+0x11` / `payload+6` path is not modelled
(no shipped resource sets it); the drag tail is not modelled; the global
disable is a flag plus a stamp on registered slots instead of a write to every
loaded payload; a full table drops the record (the original grows it).

### 6.2 The region records, from the corpus (2026-12-07)

A full walk of the type-14 streams finds **58** tag-0x04 records in JUNGMAIN,
18 bytes each, so the field list above is really **nine words**
`{tag, uid_a, uid_b, w0, w1, w2, w3, f0, f1}`. The earlier "f0, f1, f2, pad"
list guessed one word too many: the `f1`/`f2` pair must share a word, and no
shipped record sets either (all ten control-branch candidates are zero), so
the exact split stays unread.

Two populations, and the corpus uses both:

- **`uid_a != 0`** (48 records): per-object scripts. res533 is the menu wiring:
  the eight items get `uid_b` = `0x8D05..0x8D0E` (resources 566..575), e.g.
  `04 00 4a 8b 0e 8d 00 ...` is the SLINGSHOOTER object `0x8B4A` -> script
  `0x8D0E` = res575 -> res576. This is what makes the *sprite* the click
  target: `FUN_1008_2b04` runs `payload[0]` for the hit object, so a click
  anywhere on the sign's pixels activates the item and the region table is
  only the fallback for objects that have no script.
- **`uid_a == 0`** (10 records): rectangle registrations. Their coordinates
  are **centred world coordinates, not screen coordinates**:

  | resource | world rect | + (320,240) |
  |---|---|---|
  | res129 | (-400,-300)-(400,300) | the whole 800x600 world -- a full-screen region |
  | res852 | (-33,52)-(-5,78) | (287,292)-(315,318) |
  | res936 | (72,132)-(100,157) | (392,372)-(420,397) |
  | res1557 | (215,-37)-(236,23) | (535,203)-(556,263) |
  | res1557 | (203,52)-(304,109) | (523,292)-(624,349) |
  | res1557 | (237,133)-(314,178) | (557,373)-(634,418) |
  | res1743 | (-399,-58)-(-189,188) | (-79,182)-(131,428) |
  | res2429 | (83,-302)-(200,-252) | (403,-62)-(520,-12) |
  | res2429 | (149,-271)-(288,-207) | (469,-31)-(608,33) |
  | res2429 | (160,-209)-(255,-158) | (480,31)-(575,82) |

  res129's `(-400,-300)-(400,300)` is the tell: the rect space is the
  800x600 *world* centred on (0,0), and `FUN_1008_26e2` maps a client point
  into it (`world = client - (320,240)` for the 640x480 view). None of the ten
  rects sits on a sign's face -- they are the small strips near the poles and
  the water, and three are above the visible area at 640x480.

**Engine divergence:** `jg_scene`'s region table stores these rects as-is and
tests screen coordinates against them, i.e. every registered region is offset
by (320,240) and the fallback path cannot fire correctly. It is invisible in
the menu today only because the object scripts win first (`payload[0] != 0`);
a screen-correct port has to subtract the view origin when registering. The
right fix is at the `ksy`/scene layer: convert `w0..w3` with
`world -> client` once, at registration, not per hit test.

## 7. The action layer, fully decoded and ported (2026-12-04)

Three image-data constants settle the semantics:

**Chord defaults (`DS:0x3C`, 12 bytes/slot)** -- the state bytes are *not*
written by any script; only the VK byte is remapped (builtin 107 writes just
that byte). Shipped image:

```
slot 0: 46 10  56 20  43 80  42 40  31 01  32 02    F V C B 1 2
slot 1: 26 10  28 20  25 80  27 40  39 01  30 02    arrows 9 0
        vk    state
```

Record order 0..5 = script field order 3,5,7,6,1,2 = up, down, left, right,
button1, button2. So 0x10/0x20/0x80/0x40 are the four direction bits and
0x01/0x02 the two buttons. B/C sit on 0x80/0x40 (left/right), F/V on
0x10/0x20 (up/down).

**Mask decoder (`DS:0x54`, 16 bytes)** -- verbatim:

```
00 03 05 88 07 0a 0c 88 06 09 0b 88 88 88 88 88
```

Index = held-direction mask (bit 1 = 0x10 key, 2 = 0x20, 4 = 0x40, 8 = 0x80).
Codes: 3=up, 5=down, 7=right, 6=left, 9=up-left, 10=up-right, 11=down-left,
12=down-right, 0=neutral, **0x88 = suppress** (opposites, or 3+ directions).

**Per-player machine (`FUN_1008_3fe4(code, action+1)`)** -- param order is
code first (4e6e pushes action+1 then the code, so the code lands at `[bp+4]`).
`DS:0x48CB[action+1]` selects the player; the block is
`DS:0x44BA + player*0x200`:

```
+0x00  u16 history = history*16 + code      (rolling direction nibbles)
+0x02  u16 current code
+0x04  u16 held button mask   (codes 1/2/4/8 OR in; 0xF7/0xFB..0xFE AND out)
+0x06  u16 change-script handle
+0x1FB u8 kind (1/2/5, from 488e)
+0x1FC u8 remap flag -> code = DS:0x1C + code
+0x1FF u8 action+1            (so the action id is sb-1)
```

On every event it posts `ea92(code+0x8ACF, player+0x8ACF, change_script)`;
after the drain the script sees (player, code) in its two frame slots. When
`history == 0` it arms the auto-repeat timer (`FUN_1008_debe`, callback
0x3EA2, delay `DS:0x48F7` -- zero in the image).

Ported in `runtime.c`: `jg_runtime_input_bind/key_down/key_up/input_tick`
plus `input_player_dispatch`, with `jg_runtime_ops.key_is_down` and
`.input_timer_group` as the two seams. `jg_scene_tick` services the 200-unit
release-settle timers (`1008:4fae`) before the script timers.

Documented divergences: auto-repeat is not modelled (only its history
nibble); VK 0x100 is rejected (the original indexes past the table into the
first device block); chord VK 0 is treated as unbound.
