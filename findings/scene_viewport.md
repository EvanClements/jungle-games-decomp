# The scene is centred: world origin, viewport, and the tag-0x06 backdrop

Every 7L scene draws in a **centred world coordinate system**, and every scene
binds a full-screen **playfield backdrop** with tag `0x06`. The engine had
neither: it rendered objects at raw world coordinates and ignored the backdrop,
which is why JUNGMAIN's menu painted a corner fragment instead of a menu.

## 1. World -> screen: `((w-1)/2, (h-1)/2)`

Object anchors are world coordinates; the sprite box formula is JUNGS01
`1000:61DE` (see `sprite_object_struct.md` §4):

```
left = x + hot_x - (width-1)/2      top = y + hot_y - (count-1)/2
```

The screen mapping is a constant translation added on top:

```
screen = world + ((frame_w-1)/2, (frame_h-1)/2)
```

Evidence, all against the captured JUNGMAIN menu (640x480, `findings/oracle.md`):

- **Per-object pixel alignment.** Rendering one object at a time and searching
  the translation that maximises exact palette-index agreement with the
  reference puts *every* menu-sign object at the same offset, `(+319,+239)`:
  obj 2 res108 95.4%, obj 3 res120 97.7%, obj 4 res123 97.9%, obj 5 res126
  95.6%, obj 12 res93 100%, obj 32 res1626 100%, obj 29 78.7%, obj 30 75.1%,
  obj 42 60.9%, obj 46 76.5% (occluded objects score lower).
- **The peak is sharp.** A 5x5 search around `(+319,+239)` (offsets -2..+2)
  gives 10,412 exact matches at `(0,0)` and at most 3,357 at any neighbour:
  1 px in either axis destroys the agreement. `319 = (640-1)/2`,
  `239 = (480-1)/2`.
- **Self-consistency with the backdrop.** The 640x480 page art has hot spot
  `(0,0)`; placed at world `(0,0)` through the same formula it lands at
  `(0,0)` on screen exactly when the viewport is `(319,239)`. Bitmap art and
  sprites therefore share one coordinate convention.
- **Measured effect on the menu** (JUNGMAIN, same reference): coverage
  9.6% -> **25.4%**, exact positional matches 272 -> **10,412**, engine
  palette entries also used by the original 121/127 (95.3%) -> **128/128
  (100%)**, 80x80 tiles under 10% coverage 36 -> 24 of 48.

The instruction that adds the origin is in JUNGS01's screen-compositing path
(`S_031` / the blits at `1000:1956`/`2848`), which the current Ghidra project
does not carry; the value itself is proven empirically above. The engine
exposes it as `jg_scene_set_viewport(scene, w, h)`; the player and
`jg_dump_frame` call it with the render target size. It is deliberately a
caller setting: hit tests, the mouse-over dispatch (builtin 111) and the
dirty-rect compositor all work in the same screen space, so a renderer and an
input pump that disagree about the viewport would silently break picking.

## 2. Tag `0x06` = playfield backdrop

Record (14 bytes): `{u16 tag, u16 mode, u16 uid_a, u16 uid_b, ...}`.

Handler chain, decompiled (JUNGLE.EXE):

```
1008:c724  record executor, case 6 -> FUN_1008_05a6, record size 0x0e
1008:05a6  if rec+0xA == 0 (or FUN_1008_052a fails) -> FUN_1008_032c(rec+2)
1008:032c  switch mode:  0 -> FUN_1008_0416(rec+2)      (set backdrop)
                         1 -> FUN_1008_047c/04b2(rec+8) (offscreen-surface ops)
                         2 -> S_031(ctx,0,0,0xFFFF,0xFFFF) (clear)
1008:0416  uid = (profile flags zero || rec+6 == 0) ? rec+4 : rec+6
           far_ptr = FUN_1008_01a0(uid)          ; load the resource
           DAT_1020_0e2e:0e2c = far_ptr          ; the playfield surface
           FUN_1008_0124 / FUN_1008_039e / FUN_1008_027c  ; bitmap + clip setup
```

`uid_a`/`uid_b` are the **800x600 / 640x480 variants** of the page art (checked
for every pair in the corpus). Which one is used depends on the display profile
flags (`DAT_1020_3c32 = DAT_1020_5a5a`, from `GetPrivateProfileInt`, plus
`DAT_1020_5a43`); at the captured 640x480 mode the 640x480 variant must be the
one selected, but the flag values that achieve it are not decoded. When the
second uid is absent the first one is used unconditionally.

All 13 containers bind one, e.g.:

