"""
schema.py — DuckDB schema and helpers shared by all pipeline stages.

Centralizing the schema here means stage 1 and stage 2 can't drift apart on
column names/types, and you only need to bump the schema in one place if you
extend the pipeline later (e.g. adding a table for your .BIN resource blobs
once you write a Kaitai spec for those). The numbered stage scripts can't
import from each other (module names start with a digit), so cross-stage
helpers live here too.

Two families of tables live in `ne_analysis.duckdb`:

  PIPELINE tables (files..pseudocode, relocations) — machine-derived, fully
  reproducible by re-running stages 1-5 against the binaries.

  FINDINGS tables (stream_*, jump_table_*, dll_export_notes, ...) — the
  hand-derived reverse-engineering results. No script regenerates these;
  they were written by analysis sessions and are the actual product of this
  project. Their DDL lives here so the columns are documented in one place
  and every stage sees the same shape. Snapshot them to CSV with
  `3_review.py --export-findings findings/` and commit that directory — the
  .duckdb file itself is gitignored, so the CSVs are the durable copy.
"""

import subprocess
from pathlib import Path

import duckdb


def connect(db_path: str) -> duckdb.DuckDBPyConnection:
    """Open (or create) the DuckDB database and ensure all tables exist."""
    con = duckdb.connect(db_path)
    create_schema(con)
    create_findings_schema(con)
    return con


# Tables the numbered stages populate from the binaries. Re-derivable.
PIPELINE_TABLES = ["files", "segments", "resources", "exports", "entry_points",
                   "functions", "pseudocode", "relocations"]

# Tables holding hand-derived analysis results. NOT re-derivable — see the
# module docstring. Kept in a list so `3_review.py --export-findings` and any
# future restore step agree on what "the findings" are.
FINDINGS_TABLES = ["stream_tag_ops", "stream_tag_sizes", "stream_expr_tokens",
                   "resource_type_notes", "type13_record_kinds",
                   "stream_builtins", "dll_export_notes",
                   "jump_table_787c", "jump_table_7698", "jump_table_79d3",
                   "branch_map_12e3b", "function_name_candidates",
                   "false_positive_functions"]


def create_schema(con: duckdb.DuckDBPyConnection) -> None:
    con.execute("""
        CREATE TABLE IF NOT EXISTS files (
            file_id        BIGINT PRIMARY KEY,
            path           VARCHAR NOT NULL,
            sha256         VARCHAR NOT NULL,
            is_dll         BOOLEAN,
            target_os      VARCHAR,
            linker_version VARCHAR,
            num_segments   INTEGER,
            parsed_at      TIMESTAMP DEFAULT current_timestamp
        )
    """)

    con.execute("""
        CREATE SEQUENCE IF NOT EXISTS files_id_seq START 1
    """)

    con.execute("""
        CREATE TABLE IF NOT EXISTS segments (
            file_id      BIGINT NOT NULL,
            seg_index    INTEGER NOT NULL,   -- 1-based, matches NE segment table indexing
            sector_base  INTEGER,
            file_offset  BIGINT,             -- sector_base * sector_size, precomputed
            len_in_file  INTEGER,
            min_alloc    INTEGER,
            seg_type     VARCHAR,            -- 'code' or 'data'
            moveable     BOOLEAN,
            shareable    BOOLEAN,
            preloaded    BOOLEAN,
            has_relocs   BOOLEAN,
            flags_raw    INTEGER,
            PRIMARY KEY (file_id, seg_index)
        )
    """)

    con.execute("""
        CREATE TABLE IF NOT EXISTS resources (
            file_id       BIGINT NOT NULL,
            type_id       INTEGER,
            type_name     VARCHAR,           -- decoded RT_* name if recognized
            resource_id   INTEGER,
            resource_name VARCHAR,
            file_offset   BIGINT,
            length        INTEGER,
            flags_raw     INTEGER
        )
    """)

    con.execute("""
        CREATE TABLE IF NOT EXISTS exports (
            file_id   BIGINT NOT NULL,
            name      VARCHAR,
            ordinal   INTEGER,
            source    VARCHAR              -- 'resident' or 'nonresident'
        )
    """)

    con.execute("""
        CREATE TABLE IF NOT EXISTS entry_points (
            file_id        BIGINT NOT NULL,
            entry_index     INTEGER,        -- position within the entry table
            seg_index       INTEGER,        -- 1-based segment index, NULL if unused
            offset_in_segment INTEGER,      -- NOTE: 'offset' is a reserved DuckDB keyword
            is_moveable     BOOLEAN,
            exported        BOOLEAN,
            uses_shared_seg BOOLEAN,
            -- absolute file offset, computed by joining seg_index -> segments.file_offset
            file_offset     BIGINT
        )
    """)

    con.execute("""
        CREATE TABLE IF NOT EXISTS functions (
            file_id       BIGINT NOT NULL,
            address       VARCHAR NOT NULL,   -- rizin address string, e.g. "0x1234" or "segment.offset"
            name          VARCHAR,
            source        VARCHAR,            -- 'seeded' (from Kaitai entry table) or 'rizin_aaa'
            size_bytes    INTEGER,
            num_bbs       INTEGER,
            PRIMARY KEY (file_id, address)
        )
    """)

    con.execute("""
        CREATE TABLE IF NOT EXISTS relocations (
            file_id         BIGINT NOT NULL,
            seg_index       INTEGER NOT NULL,   -- 1-based, matches segments
            reloc_index     INTEGER NOT NULL,   -- position in the segment's reloc table
            site_offset     INTEGER NOT NULL,   -- fixup site, segment-relative (chain-expanded)
            site_file_offset BIGINT,            -- segments.file_offset + site_offset
            source_type     VARCHAR,            -- 'lobyte','segment','far_addr','offset',...
            additive        BOOLEAN,
            target_kind     VARCHAR,            -- 'import_ordinal','import_name','internal_ref','osfixup'
            target_module   VARCHAR,            -- module name for imports (e.g. 'JUNGR01')
            target_ordinal  INTEGER,            -- for import_ordinal
            target_name     VARCHAR,            -- for import_name (resolved string)
            target_seg      INTEGER,            -- for internal_ref (1-based segment, 0xFF=moveable)
            target_offset   INTEGER,            -- for internal_ref / osfixup detail
            PRIMARY KEY (file_id, seg_index, reloc_index, site_offset)
        )
    """)

    con.execute("""
        CREATE TABLE IF NOT EXISTS pseudocode (
            file_id     BIGINT NOT NULL,
            address     VARCHAR NOT NULL,
            status      VARCHAR,             -- 'ok', 'failed', 'skipped'
            code        VARCHAR,
            error       VARCHAR,
            decompiled_at TIMESTAMP DEFAULT current_timestamp,
            PRIMARY KEY (file_id, address)
        )
    """)


