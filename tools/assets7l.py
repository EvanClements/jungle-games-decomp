#!/usr/bin/env python3
"""Lossless asset export/import for 7L containers: type-1 sprites <-> PNG.

tools/render7l.py writes RGBA previews. Those are for looking at: they bake
the palette in and drop the sprite header, so they cannot come back. This
module is the archival leg instead --

  * one **colour-type-3 (paletted) PNG per sprite**, so the stored byte per
    pixel is the engine's palette *index*, unchanged. That matters beyond
    tidiness: the sprite object's remap-table pointer (obj+0x44C) and the
    palette-fade routine both operate on indices, so a rewrite that only
    kept RGB could not reproduce a fade or a colour swap. `tRNS` marks
    index 0 transparent, matching the blitters' colourkey.
  * one **manifest.json per container** holding the palette once plus every
    sprite's uid, width, dest_stride, hot spot and source resource index --
    the header fields an image file has nowhere to put.
  * type-7 audio as plain **WAV** of the decoded PCM, with the same manifest
    carrying its uid, flags and `priority` (header +0x08). Priority is not
    cosmetic: JUNGA01 will not start a sound whose priority is below the one
    already playing, so an export that dropped it would change the mix.

`export` writes that set; `load_sprite`/`load_manifest` read it back.
tools/roundtrip7l.py --via-png drives both directions and checks the
original resource bytes come back, so "lossless" here is measured, not
claimed.
"""
import argparse
import json
import struct
import sys
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from parse7l import parse_header, parse_index, parse_palette
from render7l import PALETTE_BASE, decode_sprite, sprites_in_container
from audio7l import decode_adpcm, parse_wave_header, write_wav


def _chunk(tag, payload):
    return (struct.pack(">I", len(payload)) + tag + payload
            + struct.pack(">I", zlib.crc32(tag + payload)))


def png_indexed(w, rows, pal):
    """Serialize rows of palette indices as a paletted PNG with index 0
    transparent. PLTE is always 256 entries and is shifted by PALETTE_BASE --
    pixel value 10 is container palette entry 0 -- so the stored byte stays
    the engine's own index while the colours still display correctly. Values
    outside the container's range keep a marker colour and round-trip anyway,
    since only the index is load-bearing."""
    plte = bytearray()
    for i in range(256):
        e = i - PALETTE_BASE
        plte += bytes(pal[e]) if 0 <= e < len(pal) else b"\xff\x00\xff"
    raw = bytearray()
    for row in rows:
        raw.append(0)              # filter: none
        raw.extend(row)
    return (b"\x89PNG\r\n\x1a\n"
            + _chunk(b"IHDR", struct.pack(">IIBBBBB", w, len(rows), 8, 3, 0, 0, 0))
            + _chunk(b"PLTE", bytes(plte))
            + _chunk(b"tRNS", b"\x00")   # entry 0 fully transparent
            + _chunk(b"IDAT", zlib.compress(bytes(raw), 9))
            + _chunk(b"IEND", b""))


def parse_png_indexed(data):
    """Inverse of png_indexed: returns (width, rows of palette indices)."""
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError("not a PNG")
    pos = 8
    idat = bytearray()
    w = h = None
    while pos < len(data):
        n, tag = struct.unpack_from(">I4s", data, pos)
        body = data[pos + 8:pos + 8 + n]
        pos += 12 + n
        if tag == b"IHDR":
            w, h, depth, ctype = struct.unpack_from(">IIBB", body, 0)
            if (depth, ctype) != (8, 3):
                raise ValueError(f"expected 8-bit paletted, got depth={depth} type={ctype}")
        elif tag == b"IDAT":
            idat += body
        elif tag == b"IEND":
            break
    raw = zlib.decompress(bytes(idat))
    rows = []
    prev = bytearray(w)
    pos = 0
    for _ in range(h):
        ft = raw[pos]
        line = bytearray(raw[pos + 1:pos + 1 + w])
        pos += 1 + w
        # bpp is 1 for 8-bit paletted, so "the byte to the left" is line[i-1]
        for i in range(w):
            a = line[i - 1] if i else 0
            b = prev[i]
            c = prev[i - 1] if i else 0
            if ft == 1:
                line[i] = (line[i] + a) & 0xFF
            elif ft == 2:
                line[i] = (line[i] + b) & 0xFF
            elif ft == 3:
                line[i] = (line[i] + ((a + b) >> 1)) & 0xFF
            elif ft == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                pr = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                line[i] = (line[i] + pr) & 0xFF
            elif ft:
                raise ValueError(f"bad PNG filter {ft}")
        rows.append(list(line))
        prev = line
    return w, rows


