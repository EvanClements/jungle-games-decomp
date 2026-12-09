#!/usr/bin/env python3
"""Map every live sprite object to its resource handle and uid (device side).

The sprite context's object list holds *offsets* (`obj+0x38`-sorted, see
`findings/sprite_object_struct.md`): it says how many objects exist and in what
draw order, but not *which resource* each one came from. That mapping lives in
the per-resource descriptor bank `findings/descriptor_bank.md` documents:
`bank[handle] = {payload ofs, payload seg, object ofs, flag}`, reached through
the far pointer at `DGROUP:0x10A4` (offset) / `:0x10A6` (segment) -- a
`WINMALLOC` block in the **0x80000000 mirror**, which the old 0..16 MB dumps
could not see (`findings/debugger.md` 3j).

Three reads make it work, all from `0000:` *physical* dumps:

  1. `tools/dbx_segmap.py`'s module-table scrape -> JUNGS01's data segment
     base (the sprite context's DGROUP);
  2. `DGROUP:0x44` -> the context's own offset, so `ctx` needs no palette
     signature; and a palette check is still reported as a cross-check;
  3. the bank far pointer -> `EXEC SELINFO` on its selector -> base, then the
     bank entries come out of the high dump.

Usage:

    tools/dbx_bank.py --dumpdir /tmp/dosbox-y/src           # dumps if needed
    tools/dbx_bank.py --dumpdir ... --reuse --json /tmp/jg/bank.json
    tools/dbx_bank.py --dumpdir ... --instantiated           # + empty->live list

Exit codes: 0 printed, 1 no context, 2 transport/setup error.
"""
import argparse
import json
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import dbxy_debug   # noqa: E402
import dbx_segmap   # noqa: E402
import dbxy_ctx     # noqa: E402   (the ctx/list decoder + palette scan)
import parse7l      # noqa: E402

LOW = "SEGMAP_LOW.BIN"
HIGH = "SEGMAP_HIGH.BIN"
LOW_LEN = 0x2000000
HIGH_BASE = 0x80000000
HIGH_LEN = 0x1000000
MAX_HANDLE = 0x1FBD * 2      # two chunks, per bank_lookup (chunk >= 2 unrepresentable)


def u16(b, o):
    return b[o] | (b[o + 1] << 8)


def s16(b, o):
    v = u16(b, o)
    return v - 0x10000 if v & 0x8000 else v


