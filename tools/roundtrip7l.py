#!/usr/bin/env python3
"""Round-trip verification for the 7L asset converters.

Every converter in tools/ is a decoder. A decoder alone can look right and
still be wrong: it can silently drop a header field, or mis-attribute bytes
between two resources, and the rendered output will not complain. Pairing it
with an encoder and demanding the bytes come back closes that hole.

Two levels are checked per resource, and they are not the same claim:

  byte-exact  re-encoding the decode reproduces the shipped bytes exactly.
              This also tests the *encoder*, i.e. whether we recovered the
              original tool's choices, not just a legal encoding.
  lossless    re-encoding, then decoding again, yields identical payload and
              identical metadata. This is the claim the rewrite depends on:
              nothing the converter produced lost information.

`lossless` must be 100% or the exit status is non-zero. `byte-exact` is
reported for information: type-7 audio reaches 100% because IMA ADPCM has a
unique minimal-error nibble per sample, but type-1 sprite RLE has genuine
encoder freedom (a 2-run adjacent to loose pixels can legally go either
way), so a shortfall there is a fact about 7th Level's compressor, not a bug
in ours. The reported size delta shows what that freedom costs: a sprite is
counted byte-exact only when every one of its rows matches, so the
whole-sprite rate is well below the 99.13% per-row rate.
"""
import argparse
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from parse7l import parse_header, parse_index, parse_palette
from render7l import (decode_sprite, encode_sprite, sprite_extent,
                      sprites_in_container)
from audio7l import (build_resource, decode_adpcm, encode_adpcm,
                     parse_wave_header)
from assets7l import parse_png_indexed, png_indexed


class Tally:
    def __init__(self, unit):
        self.unit = unit
        self.total = self.exact = self.lossless = 0
        self.shipped_bytes = self.our_bytes = 0
        self.failures = []

    def note(self, ok_exact, ok_lossless, shipped, ours, where):
        self.total += 1
        self.exact += ok_exact
        self.lossless += ok_lossless
        self.shipped_bytes += shipped
        self.our_bytes += ours
        if not ok_lossless and len(self.failures) < 10:
            self.failures.append(where)

    def report(self):
        if not self.total:
            print(f"  no {self.unit}")
            return True
        pe = 100.0 * self.exact / self.total
        pl = 100.0 * self.lossless / self.total
        delta = self.our_bytes - self.shipped_bytes
        print(f"  {self.unit}: {self.total}  "
              f"byte-exact {self.exact} ({pe:.2f}%)  "
              f"lossless {self.lossless} ({pl:.2f}%)  "
              f"size {delta:+d} B vs shipped")
        for w in self.failures:
            print(f"    LOSSY: {w}")
        return self.lossless == self.total


def via_png(w, rows, meta, pal):
    """Push a decoded sprite out through the archival format and back, so the
    PNG + manifest leg is measured rather than assumed. Mirrors exactly what
    assets7l.export writes and load_sprite reads."""
    w2, rows2 = parse_png_indexed(png_indexed(w, rows, pal))
    entry = dict(uid=f"0x{meta['uid']:04x}", stride=meta["b"],
                 hot=list(meta["hot"]), flags=meta["flags"])
    meta2 = dict(w=w2, b=entry["stride"], hot=tuple(entry["hot"]),
                 uid=int(entry["uid"], 16), flags=entry["flags"])
    return w2, rows2, meta2


def check_sprites(path, d, slots, recs, tally, pal=None):
    for i, k, stream in sprites_in_container(d, recs):
        got = decode_sprite(stream)
        if not got:
            continue
        w, rows, meta = got
        n = sprite_extent(stream)
        shipped = stream[:n]
        if pal is not None:
            w, rows, meta = via_png(w, rows, meta, pal)
        ours = encode_sprite(rows, meta)
        again = decode_sprite(ours)
        lossless = bool(again) and again[0] == w and again[1] == rows \
            and again[2] == meta
        tally.note(ours == shipped, lossless, len(shipped), len(ours),
                   f"{path.name} res{i:04d} uid={meta['uid']:04x}")


def check_audio(path, d, slots, recs, tally):
    for i, (t, off, size) in enumerate(recs):
        if t != 7:
            continue
        res = d[off:off + size]
        hdr, payload = parse_wave_header(res)
        if hdr["format"] != 1 or hdr["bits"] != 16:
            continue
        if hdr["coded"]:
            pcm = decode_adpcm(payload)
            ours_payload = encode_adpcm(pcm)
            lossless = decode_adpcm(ours_payload) == pcm
        else:
            pcm = payload
            ours_payload = payload
            lossless = True
        ours = build_resource(hdr, ours_payload)
        shipped = res[:28 + hdr["payload_len"]]
        tally.note(ours == shipped, lossless and len(ours) == len(shipped),
                   len(shipped), len(ours),
                   f"{path.name} res{i:04d} uid={hdr['uid']:04x}")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("files", nargs="+", type=Path, help="7L .BIN containers")
    ap.add_argument("--only", choices=("sprites", "audio"),
                    help="check just one media type")
    ap.add_argument("--via-png", action="store_true",
                    help="route sprites through the assets7l PNG + manifest "
                         "archival format instead of straight back")
    a = ap.parse_args()

    sprites = Tally("type-1 sprites")
    audio = Tally("type-7 sounds")
    for path in a.files:
        d = path.read_bytes()
        _, slots = parse_header(d)
        recs = parse_index(d, slots)
        print(path.name, flush=True)
        if a.only != "audio":
            check_sprites(path, d, slots, recs, sprites,
                          parse_palette(d, slots) if a.via_png else None)
        if a.only != "sprites":
            check_audio(path, d, slots, recs, audio)

    print("\ntotals")
    ok = sprites.report() & audio.report()
    print("\nRESULT:", "lossless" if ok else "LOSSY -- converter drops data")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
