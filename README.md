# NE Decompilation Pipeline

Parses a Win16 NE executable (or DLL) with your `win_ne.ksy` Kaitai spec,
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

# 4. Compile your .ksy to a Python module (run once, or whenever win_ne.ksy changes)
kaitai-struct-compiler --target python --outdir . win_ne.ksy
# This produces win_ne.py in the current directory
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
