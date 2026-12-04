#!/usr/bin/env python3
"""Side-by-side frame comparison against the original game (the oracle).

The rewrite's correctness criterion is behavioural, so the engine is rendered
headless (`jg_dump_frame`) and diffed against a frame captured from the
original running under dosbox-automation. See findings/oracle.md for the
capture recipe and the proven palette model.

Reference frames come in two forms:

  *.raw.bin   the `/api/v1/video/frame` body: 15-byte header
              {u32 w, u32 h, u32 pitch, u16 pixel_format, u8 palette_count}
              followed by h*pitch bytes of BGRX32 (X ignored)
  *.png       the same frame offered by the API's PNG encoder

The guest runs 8bpp VESA, but the API hands back truecolour: each pixel is
`expand6(palette[i])` with

    expand6(v) = round(((v >> 2) * 255) / 63)

which was proven to explain 100% of a captured menu frame (findings/oracle.md).
Because that mapping is injective on the shipped palettes, the reference can be
recovered exactly as palette indices -- the same form `jg_scene_render` writes.
That is what this tool diffs; no RGB round-trip and no palette fades in the way.

One ambiguity is resolved by convention. The reserved DAC slots 0..9 and any
container entry that expands to (0,0,0) both capture as RGB black, and the API
does not expose the guest's index. This tool normalises **screen black to index
0** on both sides (the engine's clear/transparent index, and the game's clear)
so the diff measures painted content. A sprite that deliberately paints with
such a black entry is therefore indistinguishable from an unpainted pixel; the
JUNGMAIN palette has exactly one (entry 194, 6,631 px in the reference frame).
Pass `--keep-black-indices` to compare raw indices instead.

Usage:

  tools/compare_frames.py --container JUNGMAIN.BIN \\
      --reference /tmp/winbox/JUNGMAIN_menu.raw.bin

  # same, but let it run the engine itself through build/jg_dump_frame
  tools/compare_frames.py --container JUNGMAIN.BIN \\
      --reference /tmp/winbox/JUNGMAIN_menu.raw.bin --ticks 60

  # diff image + machine-readable report
  tools/compare_frames.py ... --diff-png /tmp/diff.png --json /tmp/diff.json

  # largest clusters of wrong-index pixels (absent/frozen sprites)
  tools/compare_frames.py ... --clusters 12

The engine frame is W*H palette indices, one byte per pixel, row-major.
`--engine-frame FILE` consumes a previously dumped frame; otherwise the tool
runs `--dump-bin` (default: build/jg_dump_frame next to this repo).

Exit codes: 0 success, 1 error, 2 usage, 3 below `--min-coverage`.
"""
import argparse
import json
import os
import struct
import subprocess
import sys
import tempfile
from collections import Counter
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from render7l import PALETTE_BASE, read_container  # noqa: E402

RAW_HEADER = struct.Struct("<IIIHB")
BLACK = 0


def expand6(v):
    """Proven oracle expansion: container 8-bit channel through a 6-bit DAC."""
    return ((v >> 2) * 255 + 31) // 63


def black_aliases(pal):
    """Container indices that capture as RGB black (ambiguous with DAC 0)."""
    return {i for i, rgb in pal.items() if rgb == (0, 0, 0)}


def load_reference(path, w=None, h=None):
    """Return (indices, width, height) or (rgb, width, height) for PNG.

    raw.BIN -> palette RGB triples (BGRX32 unpacked), PNG -> RGB triples.
    Both are packed flat, 3 bytes per pixel, row-major.
    """
    data = Path(path).read_bytes()
    if data[:8] == b"\x89PNG\r\n\x1a\n":
        try:
            from PIL import Image
        except ImportError:
            sys.exit("error: reading a reference PNG needs Pillow (pip install pillow)")
        im = Image.open(path)
        if im.mode != "RGB":
            im = im.convert("RGB")
        return im.tobytes(), im.width, im.height

    if len(data) < RAW_HEADER.size:
        sys.exit(f"error: {path}: too short for a frame header")
    fw, fh, pitch, fmt, _pal = RAW_HEADER.unpack_from(data, 0)
    if fmt not in (24, 32):
        sys.exit(f"error: {path}: unsupported pixel_format {fmt} (want 24/32)")
    if w is not None and (fw != w or fh != h):
        sys.exit(f"error: reference is {fw}x{fh}, expected {w}x{h}")
    if len(data) < RAW_HEADER.size + fh * pitch:
        sys.exit(f"error: {path}: truncated frame body")
    bpp = fmt // 8
    body = data[RAW_HEADER.size:]
    rgb = bytearray(fw * fh * 3)
    o = 0
    for y in range(fh):
        row = body[y * pitch:]
        for x in range(fw):
            p = x * bpp
            # stored BGRX; X is padding
            rgb[o] = row[p + 2]
            rgb[o + 1] = row[p + 1]
            rgb[o + 2] = row[p]
            o += 3
    return bytes(rgb), fw, fh


