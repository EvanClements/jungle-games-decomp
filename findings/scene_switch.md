# Scene switch — how the menu hands over to a minigame (2026-12-07)

The menu ends by *asking the host to load another container*. This note records
the trigger, the table format, and the engine seam that now exposes it. The
actual container swap is still open (TODO `B3`).

## 1. The trigger: `res32(index)` + tag 0x4E

Every click path ends the same way. JUNGMAIN `res575` (the hit object's
`payload[0]` script, assigned by `res533`) calls `res576`, which calls `res11`,
then `res552`/`res551`; `res551` stores the clicked object in `v0024` and starts
the menu step machine with step 581. The machine walks steps (`res556(...)` ->
`res559` switch) and its **last** step calls

```
res32(index)          ; index = 1-based scene number
```

`res32` is three records:

```
+0x0000  v139b = v13fe            ; store the argument (the scene number)
+0x000c  tag 0x4E, 154 bytes       ; the scene-link table
```

so at the moment the 0x4E record runs, `v139B` holds the requested scene.

Verified against the original on the device (`tools/oracle.sh`, 2026-12-07): a
click on the **SLINGSHOOTER** sign lands in the Slingshooter jungle scene, and
the engine's identical click chain reaches `res32(5)`; a click on **BUG DROP**
starts the Bug Drop game and reaches `res32(2)`. The names in table order are
`jungburp.bin, jungbugd.bin, junghipp.bin, jungpinb.bin, jungshot.bin`, so the
argument is exactly the 1-based entry index.

Immediately before the table, the same chain executes `tag 0x1F (1)` and
`tag 0x05` on object `0x8D12`. The 0x1F stub (`JUNGLE.EXE` file `0xDE1E`,
reached from the executor table at file `0xD93A`, entry + `0x11E0` = stub file
offset) resolves its operand through the uid store and calls out through the
segment-0 thunk `0xc8b6` with `(value, 0x0E12, uid)`; the operand seen there is
`1` (the earlier `0x4` form is part of every click, not the exit). Whether the
thunk is the load request or just a mode latch is **open** — the table run is
the part the port reproduces.

## 2. The record format

`{u16 0x004E, u16 0, u16 lenA@+4, u16 lenB@+6, u16 count@+8, 4 bytes}` where
`lenB` is the record size and `lenA` the end of the entry list, then `count`
entries of 22 bytes

```
u16 0x12 | char name[14] | u16 1 | u16 0x25 | u16 offset
```

(the `offset` is the branch distance into the trailing table), then
`(lenB - lenA) / 6` six-byte tag-0x71 reference entries — for JUNGMAIN `res32`:
5 entries (110 bytes, ending at `lenA = 0x7C`) and five 6-byte refs (30 bytes),
total 154.