def create_findings_schema(con: duckdb.DuckDBPyConnection) -> None:
    """Create the hand-derived analysis tables if absent.

    These are declared (not just documented) so that a fresh clone + fresh DB
    has the same shape as the working one, and so scripts that read them —
    e.g. 4_reseed_exe.py's jump_table_787c seeds — fail with "no rows" rather
    than "no such table". Contents come from analysis sessions and from
    `findings/*.csv`, never from the pipeline stages.
    """
    ddl = [
        # Command-stream / script-VM decoding (PROJECT.md "Command stream").
        """CREATE TABLE IF NOT EXISTS stream_tag_ops (
               tag       INTEGER PRIMARY KEY,   -- record tag word
               handler   VARCHAR,               -- executor handler address
               subsystem VARCHAR,               -- sprite/audio/math/...
               apis      VARCHAR,               -- imports the handler calls
               semantics VARCHAR
           )""",
        """CREATE TABLE IF NOT EXISTS stream_tag_sizes (
               tag       INTEGER PRIMARY KEY,
               size_rule VARCHAR,               -- engine RecordSize rule
               notes     VARCHAR
           )""",
        # 7L container resource types: which address space the index offset
        # lives in, and how each type's payload is framed (PROJECT.md
        # "Resource types / directory address space").
        """CREATE TABLE IF NOT EXISTS resource_type_notes (
               resource_type INTEGER PRIMARY KEY,
               address_space VARCHAR,             -- 'file' | 'slot5'
               framing       VARCHAR,             -- fixed size / record list
               layout        VARCHAR,
               notes         VARCHAR
           )""",
        # Type-13 resources carry their own opcode space, unrelated to the
        # type-9/14 command-stream tags in stream_tag_sizes.
        """CREATE TABLE IF NOT EXISTS type13_record_kinds (
               kind      INTEGER PRIMARY KEY,
               size_rule VARCHAR,
               notes     VARCHAR
           )""",
        """CREATE TABLE IF NOT EXISTS stream_expr_tokens (
               token     INTEGER PRIMARY KEY,   -- RPN opcode (0x01..0x27)
               mnemonic  VARCHAR,
               operand   VARCHAR,               -- operand encoding, if any
               semantics VARCHAR
           )""",
        """CREATE TABLE IF NOT EXISTS stream_builtins (
               fn_id     INTEGER PRIMARY KEY,   -- builtin id (0x1B..0x8C)
               handler   VARCHAR,
               apis      VARCHAR,
               semantics VARCHAR
           )""",
        # Inter-DLL API surface: ordinal -> meaning, derived from call sites.
        """CREATE TABLE IF NOT EXISTS dll_export_notes (
               dll       VARCHAR,               -- JUNGS01 / JUNGA01 / ...
               ordinal   INTEGER,
               name      VARCHAR,               -- S_015 / RESEXPANDBITMAP / ...
               semantics VARCHAR,
               PRIMARY KEY (dll, ordinal)
           )""",
        # Per-resource-type dispatcher tables in JUNGLE.EXE. Same shape for
        # all three so they can be UNIONed; case_index -> resource_type is
        # `resource_type = case_index + 1` (PROJECT.md "dispatcher trio").
        *[f"""CREATE TABLE IF NOT EXISTS jump_table_{t} (
               case_index     VARCHAR NOT NULL,
               resource_type  INTEGER,
               target_address VARCHAR NOT NULL,
               notes          VARCHAR
           )""" for t in ("787c", "7698", "79d3")],
        """CREATE TABLE IF NOT EXISTS branch_map_12e3b (
               section VARCHAR NOT NULL,
               address VARCHAR,
               notes   VARCHAR
           )""",
        # Manual curation layered over the machine-found `functions` table.
        """CREATE TABLE IF NOT EXISTS function_name_candidates (
               file_id       BIGINT NOT NULL,
               address       VARCHAR NOT NULL,
               proposed_name VARCHAR,
               confidence    VARCHAR,           -- high/medium/low
               rationale     VARCHAR,
               analyzed_at   TIMESTAMP DEFAULT current_timestamp
           )""",
        """CREATE TABLE IF NOT EXISTS false_positive_functions (
               file_id BIGINT,
               address VARCHAR,
               reason  VARCHAR
           )""",
    ]
    for stmt in ddl:
        con.execute(stmt)


