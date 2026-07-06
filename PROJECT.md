# Jungle Games Decompilation — Project Notes

*Living document. Update as findings land. Started 2026-07-06.*

## What this is

Reverse engineering of **Disney's Timon & Pumbaa's Jungle Games** (7th Level, 1995;
Windows 3.1, 16-bit) with the end goal of a **clean, portable rewrite in modern C + SDL**.

The shipped game lives in `JUNGLE/`. It is built on 7th Level's in-house engine
(the EXE identifies itself as "Runtime Player 1.2 (C) Copyright 1995 7th Level, Inc.").

## Findings

### Original toolchain — CONFIRMED

The game was built with **16-bit Microsoft Visual C++ 1.0** (C/C++ 8.00,
Segmented Executable Linker 5.50), **not** Borland C++ 4.5 as first suspected.
Verified empirically by building test programs under DOSBox and comparing binaries.

Evidence:

| Fingerprint | Game binaries | Notes |
|---|---|---|
| NE header linker stamp | 5.50 | = MS Segmented Linker 5.50 (VC++ 1.0). Our VC1.0 test build reproduces it exactly; VC1.52c stamps 5.60 |
| CRT error table | `R6000`–`R6021` strings | Microsoft crt0msg, statically linked; byte-identical to our VC1.0/VC1.52c builds |
| FP emulation | imports `WIN87EM` | Microsoft's FP emulator DLL (Borland used its own) |
| Entry code | `33 ed 55 9a ...` | MSC Win16 crt0; matches VC1.0 **medium/large-model** crt0 byte-for-byte (see below) |
| Borland artifacts | none | zero Borland RTL strings anywhere |

Additional detail:

- **Memory model: medium or large (far code).** JUNGLE.EXE's crt0 uses far calls
  (`9a`) on its exit paths; matches our `/AM` and `/AL` builds exactly
  (jump displacements `74 ec` / `72 e2`), not `/AS`.
- **UNINSTAL.EXE stamps 5.60** → built with VC++ 1.5x (LINK 5.60), separate from the game.
- Compile flags to start from when matching: `/AM /GA /Ox` (model TBD medium vs large).

### Shipped binaries (`JUNGLE/`)

| File(s) | Role |
|---|---|
| `JUNGLE.EXE` | 7th Level "Runtime Player 1.2" — engine host (116 KB) |
| `JUNGU01.DLL` | Utils Library 1.2 — has the CRT + WIN87EM; other DLLs import it |
| `JUNGA01.DLL` | Audio Library 2.2 |
| `JUNGS01.DLL` | Sprite Library 1.2 |
| `JUNGR01.DLL` | Resource Library 1.2 |
| `JUNG*.BIN` (12 files, ~60 MB) | Scene containers, 7th Level `7L` format — **structure decoded, see below**. One per scene/minigame: MAIN, INT1/INT2 (intros), OPTS, SCOR, CRED, PRTY + minigames HIPP (Hippo Hop), BUGD (Bug Drop), BURP (Burper), PINB (Pinball), SHOT (Slingshooter) |
| `JUNGLE.DIB` | splash bitmap |
| `HYENA.TTF/.FOT` | game font |
| `UNINSTAL.EXE`, `README.ICO` | installer leftovers |

All five game binaries: Windows 3.1 NE format, GUI, imports limited to
KERNEL/USER/GDI/MMSYSTEM/TOOLHELP + each other. No version resources.

### Build environment (working, in `MS/`)

- **`MS/vc10pro/MSVC10P/`** — VC++ 1.0 **Professional**, reassembled from 20 floppy
  images (SZDD-expanded). Has the optimizing backend (`C23216.EXE`). **This is the
  matching toolchain.**
- `MS/vc10/MSVC10/` — VC++ 1.0 Standard (14 disks). Quick backend (`Q23.EXE`) only;
  superseded by Pro.
- `MS/vc152c/iso/MSVC15/` — VC++ 1.52c, runs directly from ISO tree. Wrong linker
  stamp (5.60) for the game, but useful as a second compiler for sanity checks.
- `MS/vc10nt/` — VC++ 1.0 for Windows NT. 32-bit only, cannot target Win16. Dead end.
- Test builds + working invocations: `MS/test/` (1.52c), `MS/test10/` (1.0 Std),
  `MS/test10p/` (1.0 Pro).

Recipe (headless DOSBox; dosbox is installed, wine cannot run Win16 here):