def palette_map(container):
    """index -> (r,g,b) for the 232 container entries, offset by PALETTE_BASE."""
    _data, _index, pal = read_container(container)
    out = {}
    for i, (r, g, b) in enumerate(pal):
        out[i + PALETTE_BASE] = (expand6(r), expand6(g), expand6(b))
    return out


def recover_indices(rgb, w, h, pal, keep_black, allow_unexplained=False):
    """Map RGB pixels back to palette indices; report unexplained pixels."""
    aliases = set() if keep_black else black_aliases(pal)
    inv = {}
    for idx, key in pal.items():
        if idx in aliases:
            continue                     # RGB black -> index 0, see module doc
        if key in inv:
            sys.exit(f"error: palette is not injective at {key}:"
                     f" entries {inv[key]} and {idx}")
        inv[key] = idx
    out = bytearray(w * h)
    missing = Counter()
    n = w * h
    for i in range(n):
        key = (rgb[3 * i], rgb[3 * i + 1], rgb[3 * i + 2])
        if key == (0, 0, 0) and not keep_black:
            out[i] = BLACK               # screen black -> clear index
            continue
        idx = inv.get(key)
        if idx is None:
            missing[key] += 1
            out[i] = BLACK
        else:
            out[i] = idx
    if missing:
        total = sum(missing.values())
        sample = ", ".join(str(k) for k in list(missing)[:5])
        msg = (f"error: {total} reference pixels ({100.0 * total / n:.2f}%)"
               f" are not in the container palette ({len(missing)} distinct:"
               f" {sample})")
        if not allow_unexplained:
            sys.exit(msg + "\n       (pass --allow-unexplained to diff anyway)")
        print("warning: " + msg, file=sys.stderr)
    return out, sum(missing.values()), len(missing)


def engine_frame(args, w, h):
    if args.engine_frame:
        frame = Path(args.engine_frame).read_bytes()
    else:
        if not Path(args.dump_bin).exists():
            sys.exit(f"error: {args.dump_bin} not found\n"
                     "       build it: cmake -S engine -B build &&"
                     " cmake --build build --target jg_dump_frame")
        with tempfile.NamedTemporaryFile(suffix=".raw", delete=False) as tf:
            tmp = tf.name
        try:
            cmd = [args.dump_bin, args.container, "--out", tmp,
                   "--w", str(w), "--h", str(h),
                   "--ticks", str(args.ticks),
                   "--tick-ms", str(args.tick_ms)]
            if args.mouse:
                cmd += ["--mouse", args.mouse]
            r = subprocess.run(cmd, capture_output=True, text=True)
            for line in r.stderr.splitlines():
                print(f"  engine: {line}", file=sys.stderr)
            if r.returncode != 0:
                sys.exit(f"error: {args.dump_bin} failed"
                         f" ({r.returncode})")
            frame = Path(tmp).read_bytes()
        finally:
            try:
                os.unlink(tmp)
            except OSError:
                pass
    if len(frame) != w * h:
        sys.exit(f"error: engine frame is {len(frame)} bytes,"
                 f" expected {w * h} ({w}x{h})")
    return frame


