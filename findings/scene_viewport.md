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

## 3. What is still missing: the resource pool (and the backdrop that proves it)

The engine does not render the bound backdrop yet, and JUNGMAIN's own 640x480
page art (res70) is **not** the background in the reference capture: comparing
indices, res70 matches **2.59%** of the frame, and the best 640x480 window into
the 800x600 res69 matches 3.9%. So before wiring the backdrop in, its real
source has to be understood. The evidence says it is a **multi-container
resource pool**:

- **The reference's background pieces live in other scene containers.**
  Correlating every type-1 sprite in the corpus against the reference finds,
  e.g., JUNGBURP res1410 (225x191) at (366,144) with 88% sampled index
  agreement, JUNGBURP res1419 (196x193) at (210,282) with 67%, JUNGINT1
  res302 (226x143) at (54,336) with 42%, JUNGSHOT res1581 40%, JUNGPINB
  res785 40%. Duplicate-content hashing finds no copy of those sprites in
  JUNGMAIN.
- **JUNGMAIN's own type-15 frame lists point outside the container.**
  `uid = resource index + 0x8ACF` holds in every file, and a type-15 payload
  lists frame uids at `+0x14`. JUNGMAIN object `0x8BB8` (type-15 res233)
  lists frames `0x8BB9..`; index 234 in JUNGMAIN is a **type-13** resource,
  while JUNGINT1, JUNGINT2, JUNGSCOR, JUNGPRTY and JUNGOPTS each have a
  **type-1** resource at index 234 whose header uid is `0x8BB9`. The frame
  resolves only through the other files.
- The same uid can exist in several files with different art, so a pool needs
  a load/priority order. That order is not decoded yet; it can be pinned with
  the oracle by rendering candidate sprites and comparing against the capture.

Frame *indices* add a second dependency: many of these objects are animations
(res579 has 272 resolvable frames, res1049 38, res1004 86). Which frame is on
screen at capture time follows the scene clock, so exact reproduction needs
the pool plus timer fidelity.

## 4. Known divergence: the PAUSE sign is visible

JUNGMAIN object `0x8B02` (type-15 res51, one frame, res52 = 424x176) is the
"PAUSE" board. `res45 +0x0060` creates it with tag `0x02`; the engine marks it
visible, and it covers the centre of the menu. The captured menu does not show
it, so the original hides it somehow (a `0x02`-created object is not hidden by
the constructor; neither tag `0x05` nor a `0x24/0x3F` move touches it in
JUNGMAIN, and the `108` calls in res48/49/50 target uid 0). The hide mechanism
is undecoded and is tracked in TODO.md.

## 5. Reproduce

```
cmake --build build --target jg_dump_frame
./build/jg_dump_frame JUNGLE/JUNGMAIN.BIN --objects --out /tmp/menu.raw
python3 tools/compare_frames.py --container JUNGLE/JUNGMAIN.BIN \
    --reference <captured>.raw.bin --engine-frame /tmp/menu.raw
# A/B: --no-viewport on jg_dump_frame reproduces the old 9.6% coverage
```
