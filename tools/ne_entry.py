#!/usr/bin/env python3
"""Name a Win16 NE entry point -- ordinal <-> segment:offset, both directions.

Why this exists: the sprite library's functions are reached by *ordinal*
(`S_001`..`S_080`), and static analysis keeps producing the other form -- a
`seg:off` from Ghidra or from a disassembly of the DLL's own code. Turning one
into the other is a one-line lookup in the NE entry table, but doing it by hand
burned a session: a hand parse of JUNGS01's table read the fixed-entry offset
field **big-endian**, so no candidate reproduced the known anchors
(`S_001 = 0x0024`, `S_003 = 0x141E`, `S_009 = 0x15B0`) and the ordinal of
`1000:1514` stayed "undetermined" (`findings/sprite_object_struct.md`).

Two facts make the table unambiguous once read correctly:

* the fixed-entry offset is little-endian (it is an x86 word), and
* ordinals are 1-based **and shared with the resident name table**, so `WEP`
  takes ordinal 1 and the first `S_` export is ordinal 2. For a 7L sprite
  library that means `S_00k = ordinal k+1 = entry k+1`, and `LIBMAIN` sits at
  the last ordinal. The whole of JUNGS01 validates this way: 82 records, every
  offset starting with the library's own prologue (`B8 imm16` = `mov ax,dgroup`).

`--imports` answers the question that actually decides whether a function is
reachable: does anything *call* this export? An NE importer fixes up a far call
with an imported-ordinal relocation whose target is the module-reference index,
so the set of imported ordinals is exactly the reachable export surface. An
export that no shipped module imports is dead code however plausible its body
looks (`S_007`, the object clone, is one of those -- 11 ordinals are never
imported by JUNGLE.EXE).

Usage:

    # every entry, with names and a prologue check
    tools/ne_entry.py ../JUNGS01.DLL

    # which export is 1000:1514?  -> S_007 (ordinal 8)
    tools/ne_entry.py ../JUNGS01.DLL --offset 0x1514

    # what is S_009? -> 1000:15b0
    tools/ne_entry.py ../JUNGS01.DLL --ordinal 10

    # which of JUNGS01's exports does the game actually call, and from where?
    tools/ne_entry.py ../JUNGS01.DLL --imports ../JUNGLE.EXE

`--json` emits the same data for scripts. Exit codes: 0 printed, 1 lookup
failed, 2 parse/argument error.
"""
import argparse
import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from microsoft_ne import MicrosoftNe  # noqa: E402


def load(path):
    try:
        return MicrosoftNe.from_file(path)
    except Exception as exc:                      # noqa: BLE001 - report, exit 2
        sys.exit("ne_entry: %s: %s" % (path, exc))


def module_stem(name):
    """`C:\\JUNGLE\\JUNGS01.DLL` -> `JUNGS01` (imported names carry no path)."""
    base = os.path.basename(name.replace("\\", "/"))
    return os.path.splitext(base)[0].upper()


def entry_records(ne):
    """[{ordinal, segment, offset, flags, movable}] in table order."""
    out = []
    for bundle in ne.entry_table.bundles:
        entries = getattr(bundle, "entries", None) or []
        for e in entries:
            seg = getattr(e, "segment_index", bundle.segment_indicator)
            out.append({
                "ordinal": len(out) + 1,
                "segment": seg,
                "offset": e.offset,
                "flags": e.flags,
                "movable": hasattr(e, "segment_index"),
            })
    return out


def export_names(ne):
    """ordinal -> name, from both name tables (resident wins on conflict)."""
    names = {}
    for table in (ne.nonresident_names_table, ne.resident_names_table):
        for e in table.entries:
            try:
                ordinal, value = e.ordinal, e.value
            except AttributeError:
                continue                          # the terminator record
            if ordinal:
                names[ordinal] = value
    return names


def segment_bytes(ne, path, index):
    """Raw bytes of a 1-based segment, or b"" when it has no file data."""
    try:
        seg = ne.segment_table[index - 1]
    except IndexError:
        return b""
    if not getattr(seg, "has_file_data", False) or not seg.file_size:
        return b""
    with open(path, "rb") as fh:
        fh.seek(seg.file_offset)
        return fh.read(seg.file_size)


