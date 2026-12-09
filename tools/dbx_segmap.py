#!/usr/bin/env python3
"""Map a Win16 module's segments to their LDT selectors from a memory dump.

Why this exists: `findings/debugger.md` 3a finds a module's code selector by
hand -- `EXEC LDT`, pick the type-`1B` candidates, match the limit against the
NE segment sizes, confirm by dumping bytes. That works but answers one selector
at a time and says nothing about a module's *data* segments.

Windows 3.1 keeps a copy of every loaded module's NE header in memory with each
segment-table entry **extended by the selector the loader assigned** (`+0x08`,
i.e. 10-byte entries where the file has 8), and the module's full DOS path
sits a few KB before it. So one dump of guest memory plus a path string yields
the whole map: the technique is `moralrecordings/win16-debug`'s
`get_segtable.py` (BSD-3), re-implemented here without its `mrcrowbar`
dependency -- the format is 30 lines of `struct`, and this repo already parses
the NE header (`microsoft_ne.py`) and the LDT (`dbxy_ctx.py`).

The dump recipe is theirs too (with `seg:off` syntax -- this fork rejects the
reference's space-separated form), and it is simpler and *larger* than reading
through the GDT's flat selector: `MEMDUMPBIN 0000:0 <len>` reads from linear 0
with a 32-bit offset, so two commands cover the address space DOSBox uses --
low (0x00000000+) and the extended-memory mirror at **0x80000000**+, which is
where the Win16 heap, `WINMALLOC` blocks and the descriptor bank live. (Reading
only 0..16 MB, as this repo did for a while, cannot see any of that.)

Usage:

    # emulator is the debugger's TCP client: start it after this tool, or stop
    # the client holding the socket first (it reconnects)
    tools/dbx_segmap.py --module 'C:\\JUNGLE\\JUNGS01.DLL' --dumpdir /tmp/dosbox-y/src
    tools/dbx_segmap.py --module 'C:\\JUNGLE\\JUNGLE.EXE' --high --json /tmp/jg/seg.json

`--high` also dumps 0x80000000..0x8FFFFFFF and keeps both files, which is what
any later read of a heap far pointer needs.

Exit codes: 0 map printed, 1 module not found, 2 transport/setup error.
"""
import argparse
import json
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import dbxy_debug  # noqa: E402

LOW_LEN = 0x2000000        # 32 MB from linear 0
HIGH_BASE = 0x80000000
HIGH_LEN = 0x1000000       # 16 MB of the extended-memory mirror
LOOKBACK = 0x8000          # the path string sits within this of the header


def u16(b, o):
    return b[o] | (b[o + 1] << 8)


def find_module_tables(dump: bytes, path: bytes):
    """Every (path_offset, ne_offset) whose lookback window holds an NE header.

    The reference tool requires the copy to be 32-byte aligned (the file's
    sector_align). This fork's Windows does not keep that alignment, so the
    test here is a *plausible parse* instead: a sane segment count, a segment
    table inside the header, and every entry's size non-zero. The last such
    candidate before the path string wins, which is the header the module
    database actually points at.
    """
    out = []
    i = 0
    while True:
        j = dump.find(path, i)
        if j < 0:
            break
        best = None
        for k in range(max(0, j - LOOKBACK), j - 1):
            if dump[k:k + 2] != b"NE":
                continue
            count = u16(dump, k + 0x1C)
            table = u16(dump, k + 0x22)
            if not (1 <= count <= 64) or not (0x30 <= table < 0x400):
                continue
            sizes = [u16(dump, k + table + 10 * n + 2) for n in range(count)]
            if any(sz == 0 for sz in sizes):
                continue
            best = k
        if best is not None:
            out.append((j, best))
        i = j + 1
    return out


def parse_module(dump: bytes, ne: int):
    count = u16(dump, ne + 0x1C)
    table = u16(dump, ne + 0x22)
    shift = u16(dump, ne + 0x3F)
    if shift > 9:            # the in-memory copy does not keep this field
        shift = 9
    if not (1 <= count <= 64) or not (0x30 <= table < 0x400):
        raise ValueError(f"implausible NE header at {ne:#x}: {count} segs, table +{table:#x}")
    segs = []
    for i in range(count):
        e = ne + table + 10 * i
        segs.append({"index": i + 1,
                     "selector": u16(dump, e + 8),
                     "file_off": u16(dump, e) << shift,
                     "size": u16(dump, e + 2),
                     "flags": dump[e + 4],
                     "alloc": u16(dump, e + 6)})
    return segs


