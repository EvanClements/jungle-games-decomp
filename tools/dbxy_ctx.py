#!/usr/bin/env python3
"""Read the Sprite-library context (object count, palette) from dosbox-y.

Why this exists: `tools/oracle_objects.py` does this on the calibrated oracle
through the Lua sandbox, which cannot address anything above 1 MB and wedges a
running guest on its REST route. The debugger-capable engine (`salva/dosbox-y`,
see `findings/debugger.md`) can read *any* linear address through the GDT's own
flat code selector, so this tool talks to the debugger instead:

    EXEC MEMDUMPBIN 28:<linear> <len> <name>     # 0x0028 = base 0, limit 4 GB

Find the context by its palette (`findings/debugger.md` 3e): dump RAM in
`--chunk` blocks, look for the container palette's first four entries at
`ctx+0x48A`, then validate the header (`count`, `end == base + 2*count`). Both
matters: the same bytes can appear at a second linear address (an alias no
selector covers), and a palette-shaped coincidence is common enough that four
false hits turned up in 16 MB.

The context is a 0x42C0 Win16 data segment, *not* a 64 KB block, and one 0x900
read covers everything this tool reports:

    ctx+0x000  u16 list cursor      ctx+0x462  u8[256*4] palette (v -> entry v-10)
    ctx+0x002  u16 list end         ctx+0x87C  u16 object count
    ctx+0x004  u16 list base        ctx+0x882  u16 frame/pause word

and the three callback far pointers JUNGLE's sprite-system init installs live
at `ctx+0x0C` (message), `+0x10` (animation stepper) and `+0x14` (the sprite
load/release hook) -- `--check-hooks` prints them, which is what proves a block
is the app's context rather than a palette-shaped look-alike.

Usage:

  # the emulator is the TCP *client*: start it after this tool, or stop the
  # client that holds the socket first (it reconnects):  pkill -f dbxy_debug.py
  tools/dbxy_ctx.py --container JUNGBUGD.BIN --dumpdir /tmp/dosbox-y/src

  tools/dbxy_ctx.py --container JUNGBUGD.BIN --ctx 0x7348A   # skip the 16 MB scan
  tools/dbxy_ctx.py --container JUNGBUGD.BIN --ldt           # + covering selector
  tools/dbxy_ctx.py --container JUNGBUGD.BIN --resume        # let the guest run on
  tools/dbxy_ctx.py --container JUNGBUGD.BIN --ctx 0x7348A --watch 2500 --seconds 120
                                                             # trace count vs time

The dumps land in the *emulator's* working directory (the debugger uppercases
the whole command line, so a path like /tmp/x becomes /TMP/X): pass its cwd as
`--dumpdir`. `--reuse` rescans the dumps already there instead of dumping again,
which makes repeated queries free.

Exit codes: 0 one context found, 1 none, 2 usage or transport error.
"""
import argparse
import json
import os
import re
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import dbxy_debug  # noqa: E402  (the debugger transport)
import parse7l     # noqa: E402  (container palette)

CHUNK = 0x100000
WIN = 0x900              # one read covers palette + count + list + hooks
CTX_PALETTE = 0x462
CTX_COUNT = 0x87C
CTX_FRAME = 0x882
FLAT_SEL = "28"
HOOKS = (("ctx+0x0C", 0x0C, "message dispatch (S_035)"),
         ("ctx+0x10", 0x10, "animation stepper (S_050)"),
         ("ctx+0x14", 0x14, "sprite load/release hook (S_059)"))


def u16(b, o):
    return b[o] | (b[o + 1] << 8)


def container_palette(path):
    d = Path(path).read_bytes()
    _h, slots = parse7l.parse_header(d)
    return parse7l.parse_palette(d, slots)


def find_palette(hits, data, off, pal):
    """Append linear addresses where pal[0..3] sits at its 4-byte stride."""
    if len(pal) < 4:
        return
    key = bytes(pal[0])
    p = 0
    while True:
        i = data.find(key, p)
        if i < 0:
            return
        if all(data[i + 4 * k] == r and data[i + 4 * k + 1] == g and
               data[i + 4 * k + 2] == b
               for k, (r, g, b) in enumerate(pal[:4])):
            hits.append(off + i)
        p = i + 1


