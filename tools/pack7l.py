#!/usr/bin/env python3
"""Build a *script pack*: a 7L container with the media stripped out.

The rewrite's runtime data is split in two, because the two halves are
different problems:

  * the **media** (type 1 sprites, type 7 audio) is converted to open formats by
    `tools/assets7l.py export` — PNG indices + WAV PCM + a manifest, all
    decoded data that a reimplementation could also *author*;
  * the **script layer** (types 9/10/11/13/14/15/16 — command streams, tables,
    frame lists, behaviour records) is 7L bytecode that the VM interprets. It is
    not decompiled here; this tool repackages it, so the engine's runtime input
    is a file this project produces rather than the shipped container.

The output is a valid 7L container in which every index entry is still present
(the scene's index space must not change: script uids, table uids, type-audit
checks and the script-call convention all address resources by index), but the
media payloads are gone — such a record is `{type, 0, 0}`. Media identity moves
to the asset manifest, which already carries each sprite's and sound's `uid`, and
the engine resolves it there (`jg_assets_find_uid`).

    tools/pack7l.py build JUNGMAIN.BIN JUNGMAIN.pack.BIN [--export-assets DIR]

`--export-assets` also runs the archival export next to the pack, so one command
produces both halves a scene needs.

What is copied verbatim: slot 3 (variable inits), slot 4 (names), slot 6
(palette) and the directory heap (slot 5), which is rebuilt by concatenating the
dir-type payloads in index order (they tile it exactly, like the original).

Verification is `engine/tests/pack_gate.py`: every scene packed this way must
render byte-identically to the original when the engine is given the pack plus
the asset export — same frame, same script-call/error/no-op counts.
"""
import argparse
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from parse7l import (DIR_TYPES, SLOT_TABLE, parse_header, parse_index,
                     resource_bytes)

SLOT_NAMES = ["index", "unused1", "unused2", "small", "names", "directory",
              "palette", "unused7", "unused8"]


def build(src: Path, dst: Path) -> dict:
    d = src.read_bytes()
    version, slots = parse_header(d)
    recs = parse_index(d, slots)

    # 1. the directory heap: every dir-type payload, in index order.
    heap = bytearray()
    new_recs = []
    media = 0
    for t, _o, s in recs:
        if t in DIR_TYPES:
            payload = resource_bytes(d, slots, (t, _o, s))
            new_recs.append((t, len(heap), len(payload)))
            heap += payload
        else:
            # Media (and any type the engine never reads as bytes): kept in the
            # index so the index space is unchanged, with no payload.
            media += 1
            new_recs.append((t, 0, 0))

    # 2. slots that are copied verbatim.
    def slot_bytes(i):
        off, size = slots[i]
        return d[off:off + size] if size else b""

    copied = {3: slot_bytes(3), 4: slot_bytes(4), 6: slot_bytes(6)}

    # 3. lay the file out: header, index, small, names, heap, palette.
    header_len = SLOT_TABLE + 9 * 8
    out = bytearray(header_len)
    out[0:2] = b"7L"
    struct.pack_into("<H", out, 2, version or 0x011E)

    layout = {}
    def place(i, blob):
        layout[i] = (len(out), len(blob))
        out.extend(blob)
        if len(out) % 4:                       # keep slots 4-byte aligned
            out.extend(b"\0" * (4 - len(out) % 4))

    index = bytearray()
    for t, o, s in new_recs:
        index += struct.pack("<HII", t, o, s)
    place(0, bytes(index))
    place(1, b"")
    place(2, b"")
    place(3, copied[3])
    place(4, copied[4])
    place(5, bytes(heap))
    place(6, copied[6])
    place(7, b"")
    place(8, b"")
    for i, (off, size) in layout.items():
        struct.pack_into("<II", out, SLOT_TABLE + 8 * i, off, size)

    dst.write_bytes(bytes(out))
    return dict(container=src.name, version=version, resources=len(new_recs),
                dir_bytes=len(heap), media=media, bytes=len(out))


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("command", choices=("build",))
    ap.add_argument("file", type=Path, help="the shipped 7L container")
    ap.add_argument("out", type=Path, help="the script pack to write")
    ap.add_argument("--export-assets", type=Path, metavar="DIR",
                    help="also run tools/assets7l.py export into DIR")
    a = ap.parse_args()
    info = build(a.file, a.out)
    print(f"{a.file.name}: script pack -> {a.out} "
          f"({info['resources']} index entries, {info['dir_bytes']} bytes of "
          f"script layer, {info['media']} media entries emptied)")
    if a.export_assets:
        from assets7l import export
        m = export(a.file, a.export_assets)
        print(f"{a.file.name}: {len(m['sprites'])} sprites, "
              f"{len(m['sounds'])} sounds + manifest.json -> {a.export_assets}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
