# Engine scaffold — design

*2026-07-31. Phase 3 of the Jungle Games rewrite. Supersedes nothing; first
design document for the C side.*

## Goal

Stand up the C + SDL3 engine skeleton and prove the asset path end to end by
putting a real background from a shipped container on screen. Everything the
slice touches has already been solved and verified in Python (`tools/`); this
is a port under a build system, not new reverse engineering.

## Constraints

Three constraints shape every decision below.

1. **Legal.** No shipped asset, or anything derived from one, enters the
   repository — not sprites, not fixtures, not hashes of shipped bytes. The
   player requires the user to supply their own `JUNG*.BIN` files.
2. **Theming.** A long-term goal is letting people re-skin the game with
   their own art and audio. The original containers stay required for the
   base game; a theme shadows individual resources.
3. **Portability.** Low-powered ARM Linux handhelds are a target, and
   SF2000-class devices are a stretch goal. Those devices have no standard
   SDL stack, so no engine code may assume one exists.

## Architecture

### Layout

`tools/` is already the Python analysis suite and stays untouched, so the C
side takes its own root.

```
engine/
  include/jungle/     res.h  sprite.h  palette.h  platform.h
  src/
    main.c
    res/              container.c  lzw.c  sprite.c  palette.c
    platform/         platform.h (seam)  sdl3.c
  tests/              synthetic unit tests, driven by ctest
cmake/
.github/workflows/ci.yml
docs/superpowers/specs/
```

### The platform seam

The engine is 8-bit paletted software rendering. There is no GPU work and no
dependence on `SDL_Renderer` features, so the platform layer is small enough
that SDL becomes a swappable backend rather than a foundation:

```c
bool     plat_init(int w, int h, const char *title);
void     plat_present(const uint8_t *indices, int pitch,
                      const jg_lut *lut);   /* 256-entry RGBA lookup    */
bool     plat_poll(jg_event *out);          /* false when none pending  */
uint32_t plat_ticks_ms(void);
void     plat_quit(void);
```

`jg_lut` is a flat 256-entry RGBA table built once by `palette.c`, which is
where the base-10 offset and index-0 transparency are resolved. Backends
therefore do a straight `lut[index]` with no palette arithmetic of their
own — the offset rule lives in exactly one place, and a new backend cannot
get it wrong.

**No SDL type appears in any header outside `platform/sdl3.c`.** The renderer
hands the backend an *indexed* surface plus a palette and lets the backend
decide how it reaches the screen: a texture upload on desktop, a palette
expansion and `memcpy` on a framebuffer device, whatever the firmware wants
on bare metal. Keeping engine output as indices is also required for
correctness — the fade routine and the remap table at `obj+0x44C` both
operate on palette indices, so an RGBA-producing renderer could not
reproduce a fade.

v1 ships exactly one backend, `sdl3.c`. An `sdl2.c` becomes worthwhile if a
target firmware ships SDL2 and static-linking SDL3 proves annoying; that is
one new file behind the same seam, not a refactor.

### Resource providers

One interface, providers stacked by priority, highest last:

```c
typedef struct {
    bool (*get)(void *ctx, jg_res_type type, uint16_t uid, jg_blob *out);
    void (*close)(void *ctx);
    void *ctx;
} jg_provider;

jg_res *jg_res_open(void);
void    jg_res_push(jg_res *, jg_provider);
bool    jg_res_get(jg_res *, jg_res_type, uint16_t uid, jg_blob *out);
```

Lookup is keyed on **uid**, not resource index, because uid is what the
scripts bind to and what stays stable across containers — resource index 45
is a different image in JUNGBUGD than in JUNGHIPP. A theme keyed on uid
therefore means something; one keyed on index would not.

The container index is ordered by resource index, so `container.c` builds a
uid→index map at open time. uid lives inside each resource's own header:

| type | uid offset | note |
|---|---|---|
| 1 (sprite) | `+0x0E` | 20-byte header; verified against JUNGMAIN res69 = `0x8b14` |
| 7 (audio) | `+0x0A` | 28-byte header, the "serial id" field |

v1 maps types 1 and 7 only. Other types are reachable by index until the
interpreter needs them.

v1 implements a single provider, the `.BIN` one. The directory provider that
makes theming real is the next commit and requires **no change to this
interface** — that is the whole point of defining it now.

### Container reading

Ported directly from `tools/parse7l.py`, whose findings are recorded in
PROJECT.md:

- Header: magic `7L`, `u16` version, slot table at `0xBE` — 9 × `{u32
  offset, u32 size}`. Slot 0 = resource index, slot 4 = name table, slot 5 =
  directory heap, slot 6 = palette.
- Index records are 10 bytes: `{u16 type, u32 offset, u32 size}`.
- **Two address spaces.** Media types (1, 2, 4, 7, 8) use absolute file
  offsets; directory types (9, 10, 11, 13, 14, 15, 16) use offsets relative
  to slot 5's file offset. Both tile exactly in all 13 containers.
- Palette entries are 4 bytes each, first 3 used. Length **varies** by
  container (139–236 entries observed), so nothing may assume 256 or 232.

### Sprite decoding

Type-1 header: `u16 header_size (0x14)`, `u16 width`, `u16 dest_stride`,
`u16 count`, `u16 flags`, `i16 hot_x`, `i16 hot_y`, `u16 uid`, `u32 zero`.

`flags` selects a codec; it does not mean "compressed", since both forms are
compressed:

- `0x8000` — row RLE. `count` is the offset-table entry count, so rows =
  `count − 1`. Table is stored reversed.