def sprite_entries(d, recs):
    """Yield (resource index, width, rows, meta) for every decodable sprite."""
    for i, _k, stream in sprites_in_container(d, recs):
        got = decode_sprite(stream)
        if got:
            w, rows, meta = got
            if rows:
                yield i, w, rows, meta


def export_sounds(d, recs, outdir):
    """Write every type-7 resource as a WAV of the decoded PCM, and describe the
    header fields WAV cannot hold. `priority` (header +0x08) is the one that
    matters: JUNGA01 refuses to start a sound whose priority is below the
    one already playing, so dropping it would silently change mixing."""
    (outdir / "sounds").mkdir(parents=True, exist_ok=True)
    entries = []
    for i, (t, off, size) in enumerate(recs):
        if t != 7:
            continue
        hdr, payload = parse_wave_header(d[off:off + size])
        if hdr["format"] != 1 or hdr["bits"] != 16:
            continue
        name = f"sounds/snd{i:04d}_uid{hdr['uid']:04x}.wav"
        write_wav(outdir / name, hdr,
                  decode_adpcm(payload) if hdr["coded"] else payload)
        entries.append(dict(res=i, uid=f"0x{hdr['uid']:04x}",
                            priority=hdr["param"], flags=hdr["flags"],
                            coded=hdr["coded"], rate=hdr["rate"],
                            bits=hdr["bits"], channels=hdr["channels"],
                            file=name))
    return entries


def export(path, outdir):
    d = path.read_bytes()
    _, slots = parse_header(d)
    recs = parse_index(d, slots)
    pal = parse_palette(d, slots)
    (outdir / "sprites").mkdir(parents=True, exist_ok=True)
    entries = []
    for i, w, rows, meta in sprite_entries(d, recs):
        name = f"sprites/res{i:04d}_uid{meta['uid']:04x}.png"
        (outdir / name).write_bytes(png_indexed(w, rows, pal))
        entries.append(dict(res=i, uid=f"0x{meta['uid']:04x}", w=w,
                            h=len(rows), stride=meta["b"],
                            hot=list(meta["hot"]), flags=meta["flags"],
                            file=name))
    manifest = dict(container=path.name, palette=[list(c) for c in pal],
                    sprites=entries, sounds=export_sounds(d, recs, outdir))
    (outdir / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
    return manifest


def load_manifest(outdir):
    return json.loads((Path(outdir) / "manifest.json").read_text())


def load_sprite(outdir, entry):
    """Rebuild (width, rows, meta) from a manifest entry and its PNG."""
    w, rows = parse_png_indexed((Path(outdir) / entry["file"]).read_bytes())
    meta = dict(w=w, b=entry["stride"], hot=tuple(entry["hot"]),
                uid=int(entry["uid"], 16), flags=entry["flags"])
    return w, rows, meta


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("command", choices=("export",))
    ap.add_argument("file", type=Path, help="7L .BIN container")
    ap.add_argument("outdir", type=Path)
    a = ap.parse_args()
    m = export(a.file, a.outdir)
    print(f"{a.file.name}: {len(m['sprites'])} sprites, {len(m['sounds'])} "
          f"sounds + manifest.json -> {a.outdir}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