```
# dosbox conf: [cpu] core=dynamic, cycles=max; [dosbox] memsize=63
# autoexec:
mount c <...>/MS
SET PATH=C:\VC10PRO\MSVC10P\BIN
SET INCLUDE=C:\VC10PRO\MSVC10P\INCLUDE
SET LIB=C:\VC10PRO\MSVC10P\LIB
cl /nologo /AM /GA /Ox /c FILE.C
LINK /NOI /NOD /BATCH FILE.OBJ,FILE.EXE,NUL,MLIBCW+MLIBFPW+WIN87EM+LIBW+NOQWIN,FILE.DEF
```

Gotchas: no VC1.0 disk ships the combined libs (`SLIBCEW` etc.) — SETUP created them
at install time from model + math + WIN87EM libs, hence the explicit lib list.
`NOQWIN.LIB` satisfies the crt0's QuickWin stubs. Always pass `/BATCH` or LINK
hangs on an interactive prompt under DOSBox. Run dosbox with `SDL_VIDEODRIVER=dummy`.

### 7L container format (decoded 2026-07-06; parser: `tools/parse7l.py`)

Each `.BIN` is one scene: a header, a flat resource heap, then metadata sections
at the end. Layout (all little-endian):

```
0x000  "7L", u16 version (0x011E in all files), u32 = 2
0x054  u32 = 2
0x060  u32 directory size (duplicates slot 5's size)
0x0BE  9 x {u32 file_offset, u32 size} section slots, in file order:
       [0] resource index  [3] small table (TBD, not always present)
       [4] name table      [5] directory/command stream   [6] palette
0x110  resource heap start
```

- **Resource index**: N × `{u16 type, u32 offset, u32 size}`; offsets relative to
  0x110; entries are contiguous and end exactly at the index's own position.
  Confirmed on all 12 files (279 resources in OPTS … 7,110 in HIPP).
- **Name table**: NUL-separated strings — WIN.INI profile keys
  (`Timon and Pumbaa's Jungle Games.HippoHop`), printf formats, key names.
  (This table is also where the game title is spelled out.)
- **Palette**: `{u8 r,g,b,0}` × ~236 entries (256 minus the 20 Windows system
  colors — classic Win3.1 palette discipline). Per-scene palettes.
- **Directory/command stream**: tagged records, *not* a passive directory —
  tag 0x4C records are variable-length with explicit lengths; tag 0x3B records
  are fixed 10 bytes with a resource-ID field; contains inter-scene references
  by filename (`jungmain.bin`, …). Almost certainly the scene script that
  Runtime Player interprets. **Semantics TBD** — biggest open reversing item.
- **Resource types** observed: **1** = RLE sprites — **fully decoded and
  verified** (118/118 sprites in OPTS render clean; see below);
  **7** = large high-entropy blobs (audio, likely compressed/ADPCM);
  **14** = misc structs (resource #0 is always a scene descriptor w/ dimensions,
  e.g. 800×600 for credits); **9/10/13/15** = small-alphabet byte streams
  (text in custom encoding, or sequence data — TBD); 4/11/16 appear only in
  minigame files.

### Sprite format (type 1) — SOLVED (tools/render7l.py, spec in tools/7l.ksy)

Sprite objects may start mid-chunk and span consecutive index chunks
(reassemble the stream before parsing). Layout:

```
20-byte header: u16 0x0014, u16 width, u16 dest_stride, u16 count,
                u16 flags=0x8000, i16 hot_x, i16 hot_y, u16 uid, u32 0
count × u16   : cumulative row-end offsets, stored in REVERSE row order,
                relative to table start (last entry == table size).
                Stored rows = count − 1.
row data      : RLE per row; every row decodes to exactly `width` px:
                  0x00        end of row (2nd consecutive 00 = end sprite)
                  0x01..0x7F  run: c copies of next byte
                  0x80..0xFE  literal run of (0xFF − c) bytes
                  0xFF NN     literal run of NN bytes
                Transparent = runs of pixel 0.
```

**Grammar verified against the original engine decoder** — JUNGR01.DLL file
offset 0xBC0 (reached via `RESEXPANDBITMAP` → dispatcher at 0x1D5A → stream
reader 0xCAA): every branch matches (`xor cl,0xFF` for literal counts, 0xFF
escape → explicit count byte, `rep stosw` runs). The header's third word is
the **destination stride** (decoder adds `stride − width` per row end), and
flags bit 15 means "compressed" — the engine expands sprites in place and
clears the bit (decompress-once cache).

The sprite `uid` fields ascend across the container and are the IDs the
directory/script stream references.

### Static-analysis database: `ne_analysis.duckdb`

DuckDB database with prior NE analysis of all 5 binaries: `segments`,
`entry_points`, `exports` (incl. 252 named exports from nonresident name
tables), `functions`, `pseudocode` (1,542 rows), `resources`, plus worked
notes (`jump_table_787c`, `branch_map_12e3b`). Highlights: JUNGR01's real
API names (RESOPENFILE, RESLOADRESOURCE, RESEXPANDBITMAP, RESLOADPALETTE,
RESLOADNAMETABLE, RESCREATEWAVEEVENT, …) map directly onto the 7L sections;
JUNGS01/JUNGA01/JUNGU01 export by ordinal only (S_/A_/U_ prefixes).
Use this as the starting point for Phase 1 instead of re-deriving.

