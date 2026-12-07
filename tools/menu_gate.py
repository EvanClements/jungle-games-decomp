#!/usr/bin/env python3
"""Tell a captured oracle frame's *screen* apart: is it the menu yet?

`tools/oracle.sh run` returns as soon as the adapter is in 640x480x256, and the
game reaches that mode for its **title** screen first (Timon & Pumbaa on the
waterfall, drawn from another container with another palette). The menu proper
— the signs, the pond, the animated waterfall — arrives a minute or two later,
and only that screen is what the engine renders and `compare_frames.py` diffs.

The discriminator is the palette, which `findings/oracle.md` proves exactly:
every pixel of a menu frame is `expand6()` of a JUNGMAIN palette entry. Measured
on the same run, 100.00% of the menu frame's pixels are explained by it and
about 7% of the title frame's are (the rest come from the title's own palette),
so a 99% threshold separates them with a wide margin.

    tools/menu_gate.py --container JUNGMAIN.BIN --frame F.png [--min 0.99]
    tools/menu_gate.py --container JUNGMAIN.BIN --frame F.raw.bin

Prints `explained=<fraction> painted=<fraction> distinct=<n>` and exits 0 when
the *painted* pixels are at least `--min` explained by the palette and the
screen is at least `--min-painted` painted (a black screen must not pass); 1
otherwise, 2 on a usage/IO error. Uses the same PNG/raw reader
and palette model as `tools/compare_frames.py`, so the gate and the diff cannot
drift apart.
"""
import argparse
import sys
from pathlib import Path
from collections import Counter

sys.path.insert(0, str(Path(__file__).resolve().parent))
from compare_frames import load_reference, palette_map  # noqa: E402


def explained_fraction(path, container):
    """(explained among painted, painted fraction, distinct colours).

    Black is *not* evidence: a black screen, a booting guest and the game's
    reserved DAC slots all capture as (0,0,0), so counting black as explained
    makes every frame pass. The gate therefore scores only painted pixels
    (anything but RGB black) and needs a painted screen as well.
    """
    rgb, w, h = load_reference(path)
    pal = palette_map(container)
    known = set(pal.values())
    n = w * h
    counts = Counter(
        (rgb[3 * i], rgb[3 * i + 1], rgb[3 * i + 2]) for i in range(n))
    painted = sum(c for k, c in counts.items() if k != (0, 0, 0))
    hit = sum(c for k, c in counts.items() if k != (0, 0, 0) and k in known)
    return (hit / painted if painted else 0.0), painted / n, len(counts)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--container", required=True, help="JUNGMAIN.BIN")
    ap.add_argument("--frame", required=True, help="captured PNG or raw.BIN")
    ap.add_argument("--min", type=float, default=0.99,
                    help="explained fraction of painted pixels required (default 0.99)")
    ap.add_argument("--min-painted", type=float, default=0.5,
                    help="painted (non-black) fraction required (default 0.5)")
    a = ap.parse_args()
    try:
        frac, painted, distinct = explained_fraction(a.frame, a.container)
    except SystemExit:
        raise
    except Exception as exc:                       # noqa: BLE001 - report, exit 2
        print(f"error: {a.frame}: {exc}", file=sys.stderr)
        return 2
    print(f"explained={frac:.4f} painted={painted:.4f} distinct={distinct}")
    ok = frac >= a.min and painted >= a.min_painted
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