**Tag 0x4E is not always a scene table.** It is a general "link block": JUNGHIPP
has 24 of them and only `res32` carries names (`res66`, `res113`, `res126`, …,
sizes 40..1210, carry plain code between the header and the ref table). Hence
the port's rule: a table is only accepted when **every** entry validates as a
printable `*.bin` name; otherwise the record is a no-op for the scene link. A
rejected record must not clobber an already-parsed table (JUNGHIPP's later
blocks would otherwise wipe `res32`'s).

## 3. Engine seam (ported 2026-12-07)

`engine/src/script/scene.c`, in `scene_effect`:

- tag 0x4E parses the table into `link_names[8][16]`, sets `link_count`, and
  records `link_request = var_get(0x139B)`.
- `jg_scene_link_count()`, `jg_scene_link_name(i)` and
  `jg_scene_pending_scene()` (the requested name, or NULL) expose it.
- `jg_dump_frame` prints `scene link: N name(s) … -> request NAME`, so the
  transition point is visible from the harness:
  `jg_dump_frame JUNGMAIN.BIN --mouse 483,131 --click 483,131:5 --ticks 400`
  prints `-> request jungshot.bin`.
- Test: `test_scene_link` (corpus) clicks the sign and BUG DROP and asserts
  `jungshot.bin` / `jungbugd.bin`, plus the table order.

## 4. The swap (ported 2026-12-07)

`jg_scene_follow_link(scene, assets_dir, err)` does the whole switch: take the
pending name, resolve it against the *current* container's directory, open the
new container, attach a converted asset set when one is given, re-apply the
viewport (the scene remembers it), run the new main script, focus it
(`WM_ACTIVATEAPP`, which is what arms a scene's idle script), and close the old
scene. The caller keeps using the returned pointer; on failure the old scene is
untouched and the request is consumed either way (`jg_scene_take_link`).

Two details the shipped content forces:

- **Case.** The tables store `jungshot.bin`; the files are `JUNGSHOT.BIN` and
  the original reads them on a case-insensitive filesystem. The open retries
  with the *basename* upper-cased (the directory keeps its own case — a first
  attempt that upper-cased the whole path failed on `$JUNGLE_DATA`).
- **Assets are per container.** `manifest.json` describes one container, so the
  menu's set must not be attached to the minigame; the player and the dump tool
  pass NULL across a switch.

Palette: each container carries its own, so the player rebuilds its LUT after
a switch (`engine/src/main.c`). Audio: the mixer lives in the scene, so the
menu's voices stop with it, which is what the transition does anyway.

**Verification**

- Bug Drop, byte-exact: `jg_dump_frame JUNGMAIN.BIN --mouse 600,255
  --click 600,255:5 --ticks 200 --follow` switches at tick 154 and its frame is
  **identical (0 differing bytes)** to `jg_dump_frame JUNGBUGD.BIN --ticks 60`,
  with the same statistics (22 objects, 8 drawn, 91 script calls).
- Slingshooter: the same run scores 69.6 % exact / 100 % coverage against the
  oracle's live Slingshooter capture (a direct JUNGSHOT open at tick 60 scores
  70.6 %; the phases differ), so the switch lands on the scene the device shows.
- `test_scene_switch` (corpus) pins it: click the sign, tick to the request,
  follow it, then require the same object count and palette as a direct
  `JUNGSHOT.BIN` open + focus.

**Timing, not yet reconciled:** the engine reaches the table at tick 126
(Slingshooter, 2.0 s) and 154 (Bug Drop, 2.5 s), while the device showed the
new scene 4.8 s after the click. The device's input pump alone was measured
8.8 s late once, so this is not yet evidence of a pacing difference; if the
exit animation turns out to be slower in the original, the diverge is in the
menu step machine (the `v0024` chain), not in the switch.

## 5. Tag 0x4E is a switch, not just a scene table (2026-12-07)

Every one of the **322** tag-0x4E records in the 13 shipped containers frames
the same way, and only 13 of them (one per container) are the scene-link name
table above. The rest carry executable code that the port used to skip as
inert, which silently dropped whole script branches.

```
{u16 0x4E, u16 0, u16 tbl, u16 size, u16 count}   10-byte header
<guard RPN>                                       usually `02 <uid> 00`
<case bodies>                                     from +guard_len
...                                               ...
tbl: count x {u16 0x71, u16 match, i16 distance}  distance from record start
```

- `size` (u16 at +6) is the end of the **code** part and the default branch:
  a guard value with no match falls through to `record + size`.
- `tbl` is relative to the record start and may lie **after** `size`:
  JUNGHIPP `res116` has size 0x48, table 0x54, and the byte at +0x48 is a
  one-record stub (0x59 expr + 0x25 jmp) that skips over the table.
- The guard is a real RPN expression, not a uid word (the 0x2B switch's
  selector is the uid at +2). 279 blocks use `02 <uid> 00`, 45 use an
  address form (`04 <uid> 02 <uid> 03 00` = `arr[]` over `&v...`).
- A name table is detected structurally: `count` 1..8 and every case body is
  a `0x12` (18-byte filename) record whose 14-byte field is a printable
  `*.bin` name. Those cases are data; the scene handler parses them and the
  record falls through.

Distribution: PINB 95, BUGD 64, HIPP 58, SHOT 39, BURP 35, SCOR 14, OPTS 11,
and one each in the eight single-scene/minigame containers.

**Ported** in `engine/src/script/runtime.c` (`jg_script_exec`, tag 0x4E). The
scene-link effect still runs first, so name tables keep setting
`link_request`; the runtime only takes a branch for non-name blocks. Three
unit tests in `test_runtime.c` build the shipped shapes: match, second case,
default, and the same three with the table outside the record.

What changed per container at load + three 20 ms ticks (`test_scene` pins):

| container | scripts | objects |
|---|---|---|
| JUNGBUGD | 80 -> 86 | 21 -> 22 |
| JUNGBURP | 86 -> 93 | 41 -> 46 |
| JUNGHIPP | 150 -> 397 | 18 -> 34 |
| JUNGPINB | 71 -> 77 | 4 -> 73 |
| JUNGSHOT | 42 -> 49 | 36 -> 41 |
| JUNGOPTS | 33 -> 107 | 6 -> 17 |

The menu (JUNGMAIN) is unchanged (42/51): its only 0x4E is the scene list in
`res32`. The oracle gate is unchanged and still passes.
On the Bug Drop side it is the concrete creator path the intro note was
missing: BUGD `res988` calls `559(2, 2777, 6)` and `res559`'s 0x4E block is a
5-way dispatch on its first argument; case 2 (the Bug Drop index) is the
branch that runs when the scene loads, and it allocates the two uid buffers
(0x817f, 0x8187) that the rest of the intro's script chain reads.
