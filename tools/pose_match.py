#!/usr/bin/env python3
"""Which animation pose is on screen? Template-match type-15 frame banks
against a captured frame of the original.

The side-by-side harness (`tools/compare_frames.py`) says *how much* of a
frame the engine reproduces. This tool answers the question underneath a
residual: given a captured reference frame, which frame of which type-15
animation is the original showing? That is what you need before "the engine
does not advance the timeline" can become a fix -- the phase of an animation
is not derivable from a global score (`findings/cycle_sweep.md`), but each
pose is an exact sprite placement, so it can be identified pixel-for-pixel.

Method: for every type-15 resource (or one `--res`), walk its frame bank
(`payload+0x14`, count at `payload+2`), decode each type-1 entry with the
same decoder the engine uses, place it with the engine's own box formula

    left = anchor_x + hot_x - (w-1)/2     (anchor 0,0 + the centred viewport)
    top  = anchor_y + hot_y - (h-1)/2

and score it against the reference indices:

    match     same / sprite_painted      -- is this pose exactly on screen?
    support   same / ref_painted[box]    -- how much of the box it explains

A pose at 100% match is on screen, full stop (transparent sprite pixels are
excluded, so a small correct sprite still scores 100%). Types 10 (hot-spot
override) are reported by their referenced sprite; type-13/7 entries in the
bank are behaviours/audio, not poses, and are listed as such.

Usage:
  tools/pose_match.py JUNGMAIN.BIN --reference /tmp/winbox/JUNGMAIN_menu.raw.bin
  tools/pose_match.py JUNGMAIN.BIN --reference FRAME --res 1004 --top 5
  tools/pose_match.py JUNGMAIN.BIN --reference FRAME --box 138,336,245,456
  tools/pose_match.py JUNGMAIN.BIN --reference FRAME --json /tmp/poses.json

Exit codes: 0 success, 1 error, 2 usage.

Reference frames are read through `compare_frames.load_reference`
(`*.raw.bin` from the dosbox-automation API, or a PNG), recovered to palette
indices exactly as the diff tool does, and are copyrighted game content that
stays out of this repo (capture recipe: `findings/oracle.md`).
"""
import argparse
import json
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import parse7l as p7                      # noqa: E402
from compare_frames import (BLACK, load_reference, palette_map,           # noqa: E402
                            recover_indices)
from render7l import decode_sprite, read_container                       # noqa: E402

TYPE15_FRAMES = 0x14      # u16 uid list start
TYPE15_COUNT = 2          # u16 frame count


def uid_to_index(uid):
    """uid -> container index (uid = index + 0x8ACF, PROJECT.md)."""
    return (uid - 0x8ACF) & 0xFFFF


def bank(container_index, count, payload):
    """Frame-bank uids of a type-15 payload, in engine order."""
    out = []
    for k in range(count):
        off = TYPE15_FRAMES + 2 * k
        if off + 2 > len(payload):
            break
        out.append(payload[off] | (payload[off + 1] << 8))
    return out


def place(width, height, hot, anchor, origin):
    """Engine box formula (jg_sprite_box + the centred viewport)."""
    hx, hy = hot
    left = anchor[0] + origin[0] + hx - (width - 1) // 2
    top = anchor[1] + origin[1] + hy - (height - 1) // 2
    return left, top, left + width, top + height


def score(rows, box, ref, fw, fh, region):
    """(same, sprite_painted, ref_painted) for one placed sprite.

    With `region`, both the sprite's pixels and the reference's painted area
    are clipped to it, so `match` and `support` stay fractions of the same
    window (otherwise a sprite larger than the region scores support > 100%).
    """
    left, top, right, bottom = box
    if region is None:
        x1, y1, x2, y2 = left, top, right, bottom
    else:
        x1, y1 = max(region[0], left), max(region[1], top)
        x2, y2 = min(region[2], right), min(region[3], bottom)
    same = painted = ref_painted = 0
    for y in range(max(y1, 0), min(y2, fh)):
        row = rows[y - top]
        base = y * fw
        for x in range(max(x1, 0), min(x2, fw)):
            v = row[x - left]
            if v != 0:                       # sprite pixel (0 = transparent)
                painted += 1
                if ref[base + x] == v:
                    same += 1
            if ref[base + x] != BLACK:
                ref_painted += 1
    return same, painted, ref_painted


def sprite_of(data, container_index, resn):
    """Decode one type-1 resource, top-down, plus its meta."""
    t, _o, _s = container_index[resn]
    if t != 1:
        return None
    r = decode_sprite(data)
    if not r:
        return None
    w, rows, meta = r
    return w, list(reversed(rows)), meta        # storage order -> screen order


