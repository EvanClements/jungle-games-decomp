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
  count x u16    row-start offset table, stored reversed: entry[count-1] ==
                 2*count (table size) is the start of the row-data area and
                 each earlier entry is the start of the next row, relative to
                 table start. There are `count` rows: the last one has no
                 table entry and is closed by its own 0x00, after which one
                 more 0x00 ends the sprite.
  row data       RLE, one row per table span. Control bytes:
                   0x00       end of row
                   0x01..0x7F run: c copies of the next byte
                   0x80..0xFE literal run of (0xFF - c) bytes
                   0xFF NN    literal run of NN bytes
                 Transparency is encoded as runs of pixel 0.
                 Every row decodes to exactly `width` pixels.

The two literal forms are NOT a short/long count encoding: across 853,661
shipped rows the correlation is exact, with no counterexample --
  0x80..0xFE  literal containing no pixel 0 (fully opaque), length 1..127
  0xFF NN     literal containing at least one pixel 0, length 1..255
so 0xFF is a "this literal carries transparency" flag and the separate
count byte is incidental. Single-pixel literals occur in both forms.

`encode_row` reproduces the original encoder; see its docstring for the
run/literal decision rule. It is byte-exact on 99.13% of shipped rows.

Sprites with flags `0x0000` are NOT uncompressed: the flag selects a codec,
and the clear case is a scatter list of LZW records (tools/scatter7l.py).
Those objects also count `count` differently -- it is the row count itself,
with no offset table, where the RLE form's count covers the rows plus
its shared row-data start entry.

