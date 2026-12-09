# Jungle Games — decompilation and C11/SDL3 rewrite

Reverse engineering of 7th Level's *Jungle Games* (1995, Win16) and a
behavioral rewrite of its runtime in C11 + SDL3. The game logic ships as
bytecode in the `.BIN` containers, so the rewrite reimplements the
interpreter, its 114 builtins, and the sprite/audio libraries rather than
porting native code.

Two halves of the repo:

- **Analysis pipeline** — Kaitai NE parser + Rizin/rz-ghidra → DuckDB, plus
the 7L content tools in `tools/` (containers, sprites, audio, script disassembler).
- **Engine rewrite** — `engine/`, a dependency-free C11 library plus an
  optional SDL3 player.

Current status, done/open checklist: **`TODO.md`**. Detailed reverse-engineering
findings: **`PROJECT.md`**.

## Repository layout

| Path | Contents |
|---|---|
| `engine/` | C11 rewrite: `src/res/` (container, sprite, audio, palette, blit, plus `json`/`png`/`assets` for the converted-asset manifest), `src/script/` (record executor, expression VM, runtime, scene), `src/platform/sdl3.c`, `tests/` (including `assets_gate.py`, which requires the manifest render to be byte-identical to the container render), `tools/dump_frame.c` (headless `jg_dump_frame`, `--assets DIR`) and `tools/dump_audio.c` (headless `jg_dump_audio`, the audio half of the asset gate) |
| `tools/` | 7L tooling: `parse7l.py` (info/extract/dir/dis), `render7l.py`, `assets7l.py` (converted media: PNG+WAV+manifest), `pack7l.py` (script pack: the 7L layer with the media stripped), `audio7l.py`, `roundtrip7l.py`, `scatter7l.py`, `builtin_usage.py`, `compare_frames.py` (engine vs original frame diff), `player_shot.py` (the real SDL player on a private Xvfb display, inverted back to palette indices), `pose_match.py` (which animation pose a capture shows), `dbxy_debug.py` (drive the DOSBox-X fork's built-in debugger: breakpoints, stops, register/memory dumps -- `findings/debugger.md`), `dbxy_ctx.py` (the live Sprite-context object count on that instrument: dumps RAM through the flat selector `28:` and finds `ctx` by its palette -- the debugger-side twin of `oracle_objects.py`), `x11_input.py` (absolute pointer/click/key input on a private X display via XTest), Kaitai spec `7l.ksy` |
| `findings/` | Hand-derived tables snapshotted as CSV/Markdown (durable source of truth) |
| `1_parse_to_db.py` … `5_relocs_to_db.py` | NE analysis stages → `ne_analysis.duckdb` |
| `schema.py` | DuckDB schema, including the findings tables |
| `.devcontainer/` | x86_64 Linux build/test container |
| `docs/superpowers/` | Design docs and per-task plans for the rewrite |

## Building and testing the engine

Requirements: CMake ≥ 3.20 and a C11 compiler (gcc or clang). SDL3 is
optional — it only enables the `jungle_player` executable; without it you
get the library and the full test suite.

```bash
cmake -S engine -B build            # add -G Ninja if you have it
cmake --build build
ctest --test-dir build --output-on-failure
```

The corpus tests (`test_corpus`, `test_scene`, `test_audio`,
`test_walk_corpus`, `oracle_menu`) self-skip unless `JUNGLE_DATA` points at a
directory holding the original `.BIN` files. Those files are copyrighted and
are not in this repo:

```bash
export JUNGLE_DATA=/path/to/JUNGLE
export PATH="$PWD/tools:$PATH"
# optional: golden traces for the C-vs-Python walk equivalence test
mkdir -p "$JUNGLE_DATA/traces"
for f in "$JUNGLE_DATA"/*.BIN; do
  python3 tools/parse7l.py dis --trace --quiet "$f" > "$JUNGLE_DATA/traces/$(basename "$f").trace"
done
# optional: the oracle gate also needs a captured frame of the original
# (copyrighted; capture recipe in findings/oracle.md)
export JUNGLE_ORACLE_REF=/path/to/JUNGMAIN_menu.raw.bin
ctest --test-dir build --output-on-failure
```

`test_scene` asserts, for all 13 containers, that the interpreter raises no
faults (failed records, expression underflows, step-cap loops, nesting) and
pins the per-container script-call and object counts. `oracle_menu` runs the
frame comparison below and fails when menu agreement drops below the pinned
floors -- it is the only test that measures the rewrite against the original.

### Comparing the engine against the original

`tools/oracle.sh` stands the reference environment up from scratch -- Windows
3.1 installed from the shipped floppies, the game copied in, headless under
dosbox-automation, driven over its REST API:

```bash
./tools/oracle.sh prep        # extract media, merge the install source, write the config
./tools/oracle.sh install     # unattended Windows 3.1 setup (answer file, ~1 min)
./tools/oracle.sh snapshot    # cache C: so later spins are a restore
./tools/oracle.sh run         # cold boot + launch the game, wait for VESA 0x101
./tools/oracle.sh capture     # save reference frames (PNG + raw + info/text)
./tools/oracle.sh verify      # diff the engine against the capture
./tools/oracle.sh doctor      # what is present, what is missing
```

Everything it creates stays in `$ORACLE_DIR` (`~/.cache/jungle-oracle`), never
in the repo; the S3 256-colour driver is the one input it cannot fetch (the
game refuses to start on Windows' own VGA driver) -- drop the archive in
`ORACLE_DRIVER` once, run `driver`, and `snapshot`. Recipe and gotchas:
`findings/oracle.md`.

`jg_dump_frame` renders one scene to a raw indexed frame without SDL, and
`tools/compare_frames.py` diffs it against a frame captured from the original
game:

```bash
cmake --build build --target jg_dump_frame
python3 tools/compare_frames.py \
    --container "$JUNGLE_DATA/JUNGMAIN.BIN" \
    --reference /path/to/JUNGMAIN_menu.raw.bin \
    --diff-png /tmp/menu_diff.png
```

`tools/pose_match.py` then says *which pose* is on screen, per type-15 frame
bank (a correct pose scores 100.00% of its painted pixels):

```bash
python3 tools/pose_match.py "$JUNGLE_DATA/JUNGMAIN.BIN" \
    --reference /path/to/JUNGMAIN_menu.raw.bin --top 3
```

It reports coverage, exact positional agreement, palette-index overlap, a
per-tile layout report, and the largest **clusters** of wrong-index pixels
(`--clusters N`, connected regions with their box and dominant reference
palette entries -- a big solid cluster is an absent or frozen sprite, not
noise). `--ticks`/`--mouse` drive the scene before rendering and
`--min-coverage`/`--min-match` make it exit non-zero for gating. The
centred 7L world origin and the tag-0x06 page backdrop
(`findings/scene_viewport.md`) are applied automatically, as the player does;
`--no-viewport` reproduces the pre-viewport placement and `--ticks N` drives
the scene's animations.

### Dev container (linux/amd64)

`.devcontainer/` builds Debian trixie with gcc/clang, CMake, Ninja, gdb,
valgrind, Python 3 and SDL3, then configures, builds and runs the tests on
create. With the Dev Containers extension this is just *Reopen in Container*.
By hand:

```bash
docker build --platform linux/amd64 -t jungle-decomp-dev .devcontainer
docker run --rm -it --platform linux/amd64 \
  -v "$PWD:/workspaces/jungle-games-decomp" -w /workspaces/jungle-games-decomp \
  jungle-decomp-dev bash .devcontainer/setup.sh
```

## Analysis pipeline

Parses a Win16 NE executable (or DLL) with your `microsoft_ne.ksy` Kaitai spec,
stores every structural fact (segments, resources, exports, entry points) in
a DuckDB database, then uses that data to seed Rizin + rz-ghidra for batch
decompilation — also stored back in the same database for easy SQL review.

## One-time setup

```bash
# 1. Kaitai Struct compiler (generates the Python parser from your .ksy)
#    Easiest: download the standalone compiler release for your OS
#    https://github.com/kaitai-io/kaitai_struct_compiler/releases
#    Or via package manager:
sudo apt install kaitai-struct-compiler     # Debian/Ubuntu
brew install kaitai-struct-compiler         # macOS

# 2. Python runtime library Kaitai-generated parsers depend on
pip install kaitaistruct duckdb --break-system-packages

# 3. Rizin + rz-ghidra
sudo apt install rizin
rz-pm init
rz-pm install rz-ghidra

# 4. Compile your .ksy to a Python module (run once, or whenever microsoft_ne.ksy changes)
kaitai-struct-compiler --target python --outdir . microsoft_ne.ksy
# This produces microsoft_ne.py in the current directory
```

## Usage

```bash
# Stage 1: parse the binary's structure into DuckDB
python3 1_parse_to_db.py GAME.EXE --db ne_analysis.duckdb

# You can run stage 1 against every file you have — EXE, DLLs, and any
# resource .BIN files once you've written a ksy for those too. Each file
# gets its own row in the `files` table so everything stays queryable
# together.
python3 1_parse_to_db.py SOUND.DLL  --db ne_analysis.duckdb
python3 1_parse_to_db.py GFX.DLL    --db ne_analysis.duckdb

# Stage 2: seed Rizin with known entry points from DuckDB, run aaa once,
# batch-decompile every discovered + seeded function, store pseudocode back
python3 2_seed_and_decompile.py GAME.EXE --db ne_analysis.duckdb

# Stage 3: review / export
python3 3_review.py --db ne_analysis.duckdb --summary
python3 3_review.py --db ne_analysis.duckdb --export-csv ./review/

# Stage 4 (optional): recover functions that rizin's aaa merged into
# mega-blob regions (notably JUNGLE.EXE) — worklist of per-address
# function-local analysis that also harvests call targets as new seeds
python3 4_reseed_exe.py JUNGLE/JUNGLE.EXE --db ne_analysis.duckdb

# Stage 5: expand per-segment NE relocation chains into the `relocations`
# table (inter-DLL call graph: every import/internal-ref fixup site)
python3 5_relocs_to_db.py JUNGLE/*.EXE JUNGLE/*.DLL --db ne_analysis.duckdb
```

The 7L content-format tools (scene containers, sprites) live in `tools/` —
see `tools/parse7l.py` / `tools/render7l.py` docstrings and PROJECT.md:

```bash
python3 tools/parse7l.py info    JUNGLE/JUNGOPTS.BIN   # slots, heap, types
python3 tools/parse7l.py extract JUNGLE/JUNGOPTS.BIN OUTDIR
python3 tools/parse7l.py dir     JUNGLE/JUNGOPTS.BIN [MAXRECS]  # linear walk
python3 tools/parse7l.py dis     JUNGLE/JUNGOPTS.BIN [MAXRECS]  # branch-following
python3 tools/render7l.py        JUNGLE/JUNGOPTS.BIN OUTDIR [MAXSPRITES]
```

## Why DuckDB

- Zero server setup — it's a single file, like SQLite, but with much nicer
  analytical SQL (window functions, easy CSV/Parquet export) for exactly the
  kind of ad hoc "show me every unresolved import" querying this project
  needs.
- You can open `ne_analysis.duckdb` directly in DBeaver, or just use the
  `duckdb` CLI, to browse results without writing any more Python.
- Everything — structural facts from Kaitai AND decompiled pseudocode from
  Rizin — lives in one place, so you can join across them (e.g. "show me
  every exported function that failed to decompile").

## Schema overview

| Table | Populated by | Contents |
|---|---|---|
| `files` | stage 1 | One row per binary analyzed (EXE/DLL) |
| `segments` | stage 1 | Segment table entries (code/data, offsets, sizes, flags) |
| `resources` | stage 1 | Resource table entries (type, id, offset, size) |
| `exports` | stage 1 | Resident + non-resident names tables (function name ↔ ordinal) |
| `entry_points` | stage 1 | Entry table bundles, decoded to segment:offset pairs |
| `functions` | stages 2, 4 | Every function Rizin found or was seeded with |
| `pseudocode` | stages 2, 4 | `pdg` output per function, plus success/failure status |
| `relocations` | stage 5 | Chain-expanded fixup sites: imports (module + ordinal/name), internal refs |

### Findings tables — the part no script can regenerate

Everything above is machine-derived: delete the `.duckdb` and stages 1–5
rebuild it from the binaries. The *findings* tables are not — they hold the
hand-derived reverse-engineering results (script-VM opcode map, engine
builtins, DLL export semantics, dispatcher jump tables, name candidates)
written by analysis sessions:

| Table | Contents |
|---|---|
| `stream_tag_ops`, `stream_tag_sizes` | Command-stream record tags: handler, subsystem, framing rule |
| `stream_expr_tokens`, `stream_builtins` | Expression-VM opcodes; the 114 engine builtins |
| `dll_export_notes` | JUNGS01/A01/U01/R01 ordinal → meaning |
| `jump_table_787c` / `_7698` / `_79d3` | Per-resource-type create/destroy/predicate dispatchers |
| `branch_map_12e3b`, `function_name_candidates`, `false_positive_functions` | Manual curation over `functions` |

Their DDL lives in `schema.py` (`create_findings_schema`) and their contents
are committed as CSV under `findings/`, because `*.duckdb` is gitignored.
**Snapshot after every analysis session:**

```bash
python3 3_review.py --db ne_analysis.duckdb --export-findings findings/
```

and to rebuild a working DB from a fresh clone, after running stages 1–5:

```bash
python3 3_review.py --db ne_analysis.duckdb --import-findings findings/
```

## TUI — browsing the results interactively

`ne_tui.py` is a self-contained, single-file script (PEP 723 inline
metadata) — no separate install step needed if you have
[`uv`](https://docs.astral.sh/uv/) on your machine:

```bash
uv run ne_tui.py --db ne_analysis.duckdb
```

`uv` reads the dependency list from the comment block at the top of the
file, creates an ephemeral environment with `textual` and `duckdb`, and
runs the script — no venv to manage, no requirements.txt.

If you'd rather use a plain interpreter, install the two dependencies
yourself first:

```bash
pip install textual duckdb --break-system-packages
python3 ne_tui.py --db ne_analysis.duckdb
```

**Optional syntax highlighting** for the pseudocode pane needs the
`textual[syntax]` extra (tree-sitter + tree-sitter-languages, shipped as
compiled wheels — not declared in the script's dependency list by default
since prebuilt wheels aren't available on every platform):

```bash
uv run --with "textual[syntax]" ne_tui.py --db ne_analysis.duckdb
```

The TUI checks for this at startup and falls back to plain text
automatically if it's missing, rather than crashing.

**Screens:**
- File list (entry screen) — shows every binary parsed so far with quick counts. Enter to open.
- Main screen — functions list on the left, pseudocode/segments/resources/exports on the right (tabs).

**Key bindings (main screen):**

| Key | Action |
|---|---|
| `/` | Focus the search box (filters by function name or address) |
| `1` / `2` / `3` / `4` | Filter functions: all / decompiled OK / failed / unreviewed |
| `e` | Open current function's pseudocode in `$EDITOR` — saves back to DuckDB on close |
| `r` | Refresh the function list |
| `Escape` | Back to the file list |

`e` is the main manual-cleanup workflow: it writes the current pseudocode to a temp file, suspends the TUI, opens `$EDITOR` (defaults to `nano` if unset — set `EDITOR=vim` or similar in your shell profile), and on exit saves whatever you wrote back into the `pseudocode` table with status `ok`. This means your hand-cleaned pseudocode lives in the same DuckDB file as everything else — `3_review.py --export-csv` will include your edits.

`ne_tui.py` inlines its own copy of the DuckDB schema (same definitions as `schema.py`) so it has zero dependency on any other file in this project — you can copy just this one script anywhere and point it at a `.duckdb` file.



## Notes

- This pipeline does not have network access baked in anywhere — all tools
  must already be installed locally.
- Re-running stage 1 on the same file path will replace that file's rows
  (upsert on file path + hash), so it's safe to re-run after tweaking your
  `.ksy`.
- Stage 2 is the slow step. It runs Rizin's `aaa` analysis exactly once per
  binary, then iterates `pdg` over every function address — one short-lived
  rizin process per function, since `pdg` only needs function-local
  analysis (`af @ addr`), not another whole-binary `aaa`.

## License

The code and documentation in this repository are released under the
**GNU General Public License, version 3 or later** (GPL-3.0-or-later). The
full text is in [`LICENSE`](LICENSE). In short: you may use, study, share and
modify this code, including commercially, but any distributed derivative must
stay under the same license and ship its source.

## Legal notes

This is an unofficial preservation project and reverse-engineering study. It
is not affiliated with, endorsed by, or licensed by 7th Level or any current
rights holder of the original game.

- **No game content is distributed here.** The `.BIN` containers, the
  original `JUNGLE.EXE` and DLLs, and all sprites, audio and other assets
  remain the property of their rights holders. They are gitignored and do not
  appear anywhere in this repository's history; you must supply your own copy
  of the original game to use the tools or run the engine. The GPL above
  covers only the code written here, never the game content.
- The reverse-engineered material in `findings/`, `schema.py` and the analysis
  scripts records facts (offsets, field layouts, opcode tables, calling
  conventions) alongside independently written code. No decompiled original
  source and no copied assets are published.
- "Jungle Games" and any associated names are trademarks of their respective
  owners and are used here only to identify the software being studied.
