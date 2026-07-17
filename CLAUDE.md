# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## What this project is

Reverse engineering of **Disney's Timon & Pumbaa's Jungle Games** (7th Level, 1995; Win16/NE binaries), with the end goal of a clean, portable rewrite in modern C + SDL. This is an analysis repo, not an app: there is no build/lint/test suite — the "product" is verified knowledge about the binaries and content formats, plus the tools that extract it.

**PROJECT.md is the living findings/roadmap document. Read it first, and update it whenever a finding lands or a roadmap item completes.** It holds the confirmed toolchain fingerprints, the 7L container/sprite format specs, the DOSBox build recipe, and the phase roadmap. Don't re-derive anything recorded there.

Directories `JUNGLE/` (shipped game), `MS/` (period MSVC toolchains), and `borland_cpp_4_5/` exist locally but are **gitignored** (copyrighted originals). Never commit their contents, and never put shipped assets or verbatim decompiled code into the eventual rewrite.

## The two analysis tracks

**1. NE binary pipeline** (repo root) — parses the 5 game binaries (JUNGLE.EXE + JUNGU01/A01/S01/R01.DLL) into `ne_analysis.duckdb`:

- `win_ne.ksy` → Kaitai spec for the Win16 NE format; compiled to `win_ne.py` with `kaitai-struct-compiler --target python --outdir . win_ne.ksy` (rerun after editing the .ksy)
- `schema.py` → shared DuckDB schema (tables: files, segments, resources, exports, entry_points, functions, relocations, pseudocode) + helpers shared across stages (`get_file_id`, `upsert_pseudocode`, `rz` rizin runner)
- `1_parse_to_db.py FILE --db ne_analysis.duckdb` → structural facts via Kaitai (upserts on path+hash; safe to re-run)
- `2_seed_and_decompile.py FILE --db ne_analysis.duckdb` → seeds Rizin with entry points from the DB, runs `aaa` once, batch-decompiles with rz-ghidra `pdg` (slow step)
- `3_review.py --db ne_analysis.duckdb --summary|--export-csv DIR`
- `4_reseed_exe.py FILE --db ne_analysis.duckdb` → recovers functions that `aaa` merged into mega-blobs (JUNGLE.EXE) via a per-address function-local analysis worklist
- `5_relocs_to_db.py FILES... --db ne_analysis.duckdb` → expands NE relocation chains into `relocations` (inter-DLL call graph, far-call seeds)
- `ne_tui.py` → Textual TUI browser (`uv run ne_tui.py --db ne_analysis.duckdb`); self-contained, inlines its own schema copy
- `rizin_work/` → exported functions.json and pseudocode from prior sessions

The existing `ne_analysis.duckdb` already contains full analysis of all 5 binaries (1,542 pseudocode rows, 252 named exports incl. JUNGR01's real API names like RESEXPANDBITMAP). Query it (`duckdb ne_analysis.duckdb`) instead of re-running the pipeline.

**2. 7L content format** (`tools/`) — the game's 12 `.BIN` scene containers:

- `tools/parse7l.py info FILE.BIN | extract FILE.BIN OUTDIR` → container structure + raw resource/palette extraction
- `tools/render7l.py FILE.BIN OUTDIR [maxsprites]` → renders type-1 RLE sprites to PNG (format solved, verified against the engine's own decoder)
- `tools/7l.ksy` → Kaitai spec of the container + sprite format

Container outer structure and sprites are done; the biggest open item is the directory/command stream (scene script) semantics — see PROJECT.md Phase 2.

## Ad hoc analysis commands

- Rizin one-liners on the binaries: `rizin -qc '<cmds>' JUNGLE/JUNGLE.EXE` (rizin supports NE; use `e asm.bits=16` when seeking into raw 16-bit code)
- Period compiler runs happen under headless DOSBox (`SDL_VIDEODRIVER=dummy dosbox -conf <conf>`); wine here cannot run Win16. The matching toolchain is **MS VC++ 1.0 Pro** at `MS/vc10pro/MSVC10P/` (flags `/AM /GA /Ox`, LINK 5.50). The full recipe with lib-list and `/BATCH` gotchas is in PROJECT.md — follow it exactly; LINK hangs without `/BATCH`.
