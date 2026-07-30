#!/usr/bin/env python3
"""Decode type-7 audio resources from 7L .BIN containers to WAV.

Type-7 resource layout (all 99 in JUNGMAIN.BIN agree; header confirmed
field-for-field against JUNGA01.DLL's `fcn.00002d16`, which copies
hdr+0x0C..0x1B straight into the channel struct as a WAVEFORMAT):

  28-byte header
    +0x00 u32  payload byte count (== resource size - 28)
    +0x04 u16  flags (0, 1 or 0x0101 in shipped data)
    +0x06 u16  1 = payload is ADPCM-coded  -> channel +0x7F
    +0x08 i16  authored parameter, NOT padding. Previously recorded as
               "always 0" -- wrong: nonzero in 400 of the 628 shipped
               resources. Found by roundtrip7l.py, which could not
               reproduce the shipped bytes while this field was dropped.
               Values are human-round (10/20/30/40/50/100/125/150/200/
               1000/9000/10000/30000) plus 0xFFFF and 0xFFFB, i.e. -1 and
               -5 read signed, so it carries a sentinel. Role unidentified
               (volume/priority/loop point are the open candidates); it is
               preserved verbatim rather than interpreted.
    +0x0A u16  serial/sound id (unique, monotone across the container)
    +0x0C u16  wFormatTag     (1 = PCM: describes the *decoded* stream)
    +0x0E u16  nChannels      (1)
    +0x10 u32  nSamplesPerSec (22050)
    +0x14 u32  nAvgBytesPerSec(44100)
    +0x18 u16  nBlockAlign    (2)
    +0x1A u16  wBitsPerSample (16)
  payload      4-bit IMA ADPCM, 2 nibbles per byte, low nibble first

The codec is textbook IMA/DVI ADPCM. The engine stores the reconstruction
table pre-expanded: JUNGA01's DS:0x1E0 holds 89 x 8 = 712 words, entry
(index + magnitude) being the standard
    delta = step>>3 + (step>>2 if m&1) + (step>>1 if m&2) + (step if m&4)
for the 89-entry IMA step table, and DS:0x770 holds the 16-entry index
adjustment table pre-multiplied by 8 (so the "index" is a word offset into
the big table, clamped to [0, 0x2C0], rather than a 0..88 step number).
Generating the table from the IMA constants below reproduces JUNGA01's
712 words exactly.

Decoder body: JUNGA01.DLL far function at file offset 0x4590, called from
0x32EF only when the coded flag is set. State lives at channel +0x5C and
is zeroed (predictor 0, index 0) on rewind, so a resource is one
continuous ADPCM stream with no per-block preamble. The nibble masks are
register-held (`mov ebx,7` / `and bl,dl`), which is why scanning for
`and *,0x0F` immediates never turned this loop up.

Decodes 628/628 type-7 resources across all 13 shipped containers.
"""
import argparse
import struct
import sys
import wave
from pathlib import Path

from parse7l import parse_header, parse_index

HEADER_SIZE = 28

IMA_STEP = [
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37,
    41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173,
    190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658,
    724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
    2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894,
    6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289,
    16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767,
]
IMA_INDEX = [-1, -1, -1, -1, 2, 4, 6, 8]

# DS:0x1E0 in JUNGA01 — delta for (step index, magnitude), flattened.
DELTA = []
for _step in IMA_STEP:
    for _m in range(8):
        _d = _step >> 3
        if _m & 1:
            _d += _step >> 2
        if _m & 2:
            _d += _step >> 1
        if _m & 4:
            _d += _step
        DELTA.append(_d)

# DS:0x770 — index adjustment, in the same word units as DELTA's index.
INDEX_ADJ = [v * 8 for v in IMA_INDEX] * 2
INDEX_MAX = 0x2C0


def parse_wave_header(res):
    """Split a type-7 resource into (header dict, payload)."""
    if len(res) < HEADER_SIZE:
        raise ValueError("resource shorter than the 28-byte wave header")
    n, flags, coded, param, uid = struct.unpack_from("<IHHhH", res, 0)
    tag, channels, rate, avg, align, bits = struct.unpack_from("<HHIIHH", res, 0x0C)
    hdr = dict(payload_len=n, flags=flags, coded=coded, param=param, uid=uid,
               format=tag, channels=channels, rate=rate, avg_bytes=avg,
               align=align, bits=bits)
    return hdr, res[HEADER_SIZE:HEADER_SIZE + n]


