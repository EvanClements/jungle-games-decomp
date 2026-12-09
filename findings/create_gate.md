# The creation gate is a resource-load failure, not an availability state (2026-12-08)

The Bug Drop card raised the question "why does the original's load-time create
produce nothing?". `TODO.md` (L7) and `findings/bugdrop_intro_timeline.md` §11.2
left one plan on the table: *introduce a sprite-availability state on the
resource seam — what a scene's load scripts have made available — rather than a
pure resolve test*. This note finishes the decompilation of that seam and
**refutes the plan**: there is no availability state to model. The only way the
create fails is a failed **resource load** (I/O, decode or 16-bit heap), which
the port has no equivalent for and cannot derive from the content.

## 1. The chain, end to end

`findings/bugdrop_intro_timeline.md` §11.1 has the top: `1008:5e9a` (tag-0x02)
→ `S_009` (`1000:15b0`) → `1008:5fdc` → `S_003` (`1000:141e`) →
`FUN_1000_1278`. Below that:

```
FUN_1000_1278(obj)                          JUNGS01 1000:1278
    far = obj->frames[0]                    {ofs, seg}, 4 bytes per entry
    if (far.seg == 0) far = 1000:606e(far.ofs, obj)
    if (far == 0) return 0                  <- the create fails here
    obj->sprite = far; box from the sprite header (+2 w, +6 h, +0xA hot, +0xC hot)
```

`1000:606e` is a three-step lazy expander:

| step | what it does |
|---|---|
| `1000:5f14(uid, obj)` | looks `uid` up in the **object's own** frame cache: base `obj+0x2C`, count `obj+0x42`, 6-byte entries `{ofs, seg, uid}`. A hit is promoted to the front (LRU). |
| `1000:5f9e(0, uid, obj)` | on a miss: null-checks the context's load hook — a far pointer at `ctx+0x14` — calls `hook(0, uid)`, then requires the object to still be in the ctx list (`1000:61a2`) and takes the returned far pointer |
| `1000:5ea2(ofs, far, uid, obj)` | inserts `{ofs, seg, uid}` at the **front** (allocation `0x78` = 20 entries), evicting the tail at 20 through `1000:6054`, which calls the hook with `(1, uid)` — a release |

So "the sprite is not loaded yet" is not a *state* the sprite has: the frame
array stores a uid with a zero segment, and the resolve path loads it then and
there.

## 2. The load hook is app code, installed once at start-up

`S_059(ctx, ofs, seg)` (`1000:60cc`) installs it:

```c
void S_059(ofs, seg, ctx) { DAT_1008_0044 = ctx; *(u16*)(ctx+0x14) = ofs; *(u16*)(ctx+0x16) = seg; }
```

The JUNGLE-side sprite-system init `FUN_1000_028c` calls it once, together with
two sibling callbacks:

| site | hook | role |
|---|---|---|
| `S_035(0xc59e, 0x1008)` → `ctx+0x0C` | `FUN_1008_c59e` | message/other dispatch (0x12/0x13/0x14/0x15 cases, `POSTMESSAGE 0x4C8`, `FUN_1008_c724`) |
| `S_050(0x807c, 0x1008)` → `ctx+0x10` | `FUN_1008_807c` | the animation stepper (`obj+0x14/+0x16` deadlines, `obj+0x2A` step, `obj+0x3E` latch) |
| `S_059(0x69e4, 0x1008)` → `ctx+0x14` | **`FUN_1008_69e4`** | **the sprite load/release hook** |

`FUN_1008_69e4(flag, uid)` is a refcounted loader: `flag == 0` loads
(`RESGETTYPE`, then the per-type loader — type 1 `1008:59d2`, type 10
`1008:5a66`), increments the slot's refcount and returns the slot's far
pointer; `flag != 0` decrements it and, at zero, frees the data
(`FUN_1008_64b8`). The uid is resolved the usual way (`< 0x159F` through the
script-variable store, else `uid + 0x7531` mod 0x10000).

## 3. Where it can actually fail

`69e4` returns 0 in exactly two ways: `RESGETTYPE(handle)` is neither 1 nor 10,
or the loader returned 0. Both loaders funnel into
`FUN_1008_6866(0, 0, uid)` → `RESLOADRESOURCE` (JUNGR01 `1000:10e6`), which
returns 0 when

