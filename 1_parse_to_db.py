#!/usr/bin/env python3
"""
1_parse_to_db.py — Parse a Win16 NE executable/DLL using the Kaitai-generated
microsoft_ne.py parser, and store every structural fact in DuckDB.

Requires microsoft_ne.py to already exist in the same directory (or on
PYTHONPATH). Generate it once with:

    kaitai-struct-compiler --target python --outdir . microsoft_ne.ksy

Usage:
    python3 1_parse_to_db.py GAME.EXE --db ne_analysis.duckdb
    python3 1_parse_to_db.py SOUND.DLL --db ne_analysis.duckdb
"""

import argparse
import hashlib
import sys
from pathlib import Path

import duckdb

from schema import connect, RESOURCE_TYPE_NAMES

try:
    from microsoft_ne import MicrosoftNe
except ImportError:
    print(
        "ERROR: microsoft_ne.py not found.\n"
        "Generate it first with:\n"
        "    kaitai-struct-compiler --target python --outdir . microsoft_ne.ksy",
        file=sys.stderr,
    )
    sys.exit(1)


def sha256_of(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def next_file_id(con: duckdb.DuckDBPyConnection) -> int:
    return con.execute("SELECT nextval('files_id_seq')").fetchone()[0]


def decode_app_flags(app_flags: int) -> dict:
    return {
        "is_dll": bool(app_flags & 0x80),
        "uses_shared_data_seg": bool(app_flags & 0x02),
    }


def decode_segment_flags(flags: int) -> dict:
    return {
        "seg_type": "data" if (flags & 0x07) == 1 else "code",
        "moveable": bool(flags & 0x10),
        "shareable": bool(flags & 0x20),
        "preloaded": bool(flags & 0x40),
        "has_relocs": bool(flags & 0x100),
    }


def parse_file(path: Path) -> MicrosoftNe:
    with open(path, "rb") as f:
        data = f.read()
    ne = MicrosoftNe.from_bytes(data)
    # Touch the lazy instance fields so parsing errors surface here, not
    # halfway through DB insertion.
    _ = ne.ne_header
    return ne


def insert_file_record(con, file_id, path, sha256, ne) -> None:
    nh = ne.ne_header
    flags = decode_app_flags(nh.app_flags)
    con.execute(
        """
        INSERT INTO files (file_id, path, sha256, is_dll, target_os,
                            linker_version, num_segments)
        VALUES (?, ?, ?, ?, ?, ?, ?)
        """,
        [
            file_id,
            str(path),
            sha256,
            flags["is_dll"],
            str(nh.target_os),
            f"{nh.linker_version_major}.{nh.linker_version_minor}",
            nh.num_segments,
        ],
    )


def insert_segments(con, file_id, ne) -> None:
    sector_size = ne.ne_header.sector_size
    rows = []
    for i, seg in enumerate(ne.segment_table, start=1):
        d = decode_segment_flags(seg.flags)
        file_offset = seg.sector_base * sector_size if seg.sector_base else None
        rows.append((
            file_id, i, seg.sector_base, file_offset, seg.len_in_file,
            seg.min_alloc_size, d["seg_type"], d["moveable"], d["shareable"],
            d["preloaded"], d["has_relocs"], seg.flags,
        ))
    con.executemany(
        """
        INSERT INTO segments (file_id, seg_index, sector_base, file_offset,
                               len_in_file, min_alloc, seg_type, moveable,
                               shareable, preloaded, has_relocs, flags_raw)
        VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
        """,
        rows,
    )


def _res_name(entry) -> str | None:
    """Resource type/resource name string, or None when the id is numeric.

    Kaitai only generates the `name` instance when bit 15 of the id is
    clear, so the attribute may be missing entirely.
    """
    name = getattr(entry, "name", None)
    return None if name is None else name.value


def insert_resources(con, file_id, ne) -> None:
    rt = ne.resource_table
    if rt is None:
        return
    rows = []
    for block in rt.type_blocks:
        if block.type_id == 0:
            continue
        is_integer_type = bool(block.type_id & 0x8000)
        type_id_val = block.type_id & 0x7FFF if is_integer_type else None
        # Numeric types have well-known names; string types (bit 15 clear)
        # carry their own counted name string in the table.
        if is_integer_type:
            type_name = RESOURCE_TYPE_NAMES.get(type_id_val)
        else:
            type_name = _res_name(block)

        for res in block.resources:
            is_integer_id = bool(res.resource_id & 0x8000)
            res_id_val = res.resource_id & 0x7FFF if is_integer_id else None
            # Named resources (bit 15 clear) point at a counted string.
            resource_name = None if is_integer_id else _res_name(res)
            file_offset = res.data_offset_shifted << rt.align_shift
            length = res.data_length_shifted << rt.align_shift
            rows.append((
                file_id, type_id_val, type_name, res_id_val, resource_name,
                file_offset, length, res.flags,
            ))
    if rows:
        con.executemany(
            """
            INSERT INTO resources (file_id, type_id, type_name, resource_id,
                                    resource_name, file_offset, length, flags_raw)
            VALUES (?, ?, ?, ?, ?, ?, ?, ?)
            """,
            rows,
        )


def insert_exports(con, file_id, ne) -> None:
    rows = []
    for entry in ne.resident_names_table.entries:
        if entry.length == 0:
            continue
        rows.append((file_id, entry.value, entry.ordinal, "resident"))
    for entry in ne.nonresident_names_table.entries:
        if entry.length == 0:
            continue
        rows.append((file_id, entry.value, entry.ordinal, "nonresident"))
    if rows:
        con.executemany(
            "INSERT INTO exports (file_id, name, ordinal, source) VALUES (?, ?, ?, ?)",
            rows,
        )


def insert_entry_points(con, file_id, ne) -> None:
    # Build seg_index -> file_offset lookup from segments already inserted
    seg_offsets = {
        row[0]: row[1]
        for row in con.execute(
            "SELECT seg_index, file_offset FROM segments WHERE file_id = ?",
            [file_id],
        ).fetchall()
    }

    rows = []
    idx = 0
    entry_table = getattr(ne, "entry_table", None)  # absent when len_entry_table == 0
    for bundle in (entry_table.bundles if entry_table is not None else []):
        if bundle.num_entries == 0:
            continue
        if bundle.segment_indicator == 0x00:
            idx += bundle.num_entries  # unused slots, still consume index space
            continue

        is_moveable = bundle.segment_indicator == 0xFF
        for e in bundle.entries:
            if is_moveable:
                seg_index = e.segment_index
                offset = e.offset
            else:
                seg_index = bundle.segment_indicator
                offset = e.offset
            base = seg_offsets.get(seg_index)
            file_offset = (base + offset) if base is not None else None
            rows.append((
                file_id, idx, seg_index, offset, is_moveable,
                bool(e.flags & 0x01), bool(e.flags & 0x02), file_offset,
            ))
            idx += 1

    if rows:
        con.executemany(
            """
            INSERT INTO entry_points (file_id, entry_index, seg_index, offset_in_segment,
                                       is_moveable, exported, uses_shared_seg,
                                       file_offset)
            VALUES (?, ?, ?, ?, ?, ?, ?, ?)
            """,
            rows,
        )


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("binary", type=Path, help="Path to NE .EXE or .DLL file")
    ap.add_argument("--db", default="ne_analysis.duckdb", help="DuckDB file path")
    args = ap.parse_args()

    if not args.binary.exists():
        print(f"ERROR: {args.binary} not found", file=sys.stderr)
        sys.exit(1)

    print(f"[*] Hashing {args.binary} ...")
    digest = sha256_of(args.binary)

    print("[*] Parsing with Kaitai-generated microsoft_ne parser ...")
    ne = parse_file(args.binary)

    con = connect(args.db)

    existing = con.execute(
        "SELECT file_id FROM files WHERE path = ? AND sha256 = ?",
        [str(args.binary), digest],
    ).fetchone()

    if existing:
        file_id = existing[0]
        print(f"[*] Already parsed (file_id={file_id}), clearing old rows before re-insert ...")
        for table in ("segments", "resources", "exports", "entry_points", "files"):
            con.execute(f"DELETE FROM {table} WHERE file_id = ?", [file_id])
    else:
        file_id = next_file_id(con)

    insert_file_record(con, file_id, args.binary, digest, ne)
    insert_segments(con, file_id, ne)
    insert_resources(con, file_id, ne)
    insert_exports(con, file_id, ne)
    insert_entry_points(con, file_id, ne)

    con.commit()

    # Quick summary for the terminal
    n_segs = con.execute("SELECT count(*) FROM segments WHERE file_id=?", [file_id]).fetchone()[0]
    n_res = con.execute("SELECT count(*) FROM resources WHERE file_id=?", [file_id]).fetchone()[0]
    n_exp = con.execute("SELECT count(*) FROM exports WHERE file_id=?", [file_id]).fetchone()[0]
    n_ep = con.execute("SELECT count(*) FROM entry_points WHERE file_id=?", [file_id]).fetchone()[0]

    print(f"[*] file_id={file_id}  segments={n_segs}  resources={n_res}  "
          f"exports={n_exp}  entry_points={n_ep}")
    print(f"[*] Stored in {args.db}")

    con.close()


if __name__ == "__main__":
    main()