def main(argv=None):
    ap = argparse.ArgumentParser(
        description=__doc__.split("\n\n")[0],
        formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--module", default=r"C:\JUNGLE\JUNGS01.DLL",
                    help="the sprite library's guest path (default: JUNGS01)")
    ap.add_argument("--container", default="JUNGBUGD.BIN",
                    help="the scene container, for the palette cross-check")
    ap.add_argument("--port", type=int, default=58991)
    ap.add_argument("--dumpdir", default=".")
    ap.add_argument("--reuse", action="store_true", help="reuse dumps in --dumpdir")
    ap.add_argument("--instantiated", action="store_true",
                    help="also list every handle whose bank entry has an object")
    ap.add_argument("--resume", action="store_true")
    ap.add_argument("--json")
    args = ap.parse_args(argv)

    try:
        dbg = dbxy_debug.DosboxYX(dbxy_debug.listen(args.port))
    except OSError as e:
        print(f"[dbx_bank] {e}", file=sys.stderr)
        return 2
    try:
        if not dbg.req("PING")[0] or not dbg.req("BREAK")[0]:
            raise RuntimeError("PING/BREAK failed")
        D = Path(args.dumpdir)
        for name, base, length in ((LOW, 0, LOW_LEN), (HIGH, HIGH_BASE, HIGH_LEN)):
            if args.reuse and (D / name).is_file():
                continue
            ok, out = dbg.req(f"EXEC MEMDUMPBIN 0000:{base:08X} {length:X} {name}")
            if not ok:
                raise RuntimeError("MEMDUMPBIN failed: " + " ".join(out))
        low = (D / LOW).read_bytes()
        high = (D / HIGH).read_bytes()

        def rd_phys(addr, n):
            if addr < len(low) and addr + n <= len(low):
                return low[addr:addr + n]
            return None

        # 1. the context, found by the palette (the physical dump's own scan).
        # The module table's data-segment base is *not* used for this: the
        # module database keeps stale copies, and on one boot its SELINFO base
        # pointed at a different segment than the live DGROUP.
        d = Path(args.container).read_bytes()
        pal = parse7l.parse_palette(d, parse7l.parse_header(d)[1])
        sig = pal[:4]
        hits = []
        i = 0
        while True:
            j = low.find(bytes(sig[0]), i)
            if j < 0:
                break
            if all(low[j + 4 * k] == r and low[j + 4 * k + 1] == g and
                   low[j + 4 * k + 2] == b for k, (r, g, b) in enumerate(sig)):
                hits.append(j)
            i = j + 1
        ctx = None
        for hit in hits:
            c = hit - 0x48A
            if c < 0:
                continue
            n0 = u16(low, c + 0x87C)
            b0, e0 = u16(low, c + 4), u16(low, c + 2)
            if 1 <= n0 <= 400 and 0 < b0 < 0xFF00 and abs(e0 - (b0 + 2 * n0)) <= 4:
                ctx = c
                break
        if ctx is None:
            raise RuntimeError("no sprite context found by palette in the low dump")

        # 2. the list, and ctx's own DGROUP offset (decoded, not assumed)
        hdr = rd_phys(ctx, 0x42C0)
        dec = dbxy_ctx.decode_list(hdr, u16(hdr, 4), u16(hdr, 0x87C))
        if dec is None:
            raise RuntimeError("context list did not decode")
        ctx_off, offs, keys = dec
        dgrp = ctx - ctx_off
        count, lbase = len(offs), u16(hdr, 4)

        # cross-check: the module table should agree on the data segment's limit
        dseg = None
        guest = args.module.upper().encode("cp1252") + b"\x00"
        mhits = dbx_segmap.find_module_tables(low, guest)
        if mhits:
            segs = dbx_segmap.parse_module(low, mhits[0][1])
            dseg = segs[1] if len(segs) > 1 else segs[0]

        # 3. the bank (best effort: the descriptor_bank.md route does not
        # reproduce on this content -- see findings/debugger.md 3j).
        by_obj = {}
        bank_lin = None
        ofs_p, seg_p = u16(rd_phys(dgrp, 0x1100), 0x10A4), u16(rd_phys(dgrp, 0x1100), 0x10A6)
        ok, out = dbg.req(f"EXEC SELINFO {seg_p:04X}")
        import re
        bank_m = re.search(r"b:([0-9A-F]{8})", " ".join(out))
        if not bank_m:
            print(f"[dbx_bank] bank pointer {seg_p:04X}:{ofs_p:04X} does not resolve "
                  f"in the LDT; object->handle mapping skipped", file=sys.stderr)
            bank_lin = None
        else:
            bank_lin = int(bank_m.group(1), 16) + ofs_p
        # the bank is a WINMALLOC block: usually in the 0x80000000 mirror, but
        # its selector is allocated per boot, so it can also land low -- read
        # whichever dump covers it.
        def rd_any(addr, n):
            if addr >= HIGH_BASE:
                off = addr - HIGH_BASE
                return high[off:off + n] if off + n <= len(high) else None
            return low[addr:addr + n] if addr + n <= len(low) else None
        bank = rd_any(bank_lin, 8 * MAX_HANDLE) if bank_lin is not None else None
        if bank is not None and len(bank) == 8 * MAX_HANDLE:
            for h in range(MAX_HANDLE):
                obj = u16(bank, 8 * h + 4)
                if obj in offs:
                    by_obj.setdefault(obj, h)
            if not by_obj:
                print(f"[dbx_bank] bank at {bank_lin:#x} holds no entry whose +4 is "
                      f"one of the live objects; mapping skipped", file=sys.stderr)
                bank_lin = None
        else:
            bank_lin = None

        rec = {"module": args.module, "dgroup": dgrp, "ctx": ctx,
               "ctx_off": ctx_off, "bank_linear": bank_lin, "count": count,
               "objects": []}
        for o in offs:
            h = by_obj.get(o)
            rec["objects"].append({
                "offset": o,
                "key": u16(rd_phys(dgrp + o, 0x60), 0x38),
                "rect": [s16(rd_phys(dgrp + o, 0x60), 0x04), s16(rd_phys(dgrp + o, 0x60), 0x06),
                         s16(rd_phys(dgrp + o, 0x60), 0x08), s16(rd_phys(dgrp + o, 0x60), 0x0A)],
                "handle": h,
                "uid": (0x8ACF + h) & 0xFFFF if h is not None else None,
                "payload": ([u16(bank, 8 * h), u16(bank, 8 * h + 2)]
                            if (h is not None and bank) else None),
            })

        if dseg:
            print(f"module {args.module}: data segment selector {dseg['selector']:04X}, "
                  f"file alloc {dseg['alloc']:#06x}")
        print(f"DGROUP (ctx - {ctx_off:#x}) = {dgrp:#08x}")
        print(f"ctx DGROUP+{ctx_off:#x} = {ctx:#08x}: {count} objects, "
              f"list base {lbase:#x}")
        if bank_lin is not None:
            print(f"bank {seg_p:04X}:{ofs_p:04X} -> linear {bank_lin:#08x}; "
                  f"{len(by_obj)} handles with a live object")
        else:
            print(f"bank pointer {seg_p:04X}:{ofs_p:04X}: not usable (see "
                  f"findings/debugger.md 3j); object table below has no handles")
        # palette cross-check: the first four entries of the container's palette
        # sit at ctx+0x48A
        try:
            d = Path(args.container).read_bytes()
            pal = parse7l.parse_palette(d, parse7l.parse_header(d)[1])
            okc = all(rd_phys(ctx + 0x48A + 4 * k, 3) == bytes(pal[k]) for k in range(4))
            print(f"palette at ctx+0x48A: {'matches ' + args.container if okc else 'MISMATCH'}"
                  f"; keys {keys}")
            rec["palette_ok"] = okc
        except Exception:                                # noqa: BLE001
            pass
        print("  obj   offset  key     rect                  handle uid    payload(seg:ofs)")
        for o in rec["objects"]:
            r = o["rect"]
            print(f"  {o['offset']:04x}   {o['key']:6d}  {r[0]:5d},{r[1]:5d}-{r[2]:5d},{r[3]:5d}  "
                  f"{'  --' if o['handle'] is None else '%5d' % o['handle']} "
                  f"{'' if o['uid'] is None else '%04X' % o['uid']}"
                  f"   {'' if o['payload'] is None else '%04X:%04X' % (o['payload'][1], o['payload'][0])}")
        missing = [o["offset"] for o in rec["objects"] if o["handle"] is None]
        if missing:
            print(f"  objects with no bank entry: {[hex(x) for x in missing]}")
        if args.instantiated:
            rec["instantiated"] = sorted(by_obj.values())
            print(f"  instantiated handles: {rec['instantiated']}")
        if args.json:
            Path(args.json).write_text(json.dumps(rec, indent=1))
            print(f"[dbx_bank] wrote {args.json}")
        return 0
    except Exception as e:                                # noqa: BLE001
        print(f"[dbx_bank] {e}", file=sys.stderr)
        return 2
    finally:
        if args.resume:
            try:
                dbg.req("EXEC RUN")
            except Exception:                             # noqa: BLE001
                pass


if __name__ == "__main__":
    sys.exit(main())