def decode_adpcm(payload):
    """4-bit IMA ADPCM -> 16-bit signed PCM, matching JUNGA01 0x4590 exactly."""
    pred = 0
    index = 0
    out = bytearray()
    pack = struct.Struct("<h").pack
    for byte in payload:
        for nib in (byte & 0xF, byte >> 4):
            delta = DELTA[(nib & 7) + index]
            pred += -delta if nib & 8 else delta
            # The engine clamps the predictor before it updates the index.
            if pred > 32767:
                pred = 32767
            elif pred < -32768:
                pred = -32768
            index += INDEX_ADJ[nib]
            if index < 0:
                index = 0
            elif index > INDEX_MAX:
                index = INDEX_MAX
            out += pack(pred)
    return bytes(out)


def encode_adpcm(pcm):
    """16-bit signed PCM -> 4-bit IMA ADPCM, inverse of decode_adpcm.

    Runs the decoder's own state machine and picks, at each sample, the
    nibble whose reconstruction is closest to the target. Because the
    decoder is deterministic, re-encoding a stream this tool decoded
    reproduces the original nibbles: 628/628 shipped resources round-trip
    byte-exactly (tools/roundtrip7l.py).
    """
    pred = 0
    index = 0
    nibs = []
    for s in struct.unpack("<%dh" % (len(pcm) // 2), pcm[:len(pcm) // 2 * 2]):
        best = None
        best_err = None
        for nib in range(16):
            delta = DELTA[(nib & 7) + index]
            p = pred - delta if nib & 8 else pred + delta
            p = 32767 if p > 32767 else (-32768 if p < -32768 else p)
            err = abs(p - s)
            if best_err is None or err < best_err:
                best_err, best = err, nib
        delta = DELTA[(best & 7) + index]
        pred += -delta if best & 8 else delta
        if pred > 32767:
            pred = 32767
        elif pred < -32768:
            pred = -32768
        index += INDEX_ADJ[best]
        if index < 0:
            index = 0
        elif index > INDEX_MAX:
            index = INDEX_MAX
        nibs.append(best)
    out = bytearray()
    for i in range(0, len(nibs) - 1, 2):
        out.append(nibs[i] | (nibs[i + 1] << 4))
    if len(nibs) & 1:
        out.append(nibs[-1])
    return bytes(out)


def build_resource(hdr, payload):
    """Inverse of parse_wave_header: rebuild a complete type-7 resource."""
    return struct.pack("<IHHhH", len(payload), hdr["flags"], hdr["coded"],
                       hdr["param"], hdr["uid"]) + struct.pack(
        "<HHIIHH", hdr["format"], hdr["channels"], hdr["rate"],
        hdr["avg_bytes"], hdr["align"], hdr["bits"]) + payload


def sounds_in_container(d, recs):
    # Index offsets are absolute file offsets: the last resource ends exactly
    # at the index table in every shipped .BIN.
    for i, (t, off, size) in enumerate(recs):
        if t == 7:
            yield i, d[off:off + size]


def write_wav(path, hdr, pcm):
    with wave.open(str(path), "wb") as w:
        w.setnchannels(hdr["channels"])
        w.setsampwidth(hdr["bits"] // 8)
        w.setframerate(hdr["rate"])
        w.writeframes(pcm)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("file", help="7L .BIN container")
    ap.add_argument("outdir", type=Path)
    ap.add_argument("maxsounds", nargs="?", type=int, default=10 ** 9)
    a = ap.parse_args()

    d = Path(a.file).read_bytes()
    _, slots = parse_header(d)
    recs = parse_index(d, slots)
    a.outdir.mkdir(parents=True, exist_ok=True)

    ok = skipped = 0
    frames = 0
    for i, res in sounds_in_container(d, recs):
        hdr, payload = parse_wave_header(res)
        if hdr["format"] != 1 or hdr["bits"] != 16:
            print(f"res{i:04d}: unexpected format {hdr}", file=sys.stderr)
            skipped += 1
            continue
        pcm = decode_adpcm(payload) if hdr["coded"] else payload
        write_wav(a.outdir / f"snd{i:04d}_uid{hdr['uid']:04x}.wav", hdr, pcm)
        frames += len(pcm) // (hdr["bits"] // 8 * hdr["channels"])
        ok += 1
        if ok >= a.maxsounds:
            break
    print(f"decoded {ok} sounds ({frames / 22050:.1f} s), {skipped} skipped")
    return 0


if __name__ == "__main__":
    sys.exit(main())
