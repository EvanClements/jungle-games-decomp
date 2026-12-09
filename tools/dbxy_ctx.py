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

The list the header points at is a **sorted array of distinct object offsets**
(the create path keeps it ordered by `obj+0x38`, `findings/sprite_object_struct.md`),
and those offsets are **DGROUP** offsets -- the engine walks them with
DS = JUNGS01's DGROUP -- so the array lives at `DGROUP:base`, i.e. `base - ctx_off`
bytes into a window that starts at `ctx`. `ctx_off` is a build constant (0x4A
here); this tool detects it by requiring the entries to be distinct, inside the
0x42C0 segment and sorted, and prints it. `--objects` decodes each entry
(rect, group key, behaviour record, flags) and `--diff` compares two `--json`
dumps by set, which is how the F1 card build was measured: +6 created, -2
removed, +4 net.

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
BLOCK = 0x42C0           # the whole sprite context segment (JUNGS01 DGROUP)
CTX_OFF_MAX = 0x60       # ctx lives at a small DGROUP offset (0x4A on this build)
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


def s16(b, o):
    v = u16(b, o)
    return v - 0x10000 if v & 0x8000 else v


# The list fields (ctx+0 cursor, +2 end, +4 base) and every list *entry* are
# DGROUP offsets, not ctx-relative ones: S_001 walks them with DS = the DGROUP
# segment (`mov bx,[bx]` / `cmp [bx+2],ax`, JUNGS01 1000:0052-0068) and the
# create path recomputes `end = base + 2*count` the same way (1000:1178-1183).
# So the list lives at DGROUP:base, which is `base - ctx_off` bytes into a
# window that starts at ctx. ctx_off is a build constant (0x4A here); detect it
# by requiring the entries to be distinct, inside the segment, and sorted by
# `obj+0x38` -- which is what the sorted insert at 1000:1122-1162 maintains.
def decode_list(blk, base, count):
    """Return (ctx_off, [object offsets], [sort keys]) or None.

    `blk` is a window starting at ctx (blk[0] = DGROUP:ctx_off) and long enough
    to reach past `base`.
    """
    if count < 1 or count > 0xFA or base < 2:
        return None
    best = None
    for off in range(0, CTX_OFF_MAX + 1):
        wi = base - off                      # window index of DGROUP:base
        if wi < 0 or wi + 2 * count > len(blk):
            continue
        offs = [u16(blk, wi + 2 * i) for i in range(count)]
        if any(o < 4 or o + 0x60 > BLOCK for o in offs):
            continue
        if len(set(offs)) != count:
            continue
        keys = []
        for o in offs:
            p = o - off + 0x38               # window index of obj+0x38
            if p < 0 or p + 2 > len(blk):
                keys = None
                break
            keys.append(u16(blk, p))
        if not keys or any(a > b for a, b in zip(keys, keys[1:])):
            continue
        # A wrong offset can still land on an all-zero key column, and zeros
        # sort vacuously -- prefer the candidate that finds real groups (the
        # shipped scenes always have several, and ties are broken by how many
        # distinct keys it exposes).
        score = (sum(1 for k in keys if k), len(set(keys)))
        if best is None or score > best[0]:
            best = (score, off, offs, keys)
    return (best[1], best[2], best[3]) if best else None


def record(ctx, hdr, pal, want_hooks, want_objects=False):
    """Build the context record from a 0x900-byte read, or None if it is not one."""
    n, base, end, cur = (u16(hdr, CTX_COUNT), u16(hdr, 4), u16(hdr, 2), u16(hdr, 0))
    if not (1 <= n <= 400 and 0 < base < 0xFF00 and abs(end - (base + 2 * n)) <= 4):
        return None
    rec = {"ctx": ctx, "count": n, "cursor": cur, "list_base": base,
           "list_end": end, "frame": u16(hdr, CTX_FRAME)}
    dec = decode_list(hdr, base, n)
    if dec:
        rec["ctx_off"], rec["offsets"], rec["keys"] = dec
        rec["distinct_offsets"] = len(set(rec["offsets"]))
        if want_objects:
            objs = []
            for o in rec["offsets"]:
                p = o - rec["ctx_off"]
                if p + 0x58 > len(hdr):
                    continue
                objs.append({"off": o, "key": u16(hdr, p + 0x38),
                             "x": s16(hdr, p + 4), "y": s16(hdr, p + 6),
                             "r": s16(hdr, p + 8), "b": s16(hdr, p + 0x0A),
                             "rec": u16(hdr, p + 0x34),
                             "f4e": hdr[p + 0x4E], "f5b": hdr[p + 0x5B],
                             "f5c": hdr[p + 0x5C]})
            rec["objects"] = objs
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
    ap.add_argument("--objects", action="store_true",
                    help="print the object table (offset, group key, rect, flags)")
    ap.add_argument("--diff", metavar="JSON",
                    help="compare against a previous --json dump and list added/removed")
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
    win = BLOCK + CTX_OFF_MAX if (args.objects or args.diff) else WIN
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
            ok, out = dbg.req(f"EXEC MEMDUMPBIN {FLAT_SEL}:{args.ctx:X} {win:X} {name}")
            if not ok:
                raise RuntimeError("MEMDUMPBIN failed: " + " ".join(out))
            hdr = (Path(args.dumpdir) / name).read_bytes()
            rec = record(args.ctx, hdr, pal, args.check_hooks, args.objects)
        else:
            rd = Reader(dbg, args.dumpdir, args.chunk, args.memsize << 20)
            rd.dump(args.reuse)
            hits = rd.scan(pal)
            print(f"[dbxy_ctx] palette hits: {[hex(h) for h in hits] or 'none'}")
            for hit in hits:
                ctx = hit - 0x48A
                if ctx < 0:
                    continue
                hdr = rd.read(ctx, win)
                if hdr is None:
                    print(f"  hit {hit:#x} -> ctx {ctx:#x}: straddles a chunk")
                    continue
                cand = record(ctx, hdr, pal, args.check_hooks, args.objects)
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
        print(f"list: {len(rec['offsets'])} entries, {rec['distinct_offsets']} distinct, "
              f"ctx at DGROUP+{rec['ctx_off']:#x}, base {rec['list_base']:#x}")
        print("  " + ' '.join(f"{o:04x}" for o in rec["offsets"]))
        print("  keys " + ' '.join(str(k) for k in rec["keys"]))
    else:
        print("list: undecodable (no ctx offset makes the entries distinct+sorted)")
    for o in rec.get("objects", []):
        print(f"  obj {o['off']:04x} key {o['key']:6d}  rect {o['x']:5d},{o['y']:5d}"
              f" - {o['r']:5d},{o['b']:5d}  rec {o['rec']:#06x}"
              f"  f4e {o['f4e']:3d} f5b {o['f5b']:3d} f5c {o['f5c']:3d}")
    if args.diff:
        old = json.loads(Path(args.diff).read_text())
        before = set(old.get("offsets") or [])
        now = set(rec.get("offsets") or [])
        if before:
            added = sorted(now - before)
            gone = sorted(before - now)
            print(f"diff vs {args.diff}: {len(before)} -> {len(now)}  "
                  f"added {len(added)} {[f'{o:04x}' for o in added]}  "
                  f"removed {len(gone)} {[f'{o:04x}' for o in gone]}")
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
