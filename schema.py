"""
schema.py — DuckDB schema and helpers shared by all pipeline stages.

Centralizing the schema here means stage 1 and stage 2 can't drift apart on
column names/types, and you only need to bump the schema in one place if you
extend the pipeline later (e.g. adding a table for your .BIN resource blobs
once you write a Kaitai spec for those). The numbered stage scripts can't
import from each other (module names start with a digit), so cross-stage
helpers live here too.
"""

import subprocess
from pathlib import Path

import duckdb


def connect(db_path: str) -> duckdb.DuckDBPyConnection:
    """Open (or create) the DuckDB database and ensure all tables exist."""
    con = duckdb.connect(db_path)
    create_schema(con)
    return con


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


# Predefined NE resource type IDs -> human-readable names (bit 15 set, low
# 15 bits hold this value). Used to populate resources.type_name.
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
    12: "RT_GROUP_CURSOR",
    14: "RT_GROUP_ICON",
    15: "RT_VERSION",
}
