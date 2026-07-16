"""
schema.py — DuckDB schema shared by all pipeline stages.

Centralizing the schema here means stage 1 and stage 2 can't drift apart on
column names/types, and you only need to bump the schema in one place if you
extend the pipeline later (e.g. adding a table for your .BIN resource blobs
once you write a Kaitai spec for those).
"""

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