| container | record (hex, tag+mode+uids) | resources |
|---|---|---|
| JUNGMAIN | `0600 0000 148b 158b` | res69 800x600, res70 640x480 |
| JUNGBUGD | `0600 0000 fd8a 0000` then `0600 0000 fc8a fd8a` | res46 640x480, then both |
| JUNGLE | `0600 0000 288b 298b` | res89 800x600, res90 640x480 |
| JUNGINT1/2 | `0600 0000 088b 098b` | res57/res58 |
| JUNGCRED | `0600 0000 008b 018b` | res49/res50 |
| JUNGOPTS | `0600 0000 3b8b 0000` | res108 (800x600 only) |
| JUNGSCOR | `0600 0000 118b 0000` | res66 (800x600 only) |

The page art is a type-1 sprite: scatter (`flags 0x0000`) for the 800x600
variants and mostly for the 640x480 ones, RLE (`0x8000`) for JUNGLE.BIN's
res90. Both decode through `jg_sprite_decode` unchanged.

## 3. Sprite row order: the DIB flip (a trap worth recording)

`jg_sprite_decode` reverses the stored row order (Windows DIB is bottom-up),
while `tools/render7l.py`'s `decode_sprite` returns the stored order. Comparing
a reference frame against a render7l-decoded sprite therefore compares an
upside-down image, and the result is a meaningless low score. This bit hard
during the analysis below: JUNGMAIN's own 640x480 page compared at **2.59%**
in storage order and **87.85%** after the flip. Any future cross-check between
the Python tools and a screen capture must reverse the rows first.

The same flip explains the dead end that briefly looked like a cross-file
resource pool: a sparse sampled search over storage-order sprites produced
"88% matches" for art in JUNGBURP/JUNGINT1/… that vanish under dense sampling
(28.5%/31.9% at the same best offset) and are unnecessary — `/proc/<dosbox>/fd`
shows the game has exactly one `.BIN` open at the menu, **JUNGMAIN.BIN**.
There is no multi-container resource pool.

## 4. The backdrop is drawn, and it is JUNGMAIN's own page

`jg_scene_render` now prepares the tag-0x06 page before the object pass:

- choose the candidate uid whose decoded size equals the frame size (800x600
  vs 640x480; else the largest that fits, else the first);
- decode it once with `jg_sprite_decode` (so it is already flipped) and cache
  it in the scene;
- blit it at world `(0,0)` through the same `scene_sprite_box` as sprites, so
  a hot-(0,0) page lands exactly on screen `(0,0)`.

Measured on the captured menu (same reference, 640x480, viewport on):

| engine | exact positional match | coverage |
|---|---|---|
| before viewport | 272 (0.1%) | 9.6% |
| viewport only | 10,412 (3.5%) | 25.4% |
| + tag-0x06 backdrop | 223,681 (74.4%) | 100.4% |
| + initial-sprite creation gate (§5) | 279,647 (93.0%) | 100.2% |
| + 100 ticks (1.6 s of animations) | 283,158 (**94.2%**) | 100.2% |

`--no-viewport` / `--ticks N` on `jg_dump_frame` reproduce the rows above.

## 5. The creation gate: type-15 `+0x0C` is the initial sprite

`FUN_1008_5e9a` (type-15 instantiation) reads the payload's `+0x0C` as a **uid**
and hands its resolved handle to `S_009`, the sprite-object constructor, before
building the frame bank (`FUN_1008_5fdc`, frames at `+0x14`). A uid of 0 means
"no initial sprite". For any other value the handle must name a resource in
range: `0xFFFF` (and other unset uid-table entries, which resolve to
`(uid + 0x7531) & 0xFFFF` near 0xFFFF) makes `S_009` fail, and the object is
**never created**.

That is the PAUSE board: JUNGMAIN object `0x8B02` is type-15 res51, whose
`+0x0C` is `0xFFFF`. The engine used to create and draw it, covering the
middle of the menu; gating creation on this field removes it, and pixel
agreement jumps 74.4% -> 93.0%. The gate is narrow on purpose — it only
rejects out-of-range handles, not non-sprite resources (type-14 initial uids
do occur and are kept; rejecting them scored *worse*, 92.6% vs 93.0%).

Pinned by `test_initial_sprite_gate` (pause absent, menu sign present, an
initial-sprite object present) and exercised across scenes by
`test_type13_movers`.

## 6. What remains (~5.8%)

The residual differences are animation phases, not structure: at 100 ticks the
one-second sweep only moves the score between 93.0% and 94.2%, and the diff
image is scattered moving sprites (birds, logs, dead branches, the Pumbaa
figure, the BURPER lettering). Reproducing them exactly needs the per-object
animation clocks to match the capture's elapsed scene time. Objects whose
behaviour kinds 19/20/21/22 (host callbacks) or kind 17 (frame setter) drive
them are still inert in the engine, so some of those sprites never advance.

