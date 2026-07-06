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
    if len(sys.argv) < 3 or sys.argv[1] not in ("info", "extract"):
        print(f"usage: {sys.argv[0]} info FILE.BIN | extract FILE.BIN OUTDIR")
        return 1
    if sys.argv[1] == "info":
        cmd_info(sys.argv[2])
    else:
        cmd_extract(sys.argv[2], sys.argv[3] if len(sys.argv) > 3 else "extracted")
    return 0


if __name__ == "__main__":
    sys.exit(main())
