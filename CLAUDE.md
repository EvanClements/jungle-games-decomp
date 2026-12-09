# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## What this project is

Reverse engineering of **Disney's Timon & Pumbaa's Jungle Games** (7th Level, 1995; Win16/NE binaries), with the end goal of a clean, portable rewrite in modern C + SDL. This is an analysis repo, not an app: there is no build/lint/test suite — the "product" is verified knowledge about the binaries and content formats, plus the tools that extract it.

**PROJECT.md is the living findings/roadmap document. Read it first, and update it whenever a finding lands or a roadmap item completes.** It holds the confirmed toolchain fingerprints, the 7L container/sprite format specs, the DOSBox build recipe, and the phase roadmap. Don't re-derive anything recorded there.

Directories `JUNGLE/` (shipped game), `MS/` (period MSVC toolchains), and `borland_cpp_4_5/` exist locally but are **gitignored** (copyrighted originals). Never commit their contents, and never put shipped assets or verbatim decompiled code into the eventual rewrite.

## The two analysis tracks

**1. NE binary pipeline** (repo root) — parses the 5 game binaries (JUNGLE.EXE + JUNGU01/A01/S01/R01.DLL) into `ne_analysis.duckdb`:

- `microsoft_ne.ksy` → Kaitai spec for the Win16 NE format; compiled to `microsoft_ne.py` with `kaitai-struct-compiler --target python --outdir . microsoft_ne.ksy` (rerun after editing the .ksy)
- `schema.py` → shared DuckDB schema + cross-stage helpers (`get_file_id`, `upsert_pseudocode`, `rz`/`rz_failure_reason` rizin runners). Two table families, both declared here:
  - **pipeline** (`PIPELINE_TABLES`): files, segments, resources, exports, entry_points, functions, pseudocode, relocations — machine-derived, rebuildable by re-running stages 1–5
  - **findings** (`FINDINGS_TABLES`, `create_findings_schema`): stream_tag_ops/_sizes, stream_expr_tokens, stream_builtins, dll_export_notes, jump_table_787c/_7698/_79d3, branch_map_12e3b, function_name_candidates, false_positive_functions — **hand-derived, no script regenerates them**
- `1_parse_to_db.py FILE --db ne_analysis.duckdb` → structural facts via Kaitai (upserts on path+hash; safe to re-run)
- `2_seed_and_decompile.py FILE --db ne_analysis.duckdb` → seeds Rizin with entry points from the DB, runs `aaa` once, batch-decompiles with rz-ghidra `pdg` (slow step)
- `3_review.py --db ne_analysis.duckdb --summary|--export-csv DIR|--export-findings DIR|--import-findings DIR`
- `4_reseed_exe.py FILE --db ne_analysis.duckdb` → recovers functions that `aaa` merged into mega-blobs (JUNGLE.EXE) via a per-address function-local analysis worklist
- `5_relocs_to_db.py FILES... --db ne_analysis.duckdb` → expands NE relocation chains into `relocations` (inter-DLL call graph, far-call seeds)
- `ne_tui.py` → Textual TUI browser (`uv run ne_tui.py --db ne_analysis.duckdb`); self-contained, inlines its own schema copy
- `rizin_work/` → exported functions.json and pseudocode from prior sessions

The existing `ne_analysis.duckdb` already contains full analysis of all 5 binaries (1,542 pseudocode rows, 252 named exports incl. JUNGR01's real API names like RESEXPANDBITMAP). Query it (`duckdb ne_analysis.duckdb`) instead of re-running the pipeline.

**The .duckdb file is gitignored, so the findings tables are committed as CSV under `findings/`.** After any session that inserts or edits rows in a findings table, snapshot it — otherwise the work exists only in an untracked file:

```bash
python3 3_review.py --db ne_analysis.duckdb --export-findings findings/
```

**2. 7L content format** (`tools/`) — the game's 12 `.BIN` scene containers:

- `tools/parse7l.py info|extract|dir|dis|res FILE.BIN [...]` → `info` container structure, `extract` raw resource/palette dump, `dir` linear command-stream walk, `res` framing of directory-space resources (types 9/10/11/13/15/16), `dis` branch-following script disassembly **per type-14 resource** (the main script-analysis tool — 100% accounted, 0 stops; `--res N` for one resource, `--quiet` for totals)
- `tools/render7l.py FILE.BIN OUTDIR [maxsprites]` → RGBA **previews** of type-1 sprites (for looking at; bakes the palette in, so it cannot round-trip). Also holds `encode_row`/`encode_sprite`, the recovered original RLE encoder, and `PALETTE_BASE` (pixel value = palette index + 10)
- `tools/scatter7l.py` → scatter-list walker + the container's fixed-width LZW codec (both directions), used by type-1 sprites whose header flags are `0x0000` — the flag picks a codec, it does not mean "uncompressed"
- `tools/builtin_usage.py DIR` → census of engine-builtin call sites. The RPN `callfn` token does not carry the builtin id (it is a value pushed below the args), so this emulates the operand stack to attribute every call site; `--sites ID` lists them. A non-zero `unknown` count means the stack model drifted from the VM at `1008:1bf2`
- `tools/audio7l.py FILE.BIN OUTDIR [maxsounds]` → decodes type-7 audio (28-byte header + 4-bit IMA ADPCM) to WAV; solved, verified against JUNGA01's decoder at `0x4590`. Also holds `encode_adpcm`
- `tools/assets7l.py export FILE.BIN OUTDIR` → the **archival** export: paletted (colour-type-3) PNGs preserving the palette index per pixel, WAVs, and one `manifest.json` per container with palette + uid/stride/hot spot/priority
- `tools/oracle_objects.py --container FILE.BIN [--fields] [--watch MS]` → the live oracle's Sprite object table: finds the context segment by the container palette at `ctx+0x462` through the **Lua sandbox** (`/script/load`+`/script/start`; the REST linear memory route wedges a running guest), then reports `ctx+0x87C` (count), the u16 list and optionally each entry's words. `--fields` is exploratory — the count and offsets are the solid part. This is how "does this object exist yet?" was answered for the Bug Drop card
- `tools/ne_entry.py MODULE [--ordinal N | --offset 0xNNNN | --imports IMPORTER...]` →
  a Win16 module's **entry table** through the pipeline's own `microsoft_ne.py`: ordinal ↔
  `segment:offset` in both directions, with the name tables joined (`WEP` = ordinal 1, so
  `S_00k` = ordinal k+1) and a prologue check on every record. `--imports` lists which
  ordinals another image actually fixes up, i.e. the **reachable** export surface — the
  answer to "is this plausible function ever called?". This is how `1000:1514` became
  `S_007`, and how `S_007` was shown to be dead (`findings/sprite_object_struct.md`)
- `tools/dbx_segmap.py --module 'C:\\JUNGLE\\JUNGS01.DLL' [--high]` → a Win16 module's
  **segment map**: parse the module's in-memory NE header copy (each segment entry carries
  the selector the loader gave it, +0x08/10-byte entries) and join it with `EXEC SELINFO`,
  so one command yields every segment's selector/base/limit -- code *and* data. The
  technique is `moralrecordings/win16-debug`'s `get_segtable.py`, re-implemented without
  its `mrcrowbar` dependency; `--high` also dumps the `0x80000000` mirror where the Win16
  heap lives (`findings/debugger.md` 3j)