def get_file_id(con: duckdb.DuckDBPyConnection, path) -> int | None:
    """file_id of the most recent `files` row for path, or None if the
    binary hasn't been through 1_parse_to_db.py yet."""
    row = con.execute(
        "SELECT file_id FROM files WHERE path = ? ORDER BY parsed_at DESC LIMIT 1",
        [str(path)],
    ).fetchone()
    return row[0] if row else None


def upsert_pseudocode(con, file_id: int, address: str, status: str,
                      code: str | None = None, error: str | None = None) -> None:
    """Insert or refresh one pseudocode row (status 'ok'/'failed'/'skipped')."""
    con.execute(
        """
        INSERT INTO pseudocode (file_id, address, status, code, error)
        VALUES (?, ?, ?, ?, ?)
        ON CONFLICT (file_id, address) DO UPDATE SET
            status = excluded.status, code = excluded.code,
            error = excluded.error, decompiled_at = current_localtimestamp()
        """,
        [file_id, address, status, code, error],
    )


def rz(binary: Path, script: str, timeout: int = 60) -> tuple[int, str, str]:
    """One fresh rizin invocation; returns (returncode, stdout, stderr).
    Negative returncode = killed by signal (rz-ghidra segfaults happen);
    -99 = timeout."""
    try:
        r = subprocess.run(
            ["rizin", "-q", "-c", script, str(binary)],
            capture_output=True, text=True, timeout=timeout,
        )
        return r.returncode, r.stdout, r.stderr
    except subprocess.TimeoutExpired:
        return -99, "", f"timeout after {timeout}s"


def rz_failure_reason(rc: int, err: str) -> str:
    """Human-readable reason for a failed `rz` call, shared by stages 2 and 4
    so the `pseudocode.error` strings stay comparable across them."""
    reason = err.strip() or "empty output"
    if rc < 0 and rc != -99:
        reason = f"rizin died (signal {-rc}): {reason}"
    return reason


# Predefined NE resource type IDs -> human-readable names (bit 15 set, low
# 15 bits hold this value). Used to populate resources.type_name.
#
# Win16 numbering, verified against the period SDK in MS/vc10pro/MSVC10P:
# INCLUDE/WINDOWS.H defines 1-10, 12 and 14; VER.H:79 puts the version stamp
# at 16 (`VS_FILE_INFO ID(16)`), and 15 is the nametable (cf. TOOLHELP.H
# `GD_NAMETABLE 15`) — NOT RT_VERSION, which is a common Win32-list mix-up.
RESOURCE_TYPE_NAMES = {
    1: "RT_CURSOR",
    2: "RT_BITMAP",
    3: "RT_ICON",
    4: "RT_MENU",
    5: "RT_DIALOG",
    6: "RT_STRING",
    7: "RT_FONTDIR",
    8: "RT_FONT",
    9: "RT_ACCELERATOR",
    10: "RT_RCDATA",
    11: "RT_ERRTABLE",        # RT_MESSAGETABLE in the Win32 headers
    12: "RT_GROUP_CURSOR",
    14: "RT_GROUP_ICON",
    15: "RT_NAMETABLE",       # Win16 only
    16: "RT_VERSION",
}