def match_container(path, ref, fw, fh, only_res, region, top, min_px):
    data, container_index, _pal = read_container(path)
    _version, slots = p7.parse_header(data)
    origin = ((fw - 1) // 2, (fh - 1) // 2)
    rows_out = []
    for resn in range(len(container_index)):
        t, _off, _size = container_index[resn]
        if t != 15:
            continue
        if only_res is not None and resn != only_res:
            continue
        payload = p7.resource_bytes(data, slots, container_index[resn])
        count = int.from_bytes(payload[TYPE15_COUNT:TYPE15_COUNT + 2], "little")
        entries = []
        for frame, uid in enumerate(bank(container_index, count, payload)):
            idx = uid_to_index(uid)
            if idx >= len(container_index):
                continue
            et, _eo, _es = container_index[idx]
            if et != 1:
                entries.append(dict(frame=frame, uid=uid, res=idx, type=et,
                                    note="behaviour" if et == 13 else
                                         ("audio" if et == 7 else
                                          ("hot-spot override" if et == 10 else
                                           "not a sprite"))))
                continue
            sp = sprite_of(p7.resource_bytes(data, slots, container_index[idx]),
                           container_index, idx)
            if sp is None:
                entries.append(dict(frame=frame, uid=uid, res=idx, type=et,
                                    note="undecodable"))
                continue
            w, rows, meta = sp
            box = place(w, len(rows), meta["hot"], (0, 0), origin)
            same, painted, refp = score(rows, box, ref, fw, fh, region)
            if painted < min_px:
                continue
            entries.append(dict(
                frame=frame, uid=uid, res=idx, type=1, box=list(box),
                w=w, h=len(rows), hot=list(meta["hot"]),
                painted=painted, same=same,
                match=(same / painted) if painted else 0.0,
                support=(same / refp) if refp else 0.0))
        poses = [e for e in entries if e.get("painted")]
        poses.sort(key=lambda e: (-e["match"], -e["painted"]))
        if poses:
            rows_out.append(dict(res=resn, count=count, poses=poses[:top],
                                 bank=[e for e in entries if not e.get("painted")]))
    rows_out.sort(key=lambda r: -r["poses"][0]["match"])
    return rows_out


def print_report(path, rows, top, region):
    name = Path(path).name
    if not rows:
        print(f"{name}: no type-15 frame bank has a decodable sprite")
        return
    print(f"{name}: pose matches against the reference"
          + (f" (box {region})" if region else ""))
    for r in rows:
        best = r["poses"][0]
        if best["match"] < 0.5:
            continue
        print(f"  res{r['res']} ({r['count']} bank entries)")
        for e in r["poses"][:top]:
            if e["match"] < 0.5:
                continue
            x1, y1, x2, y2 = e["box"]
            print(f"    frame {e['frame']:>3}  sprite res {e['res']}"
                  f"  {e['w']}x{e['h']} hot({e['hot'][0]},{e['hot'][1]})"
                  f"  match {100.0 * e['match']:5.1f}% ({e['same']}/{e['painted']})"
                  f"  support {100.0 * e['support']:5.1f}%"
                  f"  box ({x1},{y1})-({x2},{y2})")


def main(argv):
    ap = argparse.ArgumentParser(
        description=__doc__.split("\n\n")[0],
        formatter_class=argparse.RawDescriptionHelpFormatter, epilog=__doc__)
    ap.add_argument("container", help="7L .BIN container")
    ap.add_argument("--reference", required=True,
                    help="captured frame (*.raw.bin from the API, or *.png)")
    ap.add_argument("--res", type=int, default=None,
                    help="only this type-15 resource")
    ap.add_argument("--box", default=None,
                    help="restrict scoring to x1,y1,x2,y2 of the frame")
    ap.add_argument("--top", type=int, default=4,
                    help="poses shown per resource (default 4)")
    ap.add_argument("--min-px", type=int, default=40,
                    help="ignore poses with fewer painted pixels (default 40)")
    ap.add_argument("--json", default=None, help="write the full report here")
    args = ap.parse_args(argv[1:])

    region = None
    if args.box:
        try:
            region = tuple(int(v) for v in args.box.split(","))
            if len(region) != 4:
                raise ValueError
        except ValueError:
            sys.exit("error: --box wants x1,y1,x2,y2")

    try:
        rgb, fw, fh = load_reference(args.reference)
    except Exception as exc:                       # noqa: BLE001
        sys.exit(f"error: {exc}")
    pal = palette_map(args.container)
    ref, unexplained, _distinct = recover_indices(rgb, fw, fh, pal, False,
                                                  allow_unexplained=False)
    del rgb
    if unexplained:
        print(f"warning: {unexplained} reference pixels outside the palette",
              file=sys.stderr)

    rows = match_container(args.container, ref, fw, fh, args.res, region,
                           args.top, args.min_px)
    print_report(args.container, rows, args.top, region)
    if args.json:
        Path(args.json).write_text(json.dumps(
            dict(container=str(args.container), reference=str(args.reference),
                 frame=[fw, fh], box=region, results=rows), indent=2) + "\n")
        print(f"  report: {args.json}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