- `tools/dbx_bank.py --dumpdir DIR [--reuse] [--instantiated]` → the live object table read
  from the `0000:` **physical** dumps: finds the sprite context by the container palette (not
  by a module base), verifies `DGROUP:0x44 == ctx_off`, decodes the list, and prints every
  object with its group key, rect and flags. The handle→uid join needs the descriptor bank,
  whose `DGROUP:0x10A4` route does not reproduce on this content, so that column reports
  `--` and the tool says why (`findings/debugger.md` 3j)
- `tools/dbxy_ctx.py --container FILE.BIN [--ctx ADDR] [--ldt] [--check-hooks] [--watch MS --seconds S] [--resume]` → the same object table, read from the **DOSBox-X debugger** instead of the oracle (no 1 MB ceiling, no Lua sandbox): it breaks, dumps RAM through the GDT flat selector `28:`, finds `ctx` by the container palette at `ctx+0x48A`, validates `end == base + 2*count`, and reports the count, the list, the three app-installed hook far pointers and the covering LDT selector. `--watch` re-samples on one connection (BREAK → 0x900 read → RUN), which is how a whole boot is traced. Stop `dbxy_debug.py` first -- the engine is the debugger's TCP client and reconnects. Measured: menu 51/52, the Bug Drop pre-roll 22, F1's card 26 (`findings/debugger.md` 3e-3g)
- `tools/player_shot.py --scene FILE.BIN [--ms 1200] [--out PNG] [--compare]` → runs the **SDL player** (`build/jungle`) on a private 640x480 Xvfb display, grabs the window with ImageMagick `import` and inverts it back to palette indices, so the frame can go through `compare_frames.py --engine-frame`. This is the only check of the present path (palette LUT, texture upload, window size, audio pump); `--compare` finds the best `jg_dump_frame` tick and ctest's `player_gate` requires ≥95 %. The inversion uses the container palette verbatim (`jg_palette_build`), **not** the DAC's `expand6` that device captures need
- `tools/roundtrip7l.py FILE.BIN... [--only sprites|audio] [--via-png]` → round-trip verification. Reports `lossless` (gated at 100%, non-zero exit otherwise) separately from `byte-exact`. **Re-run after touching any converter.** Current: type 1 11,506/11,506 lossless / 62.99% byte-exact; type 7 628/628 both
- `tools/mssexpand.py IN OUT` → expand a Microsoft **SZDD** container (the Windows 3.1
  `*.DR_`/`*.38_` media files). Handles both header lengths: the documented 13-byte
  one and the 14-byte variant on the 3.1 disks (`SNDBLST.DR_`), chosen by checking
  that the result is an `MZ`/`NE` image at the size the header claims. Used by
  `tools/oracle.sh snd` to install the guest's Sound Blaster wave driver
  (`findings/oracle.md`, "the guest's wave driver")
- `tools/7l.ksy` → Kaitai spec of the container + sprite format

Container outer structure and sprites are done; the biggest open item is the directory/command stream (scene script) semantics — see PROJECT.md Phase 2.

## Ad hoc analysis commands

- Rizin one-liners on the binaries: `rizin -qc '<cmds>' JUNGLE/JUNGLE.EXE` (rizin supports NE; use `e asm.bits=16` when seeking into raw 16-bit code)
- Period compiler runs happen under headless DOSBox (`SDL_VIDEODRIVER=dummy dosbox -conf <conf>`); wine here cannot run Win16. The matching toolchain is **MS VC++ 1.0 Pro** at `MS/vc10pro/MSVC10P/` (flags `/AM /GA /Ox`, LINK 5.50). The full recipe with lib-list and `/BATCH` gotchas is in PROJECT.md — follow it exactly; LINK hangs without `/BATCH`.