- `0x0000` (header flag) — scatter list. `count` is the row count itself and
  there is no offset table. Payload is `{u16 tag|len}` descriptors: `tag =
  word & 0xE000`, `len = word & 0x1FFF`. The tag names the record's codec —
  note that `0x0000` as a *descriptor tag* means something different from
  `0x0000` as the *header flag* above:

  | tag | codec |
  |---|---|
  | `0x0000` | plain bytes, copied verbatim |
  | `0x2000` | byte-run codec |
  | `0x4000` | LZW, width 11 |
  | `0x6000` | LZW, width 11 |
  | `0x8000` | LZW, width 12 |
  | `0xE000` | terminator |

  The LZW is fixed-width MSB-first (dictionary from 256, KwKwK case included).
  **Width and EOI are derived from the tag, not constants**: EOI = `(1 <<
  width) − 1`, so `0x7FF` at width 11 but `0xFFF` at width 12. An LZW
  descriptor's body is one length-prefixed sub-record `{u16 n}{n bytes}` with
  `n == len − 2`. Only `0x6000` appears in shipped sprites (1470 descriptors
  across the 28 backgrounds), but the decoder must handle the whole tag set —
  the re-encoder emits `0x0000` plain records for blocks that fail to compress,
  and a theme asset can carry any tag.

v1 implements **decoding for both paths** — the RLE decoder is smaller than
the LZW one and fully specified, so splitting them across commits costs more
than it saves. Only the scatter path is exercised by the slice; *blitting*
sprites (as opposed to decoding them) is out of scope either way.

### Palette

Pixel value is palette index **+ 10** — the Windows convention reserving
system colours 0–9 and 246–255. Entry = `palette[pixel − 10]`. Verified
across all 13 containers: minimum non-zero pixel is 10 everywhere, maximum
is `len(palette) + 9` in 12 of 13. Index 0 is transparent.

### Vertical slice data flow

`main.c` parses argv → opens the container → takes the **first** type-1
resource with `flags == 0x0000` (JUNGMAIN has two: res69 800×600, res70
640×480; first-match gives res69) → sizes the window from that sprite's
`width` × `count` → `sprite.c` dispatches on flags → `lzw.c` walks the
scatter list into a caller-sized buffer → `palette.c` supplies the palette →
`plat_present` puts it on screen → loop until quit or Escape.

Success: `jungle ~/JUNGLE/JUNGMAIN.BIN` shows the main-menu jungle art in
correct colours.

## Testing

Two tiers, because the repo's evidence culture wants the real corpus and the
licence forbids shipping it.

**Synthetic — always runs, including CI on a clean clone.** Zero shipped
bytes. The engine ships decoders only, no encoders, so these tests get their
encoded inputs two ways: byte arrays written by hand in the test source for
the small cases, and a **test-only** LZW encoder compiled into the test
binary (not into the engine) for round-trip coverage at scale.

- LZW: test-encoder → decoder → assert identity, at each supported code
  width; plus a hand-written stream exercising the KwKwK case and the EOI
  code explicitly.
- RLE: hand-written control-byte sequences covering each opcode form — a
  run, a short literal, a `0xFF NN` literal, end-of-row, end-of-sprite —
  asserting exact decoded pixels.
- Palette: index-to-entry mapping including the base-10 offset, index 0
  transparency, and out-of-range indices.
- Container and sprite readers: malformed inputs — truncated headers,
  offsets past EOF, a scatter list with no terminator, a decode that would
  exceed the destination — each must fail cleanly rather than read or write
  out of bounds.

**Corpus — opt-in, local only.** When `JUNGLE_DATA=/path/to/JUNGLE` is set,
decode all 28 scatter/LZW backgrounds and assert each yields exactly
`dest_stride × count` bytes with a clean terminator. No expected output is
committed in any form. Skipped, not failed, when the variable is unset.

## CI

GitHub Actions. Matrix over ubuntu / macos / windows × gcc / clang / msvc:
configure, build with `-Wall -Wextra -Werror`, run ctest. One additional
Linux job builds with ASan + UBSan and runs the same tests. CI never needs
game files, because only the synthetic tier runs there.

## Error handling

These parsers consume files the engine does not control, so:

- Every reader bounds-checks, and no offset, length or count read from a
  file is trusted before validation.
- The LZW decoder writes into a caller-supplied buffer of known size and
  refuses to exceed it, rather than trusting the header's implied size.
- A scatter decode is **strict on size**: it fails if the walked output is
  not exactly `dest_stride × count` bytes, matching `decode_scatter`'s `want`
  check in `tools/scatter7l.py`. A short or over-long result is a corrupt (or
  incompatible-theme) asset, not something to render partially.
- Failures return a status plus a `jg_error` message. Library code never
  calls `abort()` or `exit()`; only `main.c` decides to stop.

## Out of scope for v1

Script interpreter, blit and dirty-rect pipeline, audio playback, input
beyond quit, the mod directory provider, and any SDL2 or framebuffer
backend. All are unblocked by this scaffold; none are in it.

## Deferred decisions

Recorded so they are not silently assumed later:

1. **Override dimension policy.** When a theme supplies a sprite whose
   dimensions differ from the original, does the engine reject it, letterbox
   it, or accept it and let layout shift? Decide when the directory provider
   is built.
2. **Script overrides.** Deliberately excluded from theming v1. Enabling
   them needs a script assembler (text → type-14 records) before it is
   usable by anyone.
3. **SF2000 feasibility.** Its SoC, toolchain and available memory need
   verifying against current community documentation before it becomes a
   real target. The platform seam is what keeps the option open; nothing
   else in v1 depends on the answer.

## Success criteria

1. `cmake -B build && cmake --build build && ctest --test-dir build` passes
   on a clean clone with no game files present.
2. `jungle <path>/JUNGMAIN.BIN` opens a window showing the main-menu
   background in correct colours.
3. No SDL type appears outside `platform/sdl3.c`.
4. CI green on all three platforms.