def describe(dbg, sel):
    """SELINFO -> (base, limit, type, dpl) so the map needs no LDT parsing."""
    ok, out = dbg.req(f"EXEC SELINFO {sel:04X}")
    if not ok:
        return None
    text = " ".join(out)
    import re
    m = re.search(r"b:([0-9A-F]{8})", text)
    l = re.search(r"l:([0-9A-F]{8})", text)
    t = re.search(r"type:(\S+)", text)
    d = re.search(r"dpl : (\d+)", text)
    if not (m and l):
        return None
    return {"base": int(m.group(1), 16), "limit": int(l.group(1), 16),
            "type": t.group(1) if t else "?", "dpl": int(d.group(1)) if d else -1}


def main(argv=None):
    ap = argparse.ArgumentParser(
        description=__doc__.split("\n\n")[0],
        formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--module", required=True,
                    help=r"the module's guest path, e.g. 'C:\\JUNGLE\\JUNGS01.DLL'")
    ap.add_argument("--port", type=int, default=58991,
                    help="must match [dosbox] mcp_server (default 58991)")
    ap.add_argument("--dumpdir", default=".",
                    help="the emulator's working directory (dumps land there)")
    ap.add_argument("--high", action="store_true",
                    help="also dump 0x80000000+ (the extended-memory mirror)")
    ap.add_argument("--reuse", action="store_true",
                    help="reuse dumps already in --dumpdir")
    ap.add_argument("--resume", action="store_true",
                    help="EXEC RUN when done (otherwise the guest stays stopped)")
    ap.add_argument("--json", help="write the map here as well")
    args = ap.parse_args(argv)

    try:
        dbg = dbxy_debug.DosboxYX(dbxy_debug.listen(args.port))
    except OSError as e:
        print(f"[dbx_segmap] {e}", file=sys.stderr)
        return 2
    try:
        if not dbg.req("PING")[0] or not dbg.req("BREAK")[0]:
            raise RuntimeError("PING/BREAK failed")
        D = Path(args.dumpdir)
        for name, base, length in (("SEGMAP_LOW.BIN", 0, LOW_LEN),
                                   ("SEGMAP_HIGH.BIN", HIGH_BASE, HIGH_LEN)):
            if not args.high and base:
                continue
            path = D / name
            if args.reuse and path.is_file():
                continue
            # this fork wants `seg:off`, not the reference tool's `seg off`
            ok, out = dbg.req(f"EXEC MEMDUMPBIN 0000:{base:08X} {length:X} {name}")
            if not ok:
                raise RuntimeError("MEMDUMPBIN failed: " + " ".join(out))
        low = (D / "SEGMAP_LOW.BIN").read_bytes()
        guest = args.module.upper().encode("cp1252") + b"\x00"
        hits = find_module_tables(low, guest)
        if not hits:
            print(f"[dbx_segmap] no module table for {args.module} in the low dump",
                  file=sys.stderr)
            return 1
        result = {"module": args.module, "tables": []}
        for path_off, ne in hits:
            segs = parse_module(low, ne)
            for s in segs:
                d = describe(dbg, s["selector"])
                if d:
                    s.update(d)
            result["tables"].append({"path_offset": path_off, "ne_offset": ne,
                                     "segments": segs})
            print(f"module {args.module}  NE @ {ne:#08x} (path @ {path_off:#08x}), "
                  f"{len(segs)} segments")
            for s in segs:
                print(f"  seg{s['index']}  selector {s['selector']:04X}  "
                      f"base {s.get('base', 0):08X}  limit {s.get('limit', 0):08X}  "
                      f"type {s.get('type', '?'):>2}  size {s['size']:#06x}  "
                      f"alloc {s['alloc']:#06x}")
        if args.json:
            Path(args.json).write_text(json.dumps(result, indent=1))
            print(f"[dbx_segmap] wrote {args.json}")
        return 0
    except Exception as e:                                # noqa: BLE001
        print(f"[dbx_segmap] {e}", file=sys.stderr)
        return 2
    finally:
        if args.resume:
            try:
                dbg.req("EXEC RUN")
            except Exception:                             # noqa: BLE001
                pass


if __name__ == "__main__":
    sys.exit(main())