Palette indices are offset by PALETTE_BASE: pixel value 10 is palette entry
0. That is the Windows convention of reserving the first and last 10 system
colours, and it is why the container's palette holds 232 entries rather than
256. Shipped sprites use values 10..241 plus 0 for transparent.
"""
import argparse
import struct
import sys
import zlib
from pathlib import Path

from parse7l import parse_header, parse_index, parse_palette
from scatter7l import decode_scatter, encode_scatter, scatter_extent

PALETTE_BASE = 10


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
    if flags not in (0x8000, 0x0000) or not (0 < w < 2048) or not (0 < cnt < 8192):
        return None
    meta = dict(w=w, b=b, hot=(hx, hy), uid=uid, flags=flags)
    if flags == 0x0000:
        # Scatter-list/LZW form: `cnt` is the row count and the payload
        # decodes to a plain dest_stride * cnt bitmap. Rows are kept at full
        # stride, so a sprite narrower than its stride would lose its pad
        # bytes on re-encode -- none ship that way, and we skip it if one does.
        if w != b:
            return None
        try:
            raw = decode_scatter(stream, 20, b * cnt)
        except (ValueError, struct.error):
            return None
        return w, [list(raw[r * b:(r + 1) * b]) for r in range(cnt)], meta
    table = list(struct.unpack_from("<%dH" % cnt, stream, 20))
    rev = table[::-1]
    if rev[0] != 2 * cnt or any(rev[i] > rev[i + 1] for i in range(cnt - 1)):
        return None
    rows = []
    base = 20  # offsets are relative to table start = stream[20:]
    # cnt table entries describe cnt rows: entry j is the START of row j, so
    # rows 0..cnt-2 are bounded by the table and the LAST row has no entry --
    # it is closed by its own 0x00 terminator, after which exactly one more
    # 0x00 ends the sprite. (This used to decode cnt-1 rows, dropping a real
    # bottom row; verified over all 11,478 shipped RLE sprites.)
    for j in range(cnt - 1):
        row = decode_row(stream[base + rev[j]:base + rev[j + 1]], w)
        if row is None:
            return None
        rows.append(row)
    row = decode_row(stream[base + rev[cnt - 1]:], w)
    if row is None:
        return None
    rows.append(row)
    return w, rows, meta


def sprite_extent(stream):
    """Byte length of the sprite object at stream[0:], or 0 if unframeable.
    The offset table starts the LAST row but does not end it, so scan that row
    to its 0x00 and add the sprite's single trailing 0x00; the scatter-list
    form is bounded by its 0xE000 terminator instead."""
    if len(stream) < 20:
        return 0
    cnt, flags = struct.unpack_from("<HH", stream, 6)
    if flags == 0x0000:
        try:
            return 20 + scatter_extent(stream, 20)
        except (ValueError, struct.error):
            return 0
    if not (0 < cnt < 8192) or len(stream) < 20 + 2 * cnt:
        return 0
    start = 20 + struct.unpack_from("<H", stream, 20)[0]   # table[0] = last row
    i = start
    while i < len(stream):
        c = stream[i]
        if c == 0:                 # row terminator
            return i + 2           # + the sprite's single trailing 0x00
        if c < 0x80:               # run of c copies
            i += 2
        else:
            n = 0xFF - c           # literal run (0xFF = explicit count)
            if n == 0:
                if i + 1 >= len(stream):
                    return 0
                n = stream[i + 1]
                i += 2 + n
            else:
                i += 1 + n
    return 0


def encode_row(px):
    """Inverse of decode_row. Reproduces the original encoder's choices:

      * a maximal run of >= 3 identical pixels is always a run op;
      * a maximal run of exactly 2 is a run op only when it directly
        follows another run op (so a 2-run at the start of a row, or one
        adjacent to loose pixels, gets folded into the literal instead);
      * everything else accumulates into a literal, spelled long-form
        (0xFF NN) if it contains a transparent pixel and short-form
        otherwise.

    Trailing transparency is emitted, not dropped -- shipped rows always
    fill the full width before the 0x00 terminator.

    Byte-exact on 846,239 of 853,661 shipped rows (99.13%). The residual
    0.87% are 2-runs at a row start that the original kept as runs; its
    tie-break there needs more than one segment of lookahead, and folding
    them into the literal costs a byte or two per affected row. Those rows
    still re-encode to a valid, decode-identical stream, which is what the
    round-trip test in tools/roundtrip7l.py actually gates on.
    """
    out = bytearray()
    lit = bytearray()
    i = 0
    n = len(px)
    prev_was_run = False

    def flush():
        while lit:
            k = min(len(lit), 255 if 0 in lit else 127)
            seg = bytes(lit[:k])
            del lit[:k]
            if 0 in seg:
                out.append(0xFF)
                out.append(len(seg))
            else:
                out.append(0xFF - len(seg))
            out.extend(seg)

    while i < n:
        j = i
        while j < n and px[j] == px[i]:
            j += 1
        r = j - i
        if r >= 3 or (r == 2 and prev_was_run and not lit):
            flush()
            while r > 0:
                k = min(r, 127)
                out.append(k)
                out.append(px[i])
                r -= k
            i = j
            prev_was_run = True
        else:
            lit.extend(px[i:j])
            i = j
            prev_was_run = False
    flush()
    out.append(0)
    return bytes(out)


def encode_sprite(rows, meta):
    """Inverse of decode_sprite: rebuild a complete compressed sprite object
    (20-byte header + reversed offset table + RLE rows) from decoded rows,
    or the header + scatter list for the flags-0x0000 form."""
    hx, hy = meta["hot"]
    if meta.get("flags", 0x8000) == 0x0000:
        return (struct.pack("<HHHHHhhHI", 0x0014, meta["w"], meta["b"],
                            len(rows), 0x0000, hx, hy, meta["uid"], 0)
                + encode_scatter(b"".join(bytes(r) for r in rows)))
    enc = [encode_row(r) for r in rows]
    cnt = len(enc)                  # one table entry per row (last row's start)
    rev = [2 * cnt]
    for e in enc[:-1]:
        rev.append(rev[-1] + len(e))
    return (struct.pack("<HHHHHhhHI", 0x0014, meta["w"], meta["b"], cnt,
                        0x8000, hx, hy, meta["uid"], 0)
            + struct.pack("<%dH" % cnt, *rev[::-1])
            + b"".join(enc)
            + b"\x00")             # end-of-sprite marker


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
                        e = p - PALETTE_BASE
                        r, g, b = pal[e] if 0 <= e < len(pal) else (255, 0, 255)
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
    always at k == 0 -- 123/123 type-1 chunks in OPTS, 1861/1861 in MAIN.
    The search over k is kept only as a safety net.

    Both codecs are accepted: flags 0x8000 (row RLE) and 0x0000 (scatter
    list of LZW records -- the 800x600 and 640x480 backgrounds, which are
    self-contained in one chunk, so they need no spill handling)."""
    t1 = [(i, o, s) for i, (t, o, s) in enumerate(recs) if t == 1]
    for n, (i, o, s) in enumerate(t1):
        blob = d[o:o + s]
        for k in range(len(blob) - 20):
            if blob[k:k + 2] == b"\x14\x00" and \
               struct.unpack_from("<H", blob, k + 8)[0] in (0x8000, 0x0000):
                # build stream: rest of this chunk + following type-1 chunks
                stream = bytearray(blob[k:])
                need = 20 + (struct.unpack_from("<H", blob, k + 6)[0] * 2) * 2 + 0x40000
                if struct.unpack_from("<H", blob, k + 8)[0] == 0x0000:
                    need = 0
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
