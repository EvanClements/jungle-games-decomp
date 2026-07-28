#!/usr/bin/env python3
"""Render type-1 sprite resources from 7L .BIN containers to PNG.

Sprite object layout (starts at offset 0 of its chunk; long sprites spill
into following index chunks):
  20-byte header: u16 0x0014 (header size), u16 width, u16 dest_stride,
                  u16 count, u16 flags (0x8000 = compressed; engine clears
                  it after in-place expansion), i16 hot_x, i16 hot_y,
                  u16 uid, u32 zero

Grammar verified instruction-for-instruction against the original decoder
in JUNGR01.DLL at file offset 0xBC0 (reached via RESEXPANDBITMAP): control
0 = end of row (second consecutive 0 = end of sprite), c<=0x7F run of next
byte, else literal run of (c XOR 0xFF) bytes with 0xFF escaping an explicit
count byte; output advances by (dest_stride - width) per row.
  count x u16    cumulative offset table, stored reversed: reading backwards,
                 entry[count-1] == 2*count (table size) and each previous
                 entry is the end offset of the next row, relative to table
                 start. Stored row count = count - 1.
  row data       RLE, one row per table span. Control bytes:
                   0x00       end of row
                   0x01..0x7F run: c copies of the next byte
                   0x80..0xFE literal run of (0xFF - c) bytes
                   0xFF NN    literal run of NN bytes
                 Transparency is encoded as runs of pixel 0.
                 Every row decodes to exactly `width` pixels.
"""
import argparse
import struct
import sys
import zlib
from pathlib import Path

from parse7l import parse_header, parse_index, parse_palette


def read_container(path):
    d = Path(path).read_bytes()
    _, slots = parse_header(d)
    return d, parse_index(d, slots), parse_palette(d, slots)


def decode_row(data, width):
    """Decode one RLE row; returns list of pixel values (len == width) or None."""
    out = []
    i = 0
    while i < len(data):
        c = data[i]; i += 1
        if c == 0:
            break
        if c < 0x80:                     # run of next byte
            if i >= len(data):
                return None
            out.extend([data[i]] * c); i += 1
        else:
            n = 0xFF - c
            if n == 0:                   # 0xFF: explicit count follows
                if i >= len(data):
                    return None
                n = data[i]; i += 1
            out.extend(data[i:i + n]); i += n
    if len(out) > width:
        return None
    out.extend([0] * (width - len(out)))
    return out


def decode_sprite(stream):
    """stream starts at the 20-byte header; returns (w, rows, meta) or None."""
    if len(stream) < 20 or stream[:2] != b"\x14\x00":
        return None
    w, b, cnt, flags, hx, hy, uid = struct.unpack_from("<HHHHhhH", stream, 2)
    if flags != 0x8000 or not (0 < w < 2048) or not (0 < cnt < 8192):
        return None
    table = list(struct.unpack_from("<%dH" % cnt, stream, 20))
    rev = table[::-1]
    if rev[0] != 2 * cnt or any(rev[i] > rev[i + 1] for i in range(cnt - 1)):
        return None
    rows = []
    base = 20  # offsets are relative to table start = stream[20:]
    for j in range(cnt - 1):
        row = decode_row(stream[base + rev[j]:base + rev[j + 1]], w)
        if row is None:
            return None
        rows.append(row)
    return w, rows, dict(b=b, hot=(hx, hy), uid=uid)


def write_png(path, w, rows, pal, scale=1):
    h = len(rows)
    raw = bytearray()
    for row in rows:
        for _ in range(scale):
            raw.append(0)  # filter none
            for p in row:
                for _ in range(scale):
                    if p == 0:
                        raw += b"\0\0\0\0"
                    else:
                        r, g, b = pal[p] if p < len(pal) else (255, 0, 255)
                        raw += bytes((r, g, b, 255))
    def chunk(tag, payload):
        c = struct.pack(">I", len(payload)) + tag + payload
        return c + struct.pack(">I", zlib.crc32(tag + payload))
    png = (b"\x89PNG\r\n\x1a\n"
           + chunk(b"IHDR", struct.pack(">IIBBBBB", w * scale, h * scale, 8, 6, 0, 0, 0))
           + chunk(b"IDAT", zlib.compress(bytes(raw), 9))
           + chunk(b"IEND", b""))
    Path(path).write_bytes(png)


def sprites_in_container(d, recs):
    """Yield (res_index, header_offset_in_res, stream) for sprite candidates.
    Streams are built across consecutive index chunks since long objects
    spill into them. With correct (absolute) index offsets the header is
    always at k == 0 -- 122/123 type-1 chunks in OPTS, 1859/1861 in MAIN;
    the misses are uncompressed sprites (flags 0x0000), which this scan
    does not accept. The search over k is kept only as a safety net."""
    t1 = [(i, o, s) for i, (t, o, s) in enumerate(recs) if t == 1]
    for n, (i, o, s) in enumerate(t1):
        blob = d[o:o + s]
        for k in range(len(blob) - 20):
            if blob[k:k + 2] == b"\x14\x00" and \
               struct.unpack_from("<H", blob, k + 8)[0] == 0x8000:
                # build stream: rest of this chunk + following type-1 chunks
                stream = bytearray(blob[k:])
                need = 20 + (struct.unpack_from("<H", blob, k + 6)[0] * 2) * 2 + 0x40000
                for j2, o2, s2 in t1[n + 1:]:
                    if len(stream) >= need:
                        break
                    stream += d[o2:o2 + s2]
                yield i, k, bytes(stream)
                break  # one header per chunk is enough for a first pass


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("file", help="7L .BIN container")
    ap.add_argument("outdir", type=Path)
    ap.add_argument("maxsprites", nargs="?", type=int, default=10**9)
    a = ap.parse_args()

    d, recs, pal = read_container(a.file)
    outdir = a.outdir
    outdir.mkdir(parents=True, exist_ok=True)
    limit = a.maxsprites
    ok = fail = 0
    for i, k, stream in sprites_in_container(d, recs):
        got = decode_sprite(stream)
        if got:
            w, rows, meta = got
            if rows:
                scale = 4 if w <= 64 else 1
                write_png(outdir / f"res{i:04d}_uid{meta['uid']:04x}_{w}x{len(rows)}.png",
                          w, rows, pal, scale)
                ok += 1
                if ok >= limit:
                    break
        else:
            fail += 1
    print(f"rendered {ok} sprites, {fail} candidates failed validation")
    return 0


if __name__ == "__main__":
    sys.exit(main())
