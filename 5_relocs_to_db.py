#!/usr/bin/env python3
"""
5_relocs_to_db.py — Parse NE per-segment relocation tables into the
`relocations` table, expanding fixup chains to every actual call/ref site.

Why not Kaitai: each relocation record's *chain* of fixup sites lives inside
the segment's own code bytes (each non-additive site holds the offset of the
next site, 0xFFFF-terminated), so expanding chains requires random access
into segment data — easy in Python, impractical in a declarative spec.

This gives the inter-DLL call graph: every `import_ordinal` /`import_name`
row is a concrete call site (site_file_offset) into another module's export,
and every `internal_ref` row is a ground-truth far-call target — useful as
extra function seeds for 4_reseed_exe.py.

Usage:
    python3 5_relocs_to_db.py JUNGLE/*.EXE JUNGLE/*.DLL --db ne_analysis.duckdb
"""

import argparse
import struct
import sys
from pathlib import Path

from schema import connect

SOURCE_TYPES = {0: "lobyte", 2: "segment", 3: "far_addr", 5: "offset"}
TARGET_KINDS = {0: "internal_ref", 1: "import_ordinal", 2: "import_name", 3: "osfixup"}


def u2(b, o):
    return struct.unpack_from("<H", b, o)[0]


def parse_ne(data: bytes):
    """Return (ne_ofs, header fields dict)."""
    if data[:2] not in (b"MZ", b"ZM"):
        raise ValueError("not an MZ file")
    ne = struct.unpack_from("<I", data, 0x3C)[0]
    if data[ne:ne + 2] != b"NE":
        raise ValueError("not an NE file")
    h = {
        "num_segments": u2(data, ne + 0x1C),
        "num_mod_refs": u2(data, ne + 0x1E),
        "ofs_seg_table": ne + u2(data, ne + 0x22),
        "ofs_modref_table": ne + u2(data, ne + 0x28),
        "ofs_imported_names": ne + u2(data, ne + 0x2A),
        "sector_shift": u2(data, ne + 0x32),
    }
    return ne, h


def read_module_names(data, h):
    """Module-reference table -> list of module name strings (1-based use)."""
    names = []
    for i in range(h["num_mod_refs"]):
        name_ofs = h["ofs_imported_names"] + u2(data, h["ofs_modref_table"] + 2 * i)
        ln = data[name_ofs]
        names.append(data[name_ofs + 1:name_ofs + 1 + ln].decode("ascii", "replace"))
    return names


def imported_name_at(data, h, rel_ofs):
    o = h["ofs_imported_names"] + rel_ofs
    ln = data[o]
    return data[o + 1:o + 1 + ln].decode("ascii", "replace")


def walk_chain(data, seg_file_ofs, seg_len, first_site, additive):
    """Yield every segment-relative fixup site in the chain."""
    if additive:
        yield first_site
        return
    site, hops, seen = first_site, 0, set()
    while site != 0xFFFF and site < seg_len and site not in seen and hops < 20000:
        yield site
        seen.add(site)
        site = u2(data, seg_file_ofs + site)
        hops += 1


def parse_relocs(data, h, seg_index_1based, modules):
    """Parse one segment's reloc table; yields row tuples (without file_id)."""
    st = h["ofs_seg_table"] + 8 * (seg_index_1based - 1)
    sector, len_in_file, flags, _minalloc = struct.unpack_from("<4H", data, st)
    if not flags & 0x0100:  # no relocations
        return
    seg_file_ofs = sector << h["sector_shift"]
    seg_len = len_in_file or 0x10000
    rt = seg_file_ofs + seg_len
    count = u2(data, rt)
    pos = rt + 2
    for ri in range(count):
        src_type, tflags, first_site = struct.unpack_from("<BBH", data, pos)
        t0, t1 = struct.unpack_from("<HH", data, pos + 4)
        pos += 8
        kind = TARGET_KINDS[tflags & 0x03]
        additive = bool(tflags & 0x04)

        module = ordinal = name = tseg = toff = None
        if kind == "import_ordinal":
            module, ordinal = modules[t0 - 1] if 0 < t0 <= len(modules) else f"modref#{t0}", t1
        elif kind == "import_name":
            module = modules[t0 - 1] if 0 < t0 <= len(modules) else f"modref#{t0}"
            name = imported_name_at(data, h, t1)
        elif kind == "internal_ref":
            tseg, toff = t0 & 0xFF, t1
        else:  # osfixup
            toff = t0

        for site in walk_chain(data, seg_file_ofs, seg_len, first_site, additive):
            yield (seg_index_1based, ri, site, seg_file_ofs + site,
                   SOURCE_TYPES.get(src_type & 0x0F, f"type{src_type}"),
                   additive, kind, module, ordinal, name, tseg, toff)


def process(con, path: Path):
    data = path.read_bytes()
    _, h = parse_ne(data)
    modules = read_module_names(data, h)

    row = con.execute(
        "SELECT file_id FROM files WHERE path = ? ORDER BY parsed_at DESC LIMIT 1",
        [str(path)],
    ).fetchone()
    if not row:
        print(f"  SKIP {path}: not in `files` table (run 1_parse_to_db.py first)")
        return
    file_id = row[0]

    rows = []
    for seg in range(1, h["num_segments"] + 1):
        rows += [(file_id, *r) for r in parse_relocs(data, h, seg, modules)]

    con.execute("DELETE FROM relocations WHERE file_id = ?", [file_id])
    if rows:
        con.executemany(
            """
            INSERT INTO relocations (file_id, seg_index, reloc_index, site_offset,
                site_file_offset, source_type, additive, target_kind,
                target_module, target_ordinal, target_name, target_seg, target_offset)
            VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
            """,
            rows,
        )
    con.commit()
    kinds = {}
    for r in rows:
        kinds[r[7]] = kinds.get(r[7], 0) + 1
    print(f"  {path.name}: {len(rows)} fixup sites  {kinds}")


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("binaries", nargs="+", type=Path)
    ap.add_argument("--db", default="ne_analysis.duckdb")
    args = ap.parse_args()

    con = connect(args.db)
    for p in args.binaries:
        try:
            process(con, p)
        except ValueError as e:
            print(f"  SKIP {p}: {e}", file=sys.stderr)
    con.close()


if __name__ == "__main__":
    main()
