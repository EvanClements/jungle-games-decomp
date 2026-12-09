#!/usr/bin/env python3
"""Expand a Microsoft SZDD container (the Windows 3.1 `*.DR_`/`*.38_` files).

SZDD is the LZSS variant Microsoft Setup used before CAB: an 8-byte signature
`SZDD`, a mode byte (`A` = LZSS, `C` = uncompressed), the uncompressed size as a
little-endian u32, then a flag byte per up to 8 items -- bit set = literal,
clear = a 16-bit back-reference (12-bit offset, 4-bit length + 3) into a 4096-byte
ring buffer that starts at 4096 - 16.

Two header lengths occur in the Windows 3.1 media: 13 bytes (the documented
SZDD) and 14 (the size field shifted by one, as in `SNDBLST.DR_` on the 3.1
disks, where byte 9 is not part of the size). The right one is chosen by
checking that the result is an MZ/NE image of the size the header claims.

Usage: tools/mssexpand.py IN OUT
"""
import sys
from pathlib import Path

SIG = b"SZDD\x88\xf0\x27\x33"


def expand(data: bytes) -> bytes:
    if not data.startswith(SIG):
        raise SystemExit("not an SZDD container")
    mode = data[8:9]
    if mode == b"C":
        return data[13:]
    for hdr in (13, 14):
        size = int.from_bytes(data[hdr - 4:hdr], "little")
        if not (16 <= size <= 8 << 20):
            continue
        out = _expand_lzss(data[hdr:], size)
        if len(out) == size and out[:2] in (b"MZ", b"NE"):
            return out
    # fall back to the documented 13-byte header, whatever it yields
    size = int.from_bytes(data[9:13], "little")
    return _expand_lzss(data[13:], size)


def _expand_lzss(body: bytes, size: int) -> bytes:
    out = bytearray()
    win = bytearray(4096)
    r = 4096 - 16
    i = 0
    flags = 0
    nbits = 0
    while len(out) < size and i < len(body):
        if nbits == 0:
            flags = body[i]
            i += 1
            nbits = 8
        if flags & 1:
            if i >= len(body):
                break
            b = body[i]
            i += 1
            out.append(b)
            win[r] = b
            r = (r + 1) & 0xFFF
        else:
            if i + 1 >= len(body):
                break
            b1, b2 = body[i], body[i + 1]
            i += 2
            src = b1 | ((b2 & 0xF0) << 4)
            cnt = (b2 & 0x0F) + 3
            for _ in range(cnt):
                b = win[src]
                src = (src + 1) & 0xFFF
                out.append(b)
                win[r] = b
                r = (r + 1) & 0xFFF
                if len(out) >= size:
                    break
        flags >>= 1
        nbits -= 1
    return bytes(out[:size])


def main(argv):
    if len(argv) != 3:
        raise SystemExit(__doc__.strip().splitlines()[-1])
    src, dst = Path(argv[1]), Path(argv[2])
    out = expand(src.read_bytes())
    dst.write_bytes(out)
    print(f"{src.name} -> {dst.name}: {len(out)} bytes, "
          f"header {out[:2]!r}{' (NE/MZ)' if out[:2] in (b'MZ', b'NE') else ''}")


if __name__ == "__main__":
    main(sys.argv)
