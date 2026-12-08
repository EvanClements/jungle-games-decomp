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

**Still open (the rest of `B3`):** perform the swap — close the current
`jg_scene`, open the requested container, carry the mixer and palette across,
re-run its main script, and keep the ~4.8 s exit animation the original plays
before the new scene appears (measured: scene change at +4.8 s after the click).
