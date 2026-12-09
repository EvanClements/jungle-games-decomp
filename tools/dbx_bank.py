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
    ap.add_argument("--exe", default="C:\\JUNGLE\\JUNGLE.EXE",
                    help="the EXE whose DGROUP holds the bank pointer")
    ap.add_argument("--dseg-sel", type=lambda s: int(s, 0),
                    help="skip the module-table dump and use this data selector")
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

        # 1. JUNGS01's data segment selector, from the in-memory module table
        guest = args.module.upper().encode("cp1252") + b"\x00"
        hits = dbx_segmap.find_module_tables(low, guest)
        if not hits:
            raise RuntimeError(f"no module table for {args.module}")
        segs = dbx_segmap.parse_module(low, hits[0][1])
        dseg = segs[1] if len(segs) > 1 else segs[0]
        dsel = args.dseg_sel if args.dseg_sel is not None else dseg["selector"]

        # 2. the context segment, read *through its selector*. This is not
        # cosmetic: `0000:<phys>` reads physical memory, while a `sel:off` read
        # goes through the descriptor and the page tables. On this guest the
        # DGROUP happens to be identity-mapped (so a 0000: dump has it), but the
        # descriptor bank is a WINMALLOC block whose selector base is a *linear*
        # address that maps elsewhere -- a physical dump of that address returns
        # unrelated RAM (that is what made three pointers look wrong in 3j).
        ok, out = dbg.req(f"EXEC MEMDUMPBIN {dsel:04X}:0 42C0 CTXSEG.BIN")
        if not ok:
            raise RuntimeError("MEMDUMPBIN of the context segment failed: " + " ".join(out))
        seg = (D / "CTXSEG.BIN").read_bytes()
        ctx_off = u16(seg, 0x44)
        dec = dbxy_ctx.decode_list(seg, u16(seg, ctx_off + 4), u16(seg, ctx_off + 0x87C))
        if dec is None:
            raise RuntimeError("context list did not decode")
        # decode_list returns the *window* offset it had to shift by; this
        # window starts at DGROUP:0, so that is 0 and the entries/keys are
        # already indexed correctly.
        _win, offs, keys = dec
        count = len(offs)
        lbase = u16(seg, ctx_off + 4)

        # 3. the bank. Its far pointer lives in **JUNGLE.EXE's** DGROUP, not in
        # the sprite library's: `FUN_1008_666a` is JUNGLE code and reads
        # DS:0x10A4/0x10A6, and at a breakpoint inside it DS is the EXE's DGROUP
        # (measured: DS=0x143F, i.e. the module table's dgroup_segid = 5 with
        # RPL 1, reading 08CF:0014). Reading the same offsets out of JUNGS01's
        # data segment returns its own unrelated data -- that is what made the
        # pointer look wrong in findings/debugger.md 3j.
        exe_guest = (args.exe or "C:\\JUNGLE\\JUNGLE.EXE").upper().encode("cp1252") + b"\x00"
        exe_hits = dbx_segmap.find_module_tables(low, exe_guest)
        if not exe_hits:
            raise RuntimeError(f"no module table for {args.exe}")
        exe_ne = exe_hits[0][1]
        exe_segs = dbx_segmap.parse_module(low, exe_ne)
        dgid = u16(low, exe_ne + 0x0E)          # NE header: DGROUP segment number
        if not (1 <= dgid <= len(exe_segs)):
            raise RuntimeError(f"implausible dgroup_segid {dgid}")
        exe_dsel = exe_segs[dgid - 1]["selector"]
        ok, out = dbg.req(f"EXEC MEMDUMPBIN {exe_dsel:04X}:10A0 10 DGLOBALS.BIN")
        if not ok:
            raise RuntimeError("MEMDUMPBIN of JUNGLE's DGROUP failed: " + " ".join(out))
        dg = (D / "DGLOBALS.BIN").read_bytes()
        ofs_p, seg_p = u16(dg, 4), u16(dg, 6)   # 0x10A4, 0x10A6
        ok, out = dbg.req(f"EXEC MEMDUMPBIN {seg_p:04X}:{ofs_p:04X} "
                          f"{8 * MAX_HANDLE:X} BANK.BIN")
        if not ok:
            raise RuntimeError("MEMDUMPBIN of the bank failed: " + " ".join(out))
        bank = (D / "BANK.BIN").read_bytes()
        by_obj = {}
        for h in range(min(MAX_HANDLE, len(bank) // 8)):
            obj = u16(bank, 8 * h + 4)
            if obj in offs:
                by_obj.setdefault(obj, h)
        bank_lin = None

        rec = {"module": args.module, "data_selector": dsel, "ctx_off": ctx_off,
               "bank": {"selector": seg_p, "offset": ofs_p}, "count": count,
               "objects": []}
        for i, o in enumerate(offs):
            h = by_obj.get(o)
            rec["objects"].append({
                "offset": o,
                "key": keys[i],
                "rect": [s16(seg, o + 0x04), s16(seg, o + 0x06),
                         s16(seg, o + 0x08), s16(seg, o + 0x0A)],
                "handle": h,
                "uid": (0x8ACF + h) & 0xFFFF if h is not None else None,
                "payload": ([u16(bank, 8 * h), u16(bank, 8 * h + 2)]
                            if (h is not None and bank) else None),
            })

        print(f"module {args.module}: data segment selector {dsel:04X} "
              f"(file alloc {dseg['alloc']:#06x}); ctx DGROUP+{ctx_off:#x}")
        print(f"{args.exe}: DGROUP selector {exe_dsel:04X} (dgroup_segid {dgid})")
        print(f"context: {count} objects, list base {lbase:#x}; "
              f"bank {seg_p:04X}:{ofs_p:04X} -> {len(by_obj)} of them have a bank entry")
        # palette cross-check through the same segment read
        try:
            d = Path(args.container).read_bytes()
            pal = parse7l.parse_palette(d, parse7l.parse_header(d)[1])
            okc = all(seg[ctx_off + 0x48A + 4 * k:ctx_off + 0x48A + 4 * k + 3] == bytes(pal[k])
                      for k in range(4))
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