* the index is outside the container's table (`index >= ctx+0x192`),
* `MMIOSEEK` does not land on the resource,
* `WINMALLOC` of the (inflated) size fails,
* the decoder (`FUN_1000_0a80`/`07ae`) fails, or
* for a type-1 sprite, the expander `FUN_1000_02e8` fails.

All five are I/O or memory failures. There is **no "not yet available" branch**:
a resource the container lists is always resolvable, and one it does not list is
never resolvable (not at the reveal either).

## 4. What that rules out

1. **An availability/preload table.** Nothing in the sprite library consults a
   scene-side "loaded set"; the cache is per object and populated by the same
   call that needs the data.
2. **A scene-init phase model.** The same load chain that runs script 93 also
   creates the scene's own objects — the port's 20 pre-roll objects come out of
   scripts 450/531/… inside `988 → 559` (`JG_TRACE_SCRIPTS=1`). "Creates fail
   during load" would empty the scene, not just drop the card.
3. **A classification difference** (`5fdc`'s type set). res109's single frame
   word is the literal `0x8B3D` → handle 110, a plain type-1 resource that
   resolves in both worlds. §11.2 already measured that gating on the
   renderer's `frame_sprite` is merely too strict (22 → 8 objects).

## 5. What remains, and the two observations that bound it

Either the load-time create failed, or it succeeded and the object was destroyed
before script 113 ran. Two measurements favour "never created":

* the object counter goes **22 → 28 (+6)** at the reveal, and +6 is the whole
  card assembly (card + 4 buttons + text); a card that still existed would make
  it +5;
* `113`'s first record is `108(0, 1)` — hide *every* live object (`+0x5C`). A
  card created at load would be hidden there, and `S_001` skips hidden objects,
  so the kind-9 slide that the device shows could never run.

The remaining probe is guest-side and cheap in principle, but the oracle's API
(0.85.0) has no breakpoints, so it needs a marker patch: patch the create
teardown `FUN_1008_56c2` (entered only from `5e9a`'s failure path) to store a
byte somewhere writable and return, cold-boot, click BUG DROP, and read the byte
after the pre-roll. Set = "attempted and failed"; clear = "created, then
removed". The same idea covers `5e9a`'s entry, which separates "never attempted"
from both.

## 6. Why the uid store is still unreadable from the host

The two breadcrumbs that would settle the question without patching code are in
JUNGLE.EXE's DGROUP, behind `FUN_1008_666a`: the slot for the card's payload
(handle `109 + 0x7531`) keeps `{payload far ptr, object, created flag}`, and the
create teardown `FUN_1008_56c2` clears `+4` but not the rest, so a pre-roll read
would separate "attempted and failed" (`payload != 0, object == 0`) from
"created" (`object != 0`). Two obstacles, both measured today:

* **The Lua sandbox only reaches the first megabyte.** A 16-bit segment address
  is `seg*16 + ofs`, so `dosbox.mem_read` cannot touch anything above 1 MB. The
  context is inside that window (palette at `ctx+0x462`, found at `0x06c0ca`),
  but the resource heap is not: neither the res109 payload (`17 fc … 3d 8b`) nor
  the res110 sprite header appears anywhere below 1 MB, so `WINMALLOC` blocks
  live higher.
* **The REST memory route wedges a running guest.** `POST /memory/search`
  (16 MB span, advertised as supported) never returned within 60 s and left the
  emulation thread blocked: `/status` still answered, but `/script/load`
  timed out from then on and only a cold boot recovered. That widens the
  existing warning in `findings/oracle.md` (64 KB linear reads at the animated
  menu) to the search route, and means a guest-side marker patch is now the
  cheapest way in -- written through the *Lua* route, read back through it too,
  with the address found by a signature scan of the first megabyte.

## 7. Numbers measured today

* **Device, pre-roll** (`tools/oracle_objects.py --container JUNGBUGD.BIN
  --fields`, after the usual blind click on the sign): counter **22**, base
  2260, entries 116 bytes apart — but the field columns are unusable in this
  state: 14 slots repeat `0x7884`, 3 repeat `0x5532`, 5 are zero. That is the
  second state (after the card page) where the list is not a plain array of
  live-object offsets, so the count stays the only trustworthy column.
* **Port, pre-roll** (`build/jg_dump_frame JUNGBUGD.BIN --ticks 0 --objects`):
  **20** objects, not the 21 recorded in `TODO.md`; object 0 is the card
  (`uid 8b3c`, box `(93,43,547,436)`), 7 of the 20 paint. Port-vs-device is
  therefore 20 vs 22 with the card included, so once the card is gone the
  unexplained difference is two objects, not one.

## 8. Reproduce

The JUNGS01 side (`1000:5f14`, `5f9e`, `5ea2`, `6054`, `606e`, `61a2`, `1278`,
`S_035`, `S_050`, `S_059`) is decompiled through the pyghidra recipe in
`findings/object_visibility.md` §8; the JUNGLE.EXE side (`1008:69e4`, `6866`,
`666a`, `6978`, `5fdc`, `5e9a`, `c59e`, `807c`) through the Ghidra MCP project
`JungleGames`, and `RESLOADRESOURCE` from a fresh import of JUNGR01.DLL:

```bash
ghidra-analyzeHeadless /tmp/jgrproj jgr -import "$JUNGLE_DATA/JUNGR01.DLL"
# then open /tmp/jgrproj with pyghidra and decompile RESLOADRESOURCE (1000:10e6)
```

The install site is `FUN_1000_028c` (JUNGLE.EXE `1000:028c`, code segment 1);
its three `MOV AX,<hook>` / `MOV DX,0x1008` pairs are what identified the hook.

## 7. The port models it, one-shot, with a named switch (2026-12-08)

Since nothing in the content selects the failure (§4) and a memory budget cannot
reproduce it (measured below), the port carries the divergence explicitly:

```c
/* runtime.h */
void jg_runtime_refuse_create_once(jg_runtime *rt, uint16_t res_index);
```

It names the **type-15 resource index** (109 = the card paper, not the uid
0x8B3C) and fails exactly the *next* create of it, through the same path the
device takes: tag 0x02's `object_create_from_word` and builtin 101 both return
"nothing instantiated", which is what `FUN_1008_5e9a` does when
`RESLOADRESOURCE` returns 0 (`FUN_1008_56c2` teardown). Off by default
(`res_index` 0), so no existing gate changes.

`jg_dump_frame --refuse-create 109` arms it **before** the main stream, i.e. the
create in the scene's own load script (`res93`'s final record
`CREATE-obj v0688`) is the one that fails, and the reveal's `101(109)` is the
one that succeeds:

| port run | objects | drawn | vs `refs/JUNGBUGD_f1_card.png` |
|---|---|---|---|
| `--script 113`, no switch | 27 | 5 + the paper stuck hidden at y=-437 | **67.5 %** exact |
| `--refuse-create 109 --script 113` | 27 | 6, paper at rest `(93,0,547,393)` | **95.8 %** exact |

Coverage is unchanged (100.3 % → 100.4 %), so the whole delta is the paper:
without it the card is a third wrong, with it the port lands in the same band as
the rest of the engine (menu 95.5-97.0 %).

**Why a memory budget cannot model this.** The port's residency ledger measured
`peak_raw` = 350,165 bytes at load and 550,316 after the reveal, so any
"WINMALLOC refused" budget that refuses the paper's frame at load refuses it at
the reveal too. The device therefore fails for one of §3's I/O/decoder reasons,
not for space; the switch models the *observable* ("the first create is lost")
and the cause stays open, as it has since 2026-12-08.

## 8. The decisive breakpoint run (2026-12-08): `5fb6` never fires

`findings/debugger.md` 3i has the run; the result in one line: arming
`14CC:5e9a` (create) + `14CC:5fb6` (frame-load-failure return) + `14CC:56c2`
(teardown) and logging every hit's `CS:EIP` gave **57 x `5e9a`, 24 x `56c2`,
0 x `5fb6`**. The 24 teardowns are `FUN_1008_64b8`'s release path, not create
failures, so `56c2` cannot be used as the failure indicator -- `5e9a` + `5fb6`
is the discriminating pair, and `5fb6` is silent.

That rules out the first branch of §5's either/or ("the load-time create failed"
*through the frame load*). With the pre-roll count of 22 (§5, `debugger.md` 3g)
it also rules out "created then removed". What remains is: **the create is never
attempted**, or it fails before `5e9a` reaches the frame load. The port models
the observable (§7), and the cause stays open -- correctly, since the instrument
cannot run a boot-time BP experiment (any BP armed during boot hangs win386;
`debugger.md` 3h/3i, three occurrences).