class Reader:
    """Chunked linear reads through the flat selector, cached on disk."""

    def __init__(self, dbg, dumpdir, chunk, total):
        self.dbg, self.dir = dbg, Path(dumpdir)
        self.chunk, self.total = chunk, total
        self.chunks = []

    def name(self, off):
        return f"DBXYCTX{off // self.chunk:03X}.BIN"

    def dump(self, reuse):
        for k in range((self.total + self.chunk - 1) // self.chunk):
            off = k * self.chunk
            path = self.dir / self.name(off)
            if reuse and path.is_file():
                pass
            else:
                ok, out = self.dbg.req(
                    f"EXEC MEMDUMPBIN {FLAT_SEL}:{off:X} {self.chunk:X} {self.name(off)}")
                if not ok:
                    raise RuntimeError("MEMDUMPBIN failed: " + " ".join(out))
            if not path.is_file():
                raise RuntimeError(f"dump {path} missing (wrong --dumpdir?)")
            self.chunks.append((off, str(path)))

    def read(self, addr, length):
        for off, path in self.chunks:
            size = os.path.getsize(path)
            if off <= addr and addr + length <= off + size:
                return Path(path).read_bytes()[addr - off:addr - off + length]
        return None

    def scan(self, pal):
        hits = []
        for off, path in self.chunks:
            find_palette(hits, Path(path).read_bytes(), off, pal)
        return hits


def parse_ldt(lines):
    out = []
    for i in range(len(lines) - 1):
        m = re.match(r"\s*([0-9A-F]{4}): b:([0-9A-F]{8}) type:\s*(\S+)", lines[i])
        if not m:
            continue
        m2 = re.search(r"l:([0-9A-F]{8}) dpl : (\d+)", lines[i + 1])
        if m2:
            out.append({"sel": int(m.group(1), 16), "base": int(m.group(2), 16),
                        "type": m.group(3), "limit": int(m2.group(1), 16),
                        "dpl": int(m2.group(2))})
    return out


def record(ctx, hdr, pal, want_hooks):
    """Build the context record from a 0x900-byte read, or None if it is not one."""
    n, base, end, cur = (u16(hdr, CTX_COUNT), u16(hdr, 4), u16(hdr, 2), u16(hdr, 0))
    if not (1 <= n <= 400 and 0 < base < 0xFF00 and abs(end - (base + 2 * n)) <= 4):
        return None
    rec = {"ctx": ctx, "count": n, "cursor": cur, "list_base": base,
           "list_end": end, "frame": u16(hdr, CTX_FRAME)}
    if base + 2 * n <= len(hdr):
        rec["offsets"] = [u16(hdr, base + 2 * i) for i in range(n)]
        rec["distinct_offsets"] = len({o for o in rec["offsets"] if o})
    # Entry v of the table is container entry v-10.
    rec["palette_entries"] = sum(
        1 for v in range(10, 10 + len(pal))
        if tuple(hdr[CTX_PALETTE + 4 * v:CTX_PALETTE + 4 * v + 3]) == pal[v - 10])
    rec["palette_expected"] = len(pal)
    if want_hooks:
        rec["hooks"] = [{"slot": label, "ofs": u16(hdr, off), "seg": u16(hdr, off + 2),
                         "role": role} for label, off, role in HOOKS]
    return rec


def watch(dbg, dumpdir, ctx, pal, period, seconds, want_hooks):
    """Re-read the one 0x900 window every `period` s and print count/palette.

    Each sample is BREAK -> MEMDUMPBIN -> RUN, so the guest runs between samples.
    The palette column is the scene identity (entry v = container v-10): the
    menu reads 8/229 against JUNGBUGD's palette, Bug Drop reads 229/229.
    """
    name = "DBXYCTXW.BIN"
    t0 = time.time()
    while True:
        if not dbg.req("BREAK")[0]:
            print("BREAK failed", file=sys.stderr)
            return 2
        ok, out = dbg.req(f"EXEC MEMDUMPBIN {FLAT_SEL}:{ctx:X} {WIN:X} {name}")
        if not ok:
            print("MEMDUMPBIN failed: " + " ".join(out), file=sys.stderr)
            return 1
        hdr = (Path(dumpdir) / name).read_bytes()
        rec = record(ctx, hdr, pal, want_hooks)
        el = time.time() - t0
        if not rec:
            print(f"{el:7.1f}  no context header", flush=True)
        else:
            print(f"{el:7.1f}  count {rec['count']:4d}  base {rec['list_base']:5d} "
                  f"end {rec['list_end']:5d}  frame {rec['frame']:5d}  "
                  f"palette {rec['palette_entries']}/{rec['palette_expected']}",
                  flush=True)
        dbg.req("EXEC RUN")
        if seconds and el >= seconds:
            return 0
        time.sleep(period)


def main(argv=None):
    ap = argparse.ArgumentParser(
        description=__doc__.split("\n\n")[0],
        formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--container", required=True,
                    help="the .BIN whose palette the scene painted (JUNGBUGD.BIN ...)")
    ap.add_argument("--port", type=int, default=58991,
                    help="must match [dosbox] mcp_server (default 58991)")
    ap.add_argument("--dumpdir", default=".",
                    help="the emulator's working directory (dumps land there)")
    ap.add_argument("--chunk", type=lambda s: int(s, 0), default=CHUNK,
                    help="dump block size in bytes (default 0x100000)")
    ap.add_argument("--memsize", type=lambda s: int(s, 0), default=16,
                    help="guest RAM in MB to scan (default 16)")
    ap.add_argument("--ctx", type=lambda s: int(s, 0),
                    help="known context address: skip the scan")
    ap.add_argument("--reuse", action="store_true",
                    help="re-scan the dumps already in --dumpdir")
    ap.add_argument("--check-hooks", action="store_true",
                    help="print the three callback far pointers at ctx+0x0C/10/14")
    ap.add_argument("--ldt", action="store_true",
                    help="print the LDT selector(s) covering the context")
    ap.add_argument("--resume", action="store_true",
                    help="EXEC RUN when done (otherwise the guest stays stopped)")
    ap.add_argument("--watch", type=int, default=0, metavar="MS",
                    help="after locating the context, re-sample it every MS ms")
    ap.add_argument("--seconds", type=float, default=0,
                    help="stop --watch after this many seconds")
    ap.add_argument("--json", help="write the record here as well")
    args = ap.parse_args(argv)

    pal = container_palette(args.container)
    try:
        dbg = dbxy_debug.DosboxYX(dbxy_debug.listen(args.port))
    except OSError as e:
        print(f"[dbxy_ctx] {e}", file=sys.stderr)
        return 2

    rec = None
    try:
        if not dbg.req("PING")[0]:
            raise RuntimeError("PING failed")
        if not dbg.req("BREAK")[0]:
            raise RuntimeError("BREAK failed")

        if args.ctx:
            name = "DBXYCTXHDR.BIN"
            ok, out = dbg.req(f"EXEC MEMDUMPBIN {FLAT_SEL}:{args.ctx:X} {WIN:X} {name}")
            if not ok:
                raise RuntimeError("MEMDUMPBIN failed: " + " ".join(out))
            hdr = (Path(args.dumpdir) / name).read_bytes()
            rec = record(args.ctx, hdr, pal, args.check_hooks)
        else:
            rd = Reader(dbg, args.dumpdir, args.chunk, args.memsize << 20)
            rd.dump(args.reuse)
            hits = rd.scan(pal)
            print(f"[dbxy_ctx] palette hits: {[hex(h) for h in hits] or 'none'}")
            for hit in hits:
                ctx = hit - 0x48A
                if ctx < 0:
                    continue
                hdr = rd.read(ctx, WIN)
                if hdr is None:
                    print(f"  hit {hit:#x} -> ctx {ctx:#x}: straddles a chunk")
                    continue
                cand = record(ctx, hdr, pal, args.check_hooks)
                if cand:
                    rec = cand
                    break
                print(f"  hit {hit:#x} -> ctx {ctx:#x}: not a context "
                      f"(count/base/end do not cohere)")

        if rec and args.ldt:
            ok, lines = dbg.req("EXEC LDT")
            if ok:
                rec["ldt"] = [d for d in parse_ldt(lines)
                              if d["base"] and d["base"] <= rec["ctx"] and
                              d["base"] + d["limit"] >= rec["ctx"] + WIN]
    except Exception as e:                                # noqa: BLE001
        print(f"[dbxy_ctx] {e}", file=sys.stderr)
        return 2
    finally:
        if args.resume:
            try:
                dbg.req("EXEC RUN")
            except Exception:                             # noqa: BLE001
                pass

    if not rec:
        print("[dbxy_ctx] no Sprite context found", file=sys.stderr)
        return 1

    print(f"ctx {rec['ctx']:#x}  objects {rec['count']}  cursor {rec['cursor']}  "
          f"base {rec['list_base']}  end {rec['list_end']}  frame {rec['frame']}")
    print(f"palette {rec['palette_entries']}/{rec['palette_expected']} entries of "
          f"{Path(args.container).name} match")
    if "offsets" in rec:
        filled = sum(1 for o in rec["offsets"] if o)
        print(f"list: {filled}/{len(rec['offsets'])} non-zero, "
              f"{rec['distinct_offsets']} distinct "
              f"({', '.join(f'{o:04x}' for o in rec['offsets'][:20])}"
              f"{' ...' if len(rec['offsets']) > 20 else ''})")
    for h in rec.get("hooks", []):
        print(f"  {h['slot']}: {h['ofs']:04x}:{h['seg']:04x}  {h['role']}")
    for d in rec.get("ldt", []):
        print(f"  LDT {d['sel']:04X}: base {d['base']:08X} limit {d['limit']:08X} "
              f"type {d['type']} dpl {d['dpl']}  (ctx at +{rec['ctx'] - d['base']:#x})")

    if args.json:
        Path(args.json).write_text(json.dumps(rec, indent=1))
        print(f"[dbxy_ctx] wrote {args.json}")

    if args.watch:
        return watch(dbg, args.dumpdir, rec["ctx"], pal, args.watch / 1000.0,
                     args.seconds, args.check_hooks)
    return 0


if __name__ == "__main__":
    sys.exit(main())