## 7. The menu animation timeline (mapped, not yet executed)

The residual is driven by a data-scripted timeline. The chain, decoded from
the script records and the decompiled handlers:

- **Timers.** Two tag-0x13 records: `res12` arms timer 0 to call `res14` after
  `v0008` ms (res13 → res55 passes 10000), and `res142` arms timer 1 to call
  `res143` at `v13FE` ms.
- **Step dispatch.** Event scripts call `res551(step)`; res551 stores the step
  in `v0024`, then calls `res556(step)`/`res557(step)`. res556 binds res579's
  behaviour to the step resource with tag 0x05 (`12 8d <step>`) and calls
  **builtin 91 type 21** with `(579, 21, 559, step)` — the host-callback
  behaviour (kind 21, still inert).
- **Pose swaps.** `res559` switches on `v0024` and emits tag-0x18 records
  (`0x18 12 8d <type15> <behaviour> <script>`), e.g. swapping obj `0x8D12`
  between res579 and Pumbaa, or obj `0x8EBB` back to res579. So the characters
  are not frame animations at all: the timeline swaps whole type-15 resources.
- **Events.** The scheduler records also emit **tag 0x1E**, which the
  executor routes to `FUN_1008_ea92` — the same event poster the mouse-over
  path uses — with `(resolve(+4), resolve(+6), resolve(+2) - 0x7531)`. The
  engine's effect hook ignores 0x1E, so these cross-script events are lost;
  wiring them into a script event queue is the missing plumbing.
- **Tag 0x18** (`1008:e7a6`) is now ported in the runtime: both uids must be
  type 15, the object is re-bound to the new resource (anchor/visibility
  kept — the S_045 copied-field list is undocumented), the behaviour uid is
  bound, and the optional script uid is run. `test_rebind_record` pins it.
- **Type-10 frame entries** (`{sprite_uid, dx, dy}` hot-spot overrides) are
  now resolved by render/rect/hit tests, and `test_type10_frame` pins the
  placement (res1004 frame 79 → res764 at hot (-113,-9)).

Why it does not run yet: with `JG_TRACE_SCRIPTS=1` a 1200-tick
(19.2 s) boot produces exactly **26 script calls**, all from `run_main`'s
chain (62, 55, 11, 63, 53, 13, 17, 45, 129, 2265, 1557, 1743, 1900, 1918,
2429, 533, and res533's own callees), and **none from the tick loop**. The
scheduler's trigger scripts (res15/16/12/142/…) are never reached, so the
timers are never armed. Boot must be missing the post-load step that the
original's message pump performs; that is the next item.

## 8. Reproduce

```
cmake --build build --target jg_dump_frame
./build/jg_dump_frame JUNGLE/JUNGMAIN.BIN --out /tmp/menu.raw          # vp + backdrop + gate
./build/jg_dump_frame JUNGLE/JUNGMAIN.BIN --no-viewport --out /tmp/a.raw
./build/jg_dump_frame JUNGLE/JUNGMAIN.BIN --ticks 100 --out /tmp/b.raw
python3 tools/compare_frames.py --container JUNGLE/JUNGMAIN.BIN \
    --reference <captured>.raw.bin --engine-frame /tmp/menu.raw --diff-png /tmp/diff.png
```


## 2026-12-04: the creation gate is the 0xFFFF sentinel only

The type-15 `+0x0C` initial-sprite gate (above) was ported as "resolve the
word; if the resolution is out of range, S_009 fails and the object never
exists". That is one case too strict. `FUN_1008_5e9a` passes the word to
`S_009` and the *sentinel* is the word `0xFFFF` itself (the value the uid
table is initialised with); any other word is resolved and, when the handle
is out of range, S_009 still creates the object without an initial sprite.

JUNGMAIN `res1924` (the **frog**, 11-frame bank) proves it: its `+0x0C` is
`0x8ACE`, which resolves to `0xFFFF` — the old rule rejected it, the capture
shows it (res1924 frame 7 = sprite 1932 at (335,234)-(396,301), 94.4 %). The
gate now rejects only `0xFFFF`, which keeps the PAUSE board absent
(`res51`'s `+0x0C` *is* `0xFFFF`) and brings the frog in.

Measured against the fresh-boot capture: **95.3 %** at load, **96.0 %** at
tick 22, **97.3 %** at tick 120 (was 94.9 / 95.7 / 96.5). The relaxed gate
also creates more objects in the other containers (pinned counts in
`test_all_scenes` moved accordingly). Remaining clusters at the best pair:
the warthog (2,126 px, a phase/binding question) and the waterfall (1,178 px).
