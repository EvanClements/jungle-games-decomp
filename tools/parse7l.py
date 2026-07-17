#!/usr/bin/env python3
"""Parser for 7th Level '7L' .BIN containers (Timon & Pumbaa's Jungle Games).

Verified structure (see PROJECT.md "7L container format"):

  0x000  '7L' magic, u16 version (0x011E), u32 = 2
  0x054  u32 = 2
  0x060  u32 size of the directory section (== slot 5 size)
  0x0BE  nine {u32 offset, u32 size} slots, in file order:
           slot 0: resource index table (10-byte records)
           slot 1: (unused/0 in all shipped files)
           slot 2: (unused/0 in all shipped files)
           slot 3: small table, purpose TBD (absent in some files)
           slot 4: name/string table (NUL-separated)
           slot 5: directory / command stream (tagged records; script-like)
           slot 6: palette (u8 R,G,B,0 per entry; typically 236 entries)
           slots 7-8: (unused/0)
  0x110  resource heap; index offsets are relative to this base.
         Heap ends exactly at slot 0's file offset.

Index record: {u16 type, u32 offset, u32 size}, offset relative to 0x110.
Resource types seen: 1 (RLE sprite/image, partially decoded), 7 (large
high-entropy blob, likely audio), 9/10/13/15 (small-alphabet data, TBD),
14 (misc structs; resource #0 is a scene descriptor with dimensions).
"""
import struct
import sys
from collections import Counter
from pathlib import Path

HEAP_BASE = 0x110
SLOT_TABLE = 0xBE
SLOT_NAMES = [
    "index", "unused1", "unused2", "small", "names",
    "directory", "palette", "unused7", "unused8",
]


def parse_header(d):
    if d[:2] != b"7L":
        raise ValueError("not a 7L container")
    version = struct.unpack_from("<H", d, 2)[0]
    slots = []
    for i in range(9):
        off, size = struct.unpack_from("<II", d, SLOT_TABLE + 8 * i)
        slots.append((off, size))
    return version, slots