def normalize_black(frame, pal, keep_black):
    """Collapse palette entries that capture as RGB black onto index 0."""
    if keep_black:
        return frame, 0
    aliases = black_aliases(pal)
    if not aliases:
        return frame, 0
    out = bytearray(frame)
    n = 0
    for i, v in enumerate(out):
        if v in aliases:
            out[i] = BLACK
            n += 1
    return bytes(out), n


def tile_report(ref, eng, w, h, tile):
    rows = []
    for ty in range(0, h, tile):
        for tx in range(0, w, tile):
            x1, y1 = min(tx + tile, w), min(ty + tile, h)
            ref_nz = eng_nz = both_nz = same = 0
            for y in range(ty, y1):
                base = y * w
                for x in range(tx, x1):
                    a, b = ref[base + x], eng[base + x]
                    if a != BLACK:
                        ref_nz += 1
                        if b != BLACK:
                            both_nz += 1
                            if a == b:
                                same += 1
                    if b != BLACK:
                        eng_nz += 1
            rows.append(dict(x=tx, y=ty, w=x1 - tx, h=y1 - ty,
                             ref_nz=ref_nz, eng_nz=eng_nz,
                             both_nz=both_nz, same=same,
                             coverage=(eng_nz / ref_nz) if ref_nz else None,
                             precision=(same / eng_nz) if eng_nz else None))
    return rows


def summarize(ref, eng, w, h, tile, top):
    n = w * h
    ref_nz = sum(1 for v in ref if v != BLACK)
    eng_nz = sum(1 for v in eng if v != BLACK)
    both = same = 0
    spill = 0
    for a, b in zip(ref, eng):
        if a != BLACK and b != BLACK:
            both += 1
            if a == b:
                same += 1
        elif b != BLACK:
            spill += 1
    ref_hist = Counter(ref)
    eng_hist = Counter(eng)
    ref_entries = {i for i, c in ref_hist.items() if i != BLACK and c}
    eng_entries = {i for i, c in eng_hist.items() if i != BLACK and c}
    shared = ref_entries & eng_entries
    missing = sorted(((i, ref_hist[i]) for i in ref_entries - eng_entries),
                     key=lambda kv: -kv[1])
    extra = sorted(((i, eng_hist[i]) for i in eng_entries - ref_entries),
                   key=lambda kv: -kv[1])

    tiles = tile_report(ref, eng, w, h, tile) if tile > 0 else []
    ref_tiles = [t for t in tiles if t["ref_nz"]]
    weak = [t for t in ref_tiles if t["eng_nz"] < 0.10 * t["ref_nz"]]

    return dict(
        width=w, height=h, pixels=n, tile=tile,
        ref_nonblack=ref_nz, engine_nonblack=eng_nz,
        coverage=(eng_nz / ref_nz) if ref_nz else None,
        ref_entries=len(ref_entries), engine_entries=len(eng_entries),
        shared_entries=len(shared),
        entry_overlap=(len(shared) / len(eng_entries)) if eng_entries else None,
        both_nonblack=both,
        exact_match=same,
        positional_match=(same / ref_nz) if ref_nz else None,
        match_of_engine=(same / eng_nz) if eng_nz else None,
        spill=spill,
        missing_indices=missing[:top],
        extra_indices=extra[:top],
        tiles_total=len(ref_tiles), tiles_weak=len(weak),
        worst_tiles=sorted(ref_tiles, key=lambda t: (t["coverage"]
                                                     if t["coverage"] is not None
                                                     else 9))[:top],
        tiles=tiles,
    )