### Dead ends / red herrings

- `borland_cpp_4_5/` is Disk 1 only (installer, no compiler) — and irrelevant anyway,
  since the game is MSVC-built. Its `.PAK` files use Borland's `DS\0Z` install
  compression (no Linux extractor known).

## Roadmap to a modern C + SDL rewrite

### Phase 0 — Provenance (done)

- [x] Identify compiler/linker of shipped binaries (MS VC++ 1.0, LINK 5.50)
- [x] Determine memory model (medium/large — far code; pin down M vs L later)
- [x] Assemble working period toolchain under DOSBox (VC1.0 Pro)
- [x] Rule out Borland C++ 4.5
- [x] Put the repo under git (originals + toolchains gitignored)

### Phase 1 — Static analysis of the engine

- [ ] Dump full NE metadata for all 5 binaries: segments, exported/imported entry
      points, relocations (rizin handles NE; scripts > screenshots)
- [ ] Name the inter-DLL API surface: JUNGU01/A01/S01/R01 exports and who calls what
      (the DLL layering — U at the bottom, A/S/R above, EXE on top — mirrors a clean
      engine architecture worth preserving in the rewrite)
- [ ] Disassemble + annotate JUNGLE.EXE (Runtime Player): main loop, message pump,
      script/scene dispatch
- [ ] Identify how the player loads and interprets `.BIN` content (keys: file I/O
      calls, `7L` magic checks)
- [ ] Decide matching-decomp depth: full matching source vs. behavioral reference
      only (matching gives certainty; behavioral is faster to a playable port)

### Phase 2 — Content formats (can run in parallel with Phase 1)

- [x] Reverse the `7L` .BIN container outer structure (header, index, heap,
      names, palette) — done; see format section above
- [x] Write an extractor tool for .BIN archives (`tools/parse7l.py` — raw
      resource + palette extraction working)
- [x] Decode image/sprite format (type 1) — solved & verified (118/118 OPTS
      sprites render; `tools/render7l.py`); Kaitai spec in `tools/7l.ksy`.
      Remaining niggles: meaning of header field B; objects mid-chunk scan
- [ ] Decode the directory/command stream (tags 0x4C, 0x3B, …) — scene script
      semantics; cross-reference with JUNGLE.EXE disassembly (Phase 1)
- [ ] Identify types 9/10/13/15 (small-alphabet streams) and 4/7/11/16
- [ ] Decode audio format(s) (Audio Library 2.2; MMSYSTEM import suggests WAV/MIDI)
- [ ] Decode animation/scene/script data driving each minigame
- [ ] Converters: assets → open formats (PNG/WAV/JSON) for the rewrite, with
      byte-exact round-trip tests against originals

### Phase 3 — Rewrite scaffold

- [ ] Choose SDL version (SDL3 recommended for a new codebase) and C standard (C11/C17)
- [ ] Repo layout: `engine/` (player + 4 library equivalents), `tools/` (extractors),
      `assets/` pipeline, `docs/`
- [ ] CMake (or similar) cross-platform build; CI for Linux/Windows/macOS
- [ ] Core loop: timing, event handling, 640×480 palettized rendering path
- [ ] Reimplement the four libraries against their documented API surface:
      Utils → platform/FS/memory; Resource → .BIN loading; Sprite → blitting,
      dirty rects, palette; Audio → mixer
- [ ] Runtime Player equivalent: scene/script interpreter running the original
      (converted) content

### Phase 4 — Game correctness

- [ ] Boot to main menu with original converted assets
- [ ] Each minigame playable: Hippo Hop, Bug Drop, Burper, Jungle Pinball, Slingshooter
- [ ] Intro/credits/options/score screens
- [ ] Side-by-side verification vs. original under DOSBox-with-Win3.1 or 86Box
      (input-scripted comparisons where feasible)
- [ ] Cleanup: no 16-bitisms, no undefined behavior, runs at arbitrary resolutions/
      refresh rates; document divergences from original behavior

### Open questions

- Medium vs. large model — check how game code (not crt0) handles data pointers.
- Does JUNGLE.EXE embed a script VM (TopGun-style authoring runtime) or is game
  logic native C in the EXE? Determines how much of Phase 3 is "interpreter"
  vs. "port the C".
- Legal: rewrite must be clean (no shipped assets in repo, no decompiled code
  verbatim); assets stay user-supplied from an original copy.
