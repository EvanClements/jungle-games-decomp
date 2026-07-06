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
| `JUNG*.BIN` (12 files, ~60 MB) | Game content archives, 7th Level container format, magic `7L` (`37 4C 1E 01 02 00...`). One per scene/minigame: MAIN, INT1/INT2 (intros), OPTS, SCOR, CRED, PRTY + minigames HIPP (Hippo Hop), BUGD (Bug Drop), BURP (Burper), PINB (Pinball), SHOT (Slingshooter) |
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
- [ ] Put the repo under git (currently not a git repository)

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

- [ ] Reverse the `7L` .BIN container: directory structure, entry types, compression
- [ ] Write an extractor tool (modern C or Python) for .BIN archives
- [ ] Decode image/sprite format (Sprite Library gives the in-engine view of it)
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