def diff_png(path, ref, eng, w, h, pal):
    try:
        from PIL import Image
    except ImportError:
        sys.exit("error: --diff-png needs Pillow")
    im = Image.new("RGB", (w, h))
    px = im.load()
    for y in range(h):
        base = y * w
        for x in range(w):
            a, b = ref[base + x], eng[base + x]
            if a == b and a != BLACK:
                px[x, y] = (110, 110, 110)          # agree, painted
            elif a == b:
                px[x, y] = (0, 0, 0)                # agree, empty
            elif b == BLACK:
                p = pal.get(a, (0, 0, 0))
                px[x, y] = (p[0] // 2, p[1] // 2, p[2] // 2)   # missing
            elif a == BLACK:
                px[x, y] = (0, 160, 0)              # engine spilled
            else:
                px[x, y] = (255, 0, 0)              # wrong index
    im.save(path)


def cluster_report(ref, eng, w, h, limit):
    """Connected regions of wrong-index pixels, largest first.

    Only pixels where BOTH frames are painted are clustered: a missing engine
    paint already shows up as `spill`/`coverage`, so clustering "missing" and
    "spilled" separately keeps this report about *layout and content* -- which
    object paints where, and with what.

    A big solid cluster = something in the wrong place or the wrong frame of
    an animation; a scattering of small ones = per-pixel noise. This is what
    turned the JUNGMAIN residual from a 7% number into "Pumbaa is absent,
    the waterfall is frozen on a sprite-less frame" (2026-12-04).
    """
    if limit <= 0:
        return []
    mask = bytearray(w * h)
    for i, (a, b) in enumerate(zip(ref, eng)):
        if a != b and a != BLACK and b != BLACK:
            mask[i] = 1
    seen = bytearray(w * h)
    out = []
    for start in range(w * h):
        if not mask[start] or seen[start]:
            continue
        stack = [start]
        seen[start] = 1
        n = 0
        l = r = start % w
        t = b = start // w
        hist = Counter()
        while stack:
            k = stack.pop()
            x, y = k % w, k // w
            n += 1
            hist[ref[k]] += 1
            if x < l:
                l = x
            if x > r:
                r = x
            if y < t:
                t = y
            if y > b:
                b = y
            for nk in (k - w, k + w, k - 1, k + 1):
                if nk < 0 or nk >= w * h or not mask[nk] or seen[nk]:
                    continue
                if abs((nk % w) - x) > 1:      # no row wrap for the x+-1 steps
                    continue
                seen[nk] = 1
                stack.append(nk)
        out.append(dict(pixels=n, box=[l, t, r, b],
                        w=r - l + 1, h=b - t + 1,
                        ref_indices=[[i, c] for i, c in hist.most_common(4)]))
    out.sort(key=lambda c: -c["pixels"])
    return out[:limit]


def print_clusters(s):
    clusters = s.get("clusters")
    if not clusters:
        return
    total = sum(c["pixels"] for c in clusters)
    print(f"  wrong-index clusters (both painted): {len(clusters)} shown,"
          f" {total} px in them; largest first")
    for c in clusters:
        x1, y1, x2, y2 = c["box"]
        top = ", ".join(f"{i}x{n}" for i, n in c["ref_indices"])
        print(f"    {c['pixels']:>6} px  ({x1:>3},{y1:>3})-({x2:>3},{y2:>3})"
              f"  {c['w']:>3}x{c['h']:<3}  ref idx {top}")


def print_report(s, top):
    n = s["pixels"]
    pct = lambda v: f"{100.0 * v:.1f}%" if v is not None else "n/a"  # noqa: E731
    print(f"frame {s['width']}x{s['height']}")
    print(f"  non-black:  engine {s['engine_nonblack']:>7} ({pct(s['engine_nonblack'] / n)})"
          f"   reference {s['ref_nonblack']:>7} ({pct(s['ref_nonblack'] / n)})")
    print(f"  coverage:   {pct(s['coverage'])} of the reference's painted pixels")
    print(f"  exact match at same pixel: {s['exact_match']} "
          f"({pct(s['positional_match'])} of reference paint, "
          f"{pct(s['match_of_engine'])} of engine paint)")
    print(f"  engine paint where reference is empty: {s['spill']}")
    print(f"  palette entries: engine {s['engine_entries']}, "
          f"reference {s['ref_entries']}, shared {s['shared_entries']} "
          f"({pct(s['entry_overlap'])} of engine)")
    if s["missing_indices"]:
        print("  indices the reference uses but the engine never paints: "
              + ", ".join(f"{i}({c})" for i, c in s["missing_indices"]))
    if s["extra_indices"]:
        print("  indices the engine uses that the reference never uses: "
              + ", ".join(f"{i}({c})" for i, c in s["extra_indices"]))
    print(f"  {s['tile']}px tiles with reference content: {s['tiles_total']};"
          f" engine covers <10% in {s['tiles_weak']}")
    for t in s["worst_tiles"][:top]:
        print(f"    tile ({t['x']:>3},{t['y']:>3}) ref {t['ref_nz']:>5}"
              f" eng {t['eng_nz']:>5} same {t['same']:>5}"
              f" coverage {pct(t['coverage'])}")
    print_clusters(s)


def main():
    ap = argparse.ArgumentParser(
        description=__doc__.split("\n\n")[0],
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog=__doc__)
    ap.add_argument("--container", required=True,
                    help="7L .BIN container the frame was rendered from")
    ap.add_argument("--reference", required=True,
                    help="raw .bin (API body) or .png reference frame")
    ap.add_argument("--engine-frame",
                    help="pre-dumped engine frame (w*h indices); "
                         "otherwise build/jg_dump_frame is run")
    ap.add_argument("--dump-bin", default=None,
                    help="jg_dump_frame path (default: build/jg_dump_frame)")
    ap.add_argument("--ticks", type=int, default=0,
                    help="tick/animate iterations before the render (default 0)")
    ap.add_argument("--tick-ms", type=int, default=16,
                    help="timestamp step per tick (default 16)")
    ap.add_argument("--mouse", help="mouse position X,Y before ticking")
    ap.add_argument("--tile", type=int, default=80,
                    help="tile size for the layout report (0 disables; default 80)")
    ap.add_argument("--top", type=int, default=8,
                    help="rows shown for worst tiles / index lists (default 8)")
    ap.add_argument("--clusters", type=int, default=8,
                    help="report the N largest clusters of wrong-index pixels"
                         " (0 disables; default 8)")
    ap.add_argument("--json", help="write the full report as JSON here")
    ap.add_argument("--diff-png", help="write a colour-coded diff image here")
    ap.add_argument("--allow-unexplained", action="store_true",
                    help="diff even if reference pixels fall outside the palette")
    ap.add_argument("--keep-black-indices", action="store_true",
                    help="do not normalise RGB-black palette entries to index 0")
    ap.add_argument("--min-coverage", type=float, default=None,
                    help="exit 3 if coverage falls below this fraction")
    ap.add_argument("--min-match", type=float, default=None,
                    help="exit 3 if exact positional match falls below this fraction")
    args = ap.parse_args()

    if args.dump_bin is None:
        root = Path(__file__).resolve().parent.parent
        args.dump_bin = str(root / "build" / "jg_dump_frame")

    pal = palette_map(args.container)
    rgb, w, h = load_reference(args.reference)
    ref, unexplained, unexplained_distinct = recover_indices(
        rgb, w, h, pal, args.keep_black_indices, args.allow_unexplained)
    del rgb

    eng = engine_frame(args, w, h)
    eng, normalized = normalize_black(eng, pal, args.keep_black_indices)
    if normalized:
        print(f"  normalised {normalized} engine pixels painted with a"
              f" black-aliased palette entry to index 0", file=sys.stderr)

    s = summarize(ref, eng, w, h, args.tile, args.top)
    s["clusters"] = cluster_report(ref, eng, w, h, args.clusters)
    s["reference"] = str(args.reference)
    s["container"] = str(args.container)
    s["unexplained_pixels"] = unexplained
    s["unexplained_distinct"] = unexplained_distinct
    s["engine_black_aliases"] = normalized
    print_report(s, args.top)

    if args.diff_png:
        diff_png(args.diff_png, ref, eng, w, h, pal)
        print(f"  diff image: {args.diff_png}")
    if args.json:
        Path(args.json).write_text(json.dumps(s, indent=2) + "\n")
        print(f"  report: {args.json}")

    if args.min_coverage is not None and s["coverage"] is not None \
            and s["coverage"] < args.min_coverage:
        print(f"error: coverage {s['coverage']:.4f} < {args.min_coverage}",
              file=sys.stderr)
        return 3
    if args.min_match is not None and s["positional_match"] is not None \
            and s["positional_match"] < args.min_match:
        print(f"error: positional match {s['positional_match']:.4f}"
              f" < {args.min_match}", file=sys.stderr)
        return 3
    return 0


if __name__ == "__main__":
    sys.exit(main())