def prologue(ne, path, rec, cache):
    """The 7L function prologue (`mov ax,imm16`), as a short description."""
    seg = rec["segment"]
    if seg not in cache:
        cache[seg] = segment_bytes(ne, path, seg)
    data = cache[seg]
    off = rec["offset"]
    if off + 3 > len(data):
        return "?"
    if data[off] == 0xB8:                          # mov ax, imm16
        return "mov ax,%#06x" % int.from_bytes(data[off + 1:off + 3], "little")
    return "not a prologue (%02x)" % data[off]


def imports_of(importer_path, module_name):
    """(ordinal -> [(segment, site offset, source type)]) from one importer."""
    ne = load(importer_path)
    stem = module_stem(module_name)
    index = None
    for i, ref in enumerate(ne.module_reference_table, 1):
        name = ref.name.value if hasattr(ref.name, "value") else ref.name
        if module_stem(name or "") == stem:
            index = i
            break
    if index is None:
        return None, ne
    found = {}
    for seg_i, seg in enumerate(ne.segment_table, 1):
        for r in (getattr(seg, "relocations", None) or []):
            if (r.flags & 3) != 1 or r.target != index:
                continue                          # only imported ordinals
            found.setdefault(r.target_offset, []).append(
                (seg_i, r.offset, int(r.source_type)))
    return found, ne


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("module", help="NE image whose entry table to read")
    ap.add_argument("--ordinal", type=int, help="print one ordinal")
    ap.add_argument("--offset", help="reverse lookup: segment offset (e.g. 0x1514)")
    ap.add_argument("--segment", type=int, default=1,
                    help="segment for --offset (default 1)")
    ap.add_argument("--imports", nargs="+", metavar="IMPORTER",
                    help="list which ordinals these images import, and from where")
    ap.add_argument("--json", action="store_true")
    args = ap.parse_args(argv)

    ne = load(args.module)
    records = entry_records(ne)
    names = export_names(ne)
    for r in records:
        r["name"] = names.get(r["ordinal"], "")

    if args.offset is not None:
        want = int(args.offset, 0)
        hits = [r for r in records
                if r["offset"] == want and r["segment"] == args.segment]
        if not hits:
            sys.exit("ne_entry: no entry at %d:%#06x" % (args.segment, want))
        for r in hits:
            print("%d:%#06x = ordinal %d %s" %
                  (r["segment"], r["offset"], r["ordinal"], r["name"] or "(unnamed)"))
        return 0

    if args.ordinal is not None:
        hit = next((r for r in records if r["ordinal"] == args.ordinal), None)
        if not hit:
            sys.exit("ne_entry: no ordinal %d (table has %d records)" %
                     (args.ordinal, len(records)))
        print("ordinal %d %s = %d:%#06x flags %#04x%s" %
              (hit["ordinal"], hit["name"] or "(unnamed)", hit["segment"],
               hit["offset"], hit["flags"], " movable" if hit["movable"] else ""))
        return 0

    if args.imports:
        report = {}
        for path in args.imports:
            found, _ = imports_of(path, args.module)
            if found is None:
                print("%s: does not reference %s" %
                      (path, module_stem(args.module)), file=sys.stderr)
                continue
            for ordinal, sites in found.items():
                report.setdefault(ordinal, []).extend(
                    (path, seg, off, src) for seg, off, src in sites)
        unused = [r for r in records
                  if r["ordinal"] not in report and r["name"].startswith("S_")]
        if args.json:
            print(json.dumps({"imported": report,
                              "unused": [r["ordinal"] for r in unused]}, indent=2))
            return 0
        for r in records:
            sites = report.get(r["ordinal"])
            if not sites:
                continue
            where = ", ".join("%s %d:%#06x" % (os.path.basename(p), s, o)
                              for p, s, o, _ in sites)
            print("%3d %-8s %d:%#06x  %s" %
                  (r["ordinal"], r["name"] or "-", r["segment"], r["offset"], where))
        print("\n%d of %d ordinals imported; %d named exports never imported: %s" %
              (len(report), len(records), len(unused),
               " ".join("%s(%d)" % (r["name"], r["ordinal"]) for r in unused) or "-"))
        return 0

    cache = {}
    if args.json:
        print(json.dumps([dict(r, prologue=prologue(ne, args.module, r, cache))
                          for r in records], indent=2))
        return 0
    print("%d entry-table records (ordinal = entry index, 1-based)" % len(records))
    print("ord  name     seg:off    flags  first instruction")
    for r in records:
        print("%3d  %-8s %d:%#06x  %#04x  %s" %
              (r["ordinal"], r["name"] or "-", r["segment"], r["offset"],
               r["flags"], prologue(ne, args.module, r, cache)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