def parse_index(d, slots):
    off, size = slots[0]
    recs = []
    for i in range(size // 10):
        t, o, s = struct.unpack_from("<HII", d, off + 10 * i)
        recs.append((t, o, s))
    return recs


def parse_names(d, slots):
    off, size = slots[4]
    if not size:
        return []
    return [s.decode("ascii", "replace") for s in d[off:off + size].split(b"\0") if s]


def parse_palette(d, slots):
    off, size = slots[6]
    return [tuple(d[off + 4 * i:off + 4 * i + 3]) for i in range(size // 4)]


# ---------------------------------------------------------------------------
# Directory / command-stream records.
#
# Framing recovered from the engine's own record-size function, JUNGLE.EXE
# file offset 0xD478 ("RecordSize"): {u16 tag} first, then a per-tag rule.
# Sizes below are TOTAL record bytes including the tag word. Tags absent
# from this table return size 0 in the engine (its callers treat 0 as
# "stop"): those records are compound/context-dependent (e.g. 0x59, 0x4A,
# 0x4F own trailing data such as 0x8000-flagged UID arrays) and are consumed
# by higher-level code, not by the linear RecordSize walk.
#
# The stream is NOT one flat script: the engine partitions it into per-UID
# sub-streams, each described by an 8-byte descriptor {far ptr, u16 len}
# reached via UID lookup (UID < 0x13FE: table DS:0x151E; 0x13FE..0x159E:
# reversed table DS:0x27FC; > 0x159E: +0x7531). See JUNGLE.EXE 0xD6FE
# (record counter) and 0xE236 (nth-record fetch, verifies resource type 9).
# ---------------------------------------------------------------------------
RECORD_SIZES = {}
for _tags, _sz in [
    ((0x00,), 4),                                     # end-of-block + u16 id (empirical)
    ((0x02, 0x03, 0x09, 0x0A, 0x0B, 0x0E, 0x15, 0x1D, 0x1F, 0x23, 0x25,
      0x35, 0x40, 0x43, 0x51, 0x5D, 0x60, 0x6A), 4),
    ((0x04, 0x12, 0x16, 0x17, 0x21), 18),
    ((0x05, 0x0F, 0x1E, 0x24, 0x27, 0x28, 0x29, 0x2E, 0x34, 0x39, 0x3A,
      0x3F, 0x55), 8),
    ((0x06, 0x11, 0x5C), 14),
    ((0x07, 0x22, 0x2A, 0x30, 0x3B, 0x3C, 0x46, 0x50, 0x53, 0x58), 10),
    ((0x08,), 28),
    ((0x0C, 0x13, 0x18, 0x31, 0x36, 0x37, 0x4B, 0x61), 12),
    ((0x0D, 0x2C, 0x2D, 0x45), 2),
    ((0x10,), 24),
    ((0x14, 0x19, 0x1A, 0x1B, 0x1C, 0x20, 0x2F, 0x41, 0x42, 0x44, 0x47,
      0x48, 0x49, 0x54, 0x57, 0x5E), 6),
    ((0x32,), 20),
    ((0x38,), 32),
    ((0x3D, 0x52, 0x56, 0x77), 16),
    ((0x3E,), 22),
]:
    for _t in _tags:
        RECORD_SIZES[_t] = _sz


# Per-tag classification derived from the executor's per-tag handlers
# (JUNGLE.EXE 0xD904 tag switch, table @ 0xD93A) + the imports each handler
# calls (relocations x exports join in ne_analysis.duckdb; full notes in the
# DB table `stream_tag_ops`). Sparse on purpose: only tags with a confident
# subsystem/meaning. S_/A_ = JUNGS01 (sprite) / JUNGA01 (audio) ordinals.
TAG_LABELS = {
    0x00: "end-block", 0x01: "op1-var", 0x02: "CREATE-obj", 0x03: "DESTROY-obj",
    0x05: "sprite", 0x08: "audio", 0x09: "audio", 0x0A: "sprite", 0x0B: "sprite",
    0x0D: "cond-5aac", 0x0E: "audio", 0x0F: "audio", 0x12: "audio-file",
    0x13: "timer", 0x19: "sprite", 0x1C: "sprite", 0x1D: "set-g14e6",
    0x21: "debugstr", 0x23: "set-g14e8", 0x24: "sprite", 0x27: "sprite",
    0x28: "sprite", 0x2A: "sprite", 0x2C: "END", 0x2D: "NOP", 0x2F: "window",
    0x31: "getangle", 0x32: "math", 0x34: "file", 0x37: "sprite",
    0x38: "alloc", 0x3B: "bind-res", 0x3C: "bind-res", 0x3E: "intersect",
    0x3F: "sprite", 0x40: "set-g14e2", 0x41: "trig", 0x42: "trig",
    0x44: "sprite", 0x45: "mmio", 0x47: "sprite", 0x48: "set-reg",
    0x4B: "sprite", 0x4C: "STMT", 0x4D: "IF", 0x4E: "scene-link",
    0x4F: "IF2", 0x59: "EXPR", 0x2B: "switch-uid",
    0x50: "audio", 0x51: "audio", 0x5C: "audio", 0x5D: "audio-ctl",
    0x60: "sprite", 0x61: "sprite", 0x6A: "set-g40b0", 0x77: "set-strbuf",
}


# ---------------------------------------------------------------------------
# Expression bytecode (RPN), evaluated by JUNGLE.EXE 0x2DD2 with a value
# stack at DS:0x70E (index DS:0x40AC). Token dispatch: 39-case jump table at
# file 0x2E0A (tokens 0x01..0x27, 0x00 terminates, result = top of stack).
# Tags 0x4C (statement), 0x4D/0x4F (if), 0x59 (expr statement) carry this
# bytecode; 0x4C prologue records decode to e.g. "v0001 = 0".
# ---------------------------------------------------------------------------
def decode_expr(b):
    """Disassemble RPN expression bytecode to a readable string."""
    out = []
    i = 0
    BIN = {0x11: "+", 0x12: "-", 0x13: "*", 0x14: "/", 0x15: "%",
           0x16: "==", 0x17: "<=", 0x18: "<", 0x19: ">=", 0x1A: ">",
           0x1B: "!=", 0x1C: "&&", 0x1D: "||", 0x1E: "&", 0x1F: "|",
           0x20: "^"}
    UN = {0x0E: "neg", 0x0F: "!", 0x10: "~", 0x21: "++pre", 0x22: "post++",
          0x23: "--pre", 0x24: "post--", 0x27: "dup*"}
    while i < len(b):
        t = b[i]
        if t == 0x00:
            out.append(";")
            i += 1
        elif t in (0x01, 0x02, 0x04):
            v = struct.unpack_from("<H", b, i + 1)[0]
            out.append({0x01: str(v), 0x02: f"v{v:04x}",
                        0x04: f"&v{v:04x}"}[t])
            i += 3
        elif t == 0x03:
            out.append("arr[]")
            i += 1
        elif t == 0x05:
            out.append("*")
            i += 1
        elif t == 0x06:
            out.append("idx&")
            i += 1
        elif t == 0x08:
            out.append("=")
            i += 1
        elif t == 0x0C:
            # fn id = stack value below the argc args: 0x1B..0x8C = engine
            # builtin (0x1E32), > 0x8C = external table (0x2CF0). First
            # operand word unused by the dispatcher (0x2CB4).
            _, argc = struct.unpack_from("<HH", b, i + 1)
            out.append(f"callfn(argc={argc})")
            i += 5
        elif t == 0x0D:
            # call script-defined function (0x2D3E): pushes a locals frame
            # of frame_size words (locals = uid range 0x13FE..0x159E),
            # copies argc args in, runs the callee sub-stream; tag 0x59's
            # store to DS:0x40AE is the return value.
            frame, argc = struct.unpack_from("<HH", b, i + 1)
            out.append(f"callscript(frame={frame},argc={argc})")
            i += 5
        elif t in (0x25, 0x26):
            skip = struct.unpack_from("<H", b, i + 1)[0]
            out.append(f"{'||skip' if t == 0x25 else '&&skip'}{skip}")
            i += 3
        elif t in BIN:
            out.append(BIN[t])
            i += 1
        elif t in UN:
            out.append(UN[t])
            i += 1
        elif t in (0x07, 0x09, 0x0A, 0x0B):
            i += 1  # no-ops in the engine
        else:
            out.append(f"?{t:02x}?")
            i += 1
    return " ".join(out)


def record_size(s, i):
    """Total size of the record at s[i:], per the engine's RecordSize.
    Returns 0 for tags the engine also reports as 0 (compound/unknown)."""
    tag = struct.unpack_from("<H", s, i)[0]
    if tag == 0x01:                       # variable: (byte[5] + 3) * 2
        return (s[i + 5] + 3) * 2
    if tag == 0x4C:                       # u16 total length at +2
        return struct.unpack_from("<H", s, i + 2)[0]
    if tag == 0x4D:                       # u16 total length at +4
        return struct.unpack_from("<H", s, i + 4)[0]
    if tag == 0x4E:                       # scene-linkage; u16 total at +6 (empirical)
        return struct.unpack_from("<H", s, i + 6)[0]
    if tag == 0x4F:                       # if-variant: {skip@+2, size@+4, expr}
        return struct.unpack_from("<H", s, i + 4)[0]
    if tag == 0x59:                       # expression statement {size@+2, RPN}
        return struct.unpack_from("<H", s, i + 2)[0]
    if tag == 0x2B:                       # switch-on-uid: match table at +[+4],
        tbl = struct.unpack_from("<H", s, i + 4)[0]     # count byte at +8,
        cnt = s[i + 8]                                  # 6-byte entries
        return tbl + 2 + cnt * 6
    return RECORD_SIZES.get(tag, 0)


def walk_directory(d, slots):
    """Yield (stream_offset, tag, record_bytes) for the directory stream.
    Stops at the first size-0 (compound/unknown) tag."""
    off, size = slots[5]
    s = d[off:off + size]
    i = 0
    while i + 2 <= len(s):
        tag = struct.unpack_from("<H", s, i)[0]
        sz = record_size(s, i)
        if sz < 2:
            yield i, tag, None  # unknown: caller sees None body and stops
            return
        yield i, tag, s[i:i + sz]
        i += sz


def cmd_dir(path, maxrecs=None):
    d = Path(path).read_bytes()
    _, slots = parse_header(d)
    n = 0
    hist = Counter()
    for i, tag, body in walk_directory(d, slots):
        if body is None:
            print(f"  +{i:#08x}  tag {tag:#06x}  <compound/unknown to RecordSize"
                  f" — linear walk stops here>")
            break
        hist[tag] += 1
        n += 1
        if maxrecs is None or n <= maxrecs:
            label = TAG_LABELS.get(tag, "")
            if tag in (0x4C, 0x59):
                detail = "RPN: " + decode_expr(body[4:])
            elif tag == 0x4D:
                skip = struct.unpack_from("<H", body, 2)[0]
                detail = f"if-false-skip {skip}, RPN: " + decode_expr(body[6:])
            elif tag == 0x4F:
                skip = struct.unpack_from("<H", body, 2)[0]
                detail = f"if-false-skip {skip}, RPN: " + decode_expr(body[6:])
            else:
                detail = body[2:34].hex(" ")
            print(f"  +{i:#08x}  tag {tag:#04x} {label:11s} len {len(body):3d}  "
                  f"{detail}")
    print(f"{path}: {n} records walked, tag histogram "
          f"{ {hex(k): v for k, v in sorted(hist.items())} }")


def cmd_info(path):
    d = Path(path).read_bytes()
    version, slots = parse_header(d)
    print(f"{path}: 7L v{version:#x}, {len(d)} bytes")
    for name, (off, size) in zip(SLOT_NAMES, slots):
        if off or size:
            print(f"  {name:10s} @ {off:#9x} +{size:#x}")
    recs = parse_index(d, slots)
    heap_end = slots[0][0]
    print(f"  heap 0x110..{heap_end:#x}, {len(recs)} resources, "
          f"types {dict(Counter(t for t, _, _ in recs))}")
    names = parse_names(d, slots)
    if names:
        print(f"  names: {names}")
    pal = parse_palette(d, slots)
    print(f"  palette: {len(pal)} entries")


def cmd_extract(path, outdir):
    d = Path(path).read_bytes()
    _, slots = parse_header(d)
    out = Path(outdir)
    out.mkdir(parents=True, exist_ok=True)
    for i, (t, o, s) in enumerate(parse_index(d, slots)):
        (out / f"res{i:04d}_t{t:02d}.bin").write_bytes(d[HEAP_BASE + o:HEAP_BASE + o + s])
    pal = parse_palette(d, slots)
    with open(out / "palette.ppm", "wb") as f:
        f.write(b"P6\n16 16 255\n")
        for i in range(256):
            r, g, b = pal[i] if i < len(pal) else (0, 0, 0)
            f.write(bytes((r, g, b)))
    print(f"extracted {i + 1} resources + palette to {out}")


def main():
    if len(sys.argv) < 3 or sys.argv[1] not in ("info", "extract", "dir"):
        print(f"usage: {sys.argv[0]} info FILE.BIN | extract FILE.BIN OUTDIR"
              f" | dir FILE.BIN [MAXRECS]")
        return 1
    if sys.argv[1] == "info":
        cmd_info(sys.argv[2])
    elif sys.argv[1] == "dir":
        cmd_dir(sys.argv[2],
                int(sys.argv[3]) if len(sys.argv) > 3 else 40)
    else:
        cmd_extract(sys.argv[2], sys.argv[3] if len(sys.argv) > 3 else "extracted")
    return 0


if __name__ == "__main__":
    sys.exit(main())
