#!/usr/bin/env python3
"""Gate the engine against a captured frame of the original game.

This is the corpus half of the side-by-side harness (findings/oracle.md): it
runs `jg_dump_frame` through tools/compare_frames.py and fails when the frame
agreement drops below the floors below. It needs two things that are not in
this repository -- the shipped `.BIN` containers (JUNGLE_DATA) and a frame
captured from the original (`*.raw.bin`) -- so it exits 77 (ctest "skip") when
either is absent, exactly like the other corpus tests. A green CI run
therefore still does not prove corpus parity; a run with the data does.

Configuration (environment):

  JUNGLE_DATA         directory holding JUNGMAIN.BIN and the other containers
  JUNGLE_ORACLE_MOUSE the pointer position the capture was taken with, "x,y".
                      The menu's hover state follows the pointer, so a capture
                      and the engine must agree; unset = the engine's default.
  JUNGLE_ORACLE_REF   the captured reference frame (.raw.bin or .png); if
                      unset, these are tried:
                        $JUNGLE_DATA/oracle/JUNGMAIN_menu.raw.bin
                        $JUNGLE_DATA/JUNGMAIN_menu.raw.bin
                        ~/jungle-oracle/JUNGMAIN_menu.raw.bin
                        the newest ~/.cache/jungle-oracle/refs/JUNGMAIN_menu*

Usage: oracle_gate.py <jg_dump_frame> [compare_frames.py]

The floors are a ratchet: raise them in the same commit that improves the
frame, never lower them. They were set from the 2026-12-04 state
(tick 0: 93.04% / tick 22: 94.21%) with a little headroom so that a
legitimate one-pixel change elsewhere does not turn CI red for nothing.
Re-measured 2026-12-07 against the first capture that is not black (the
generic SVGA256 driver on an emulated ET4000, findings/oracle.md "B6 closed"):
95.53% / 95.73% / 96.60%, all three cases green with no floor change.
Re-measured 2026-12-08 after the 90/91 record port: 95.58% / 96.10% / 97.01%
(best phase tick 15 instead of 95), and the floors were raised to
95.3% / 95.8% / 96.8%.
"""
import os
import subprocess
import sys
from pathlib import Path

SCENE = "JUNGMAIN.BIN"

# (label, ticks, min coverage, min positional match). The match floor sits a
# few tenths of a point under the measured value on purpose; the point is to
# catch regressions of the *shape* of the frame (objects vanishing, palette
# collapse), not to freeze the last 0.1%.
CASES = [
    # 2026-12-04: tick 0 was raised to 0.945 after tag 0x22 landed (0.9497
    # measured). Tick 22 stays at the shipped 0.940: the *correct* kind-1
    # frame advance (see runtime.c) now animates every window, and the menu's
    # object 0x8D12 carries the wrong behaviour (res603 instead of res599),
    # so its scenery frames paint at the warthog's anchor and the tick-22
    # measurement moved 0.9542 -> 0.9468. Fix the binding, then raise again.
    # 2026-12-04 (later): the initial-sprite gate now rejects only the 0xFFFF
    # sentinel, which brings JUNGMAIN's frog (res1924, ~1.6k px) into
    # existence. Measured against the fresh-boot capture: 0.953 / 0.960 /
    # 0.973 (best phase 120).
    # 2026-12-08: the 90/91 record port (behaviour_records.md §15) makes the
    # menu's kind-21 callbacks fire when the walker reaches them instead of
    # every frame. Measured 0.9558 / 0.9610 / 0.9701 (best phase now tick 15),
    # so the ratchet moves up again: 0.953 / 0.958 / 0.968.
    ("menu at load",        0, 0.990, 0.953),
    ("menu after 352 ms",  22, 0.990, 0.958),
    # The capture is one moment of a *running* animation (the menu's warthog
    # walks, its windows step, and the live instance had been idling for
    # hours), so a fixed tick measures both the engine's shape and an
    # arbitrary phase offset. This case sweeps the first two seconds and
    # takes the best phase: it is the metric that says "the animation is
    # reproduced", while the fixed-tick cases keep pinning the load state.
    # Measured 2026-12-04: 96.58 % at tick 90 against the neutral-mouse
    # capture.
    ("menu animation (best phase)", tuple(range(0, 121, 5)), 0.990, 0.968),
]


def find_reference():
    env = os.environ.get("JUNGLE_ORACLE_REF")
    if env:
        return Path(env) if Path(env).exists() else None
    data = os.environ.get("JUNGLE_DATA")
    cands = []
    if data:
        cands += [Path(data) / "oracle" / "JUNGMAIN_menu.raw.bin",
                  Path(data) / "JUNGMAIN_menu.raw.bin"]
    cands.append(Path.home() / "jungle-oracle" / "JUNGMAIN_menu.raw.bin")
    for c in cands:
        if c.exists():
            return c
    # tools/oracle.sh keeps its frames outside the repository (they are
    # copyrighted); take the newest capture it made, if any. This is what makes
    # the gate run instead of skipping on a machine that has booted the oracle.
    refs = Path.home() / ".cache" / "jungle-oracle" / "refs"
    if refs.is_dir():
        shots = sorted(refs.glob("JUNGMAIN_menu*.png")) or \
                sorted(refs.glob("JUNGMAIN_menu*.raw.bin"))
        if shots:
            newest = max(shots, key=lambda q: q.stat().st_mtime)
            return newest
    # Anywhere under the data directory, so a copy kept next to the game files
    # is found without an extra variable.
    if data:
        for pat in ("**/JUNGMAIN_menu.raw.bin", "**/*menu*.raw.bin",
                    "**/*menu*.png"):
            hits = sorted(Path(data).glob(pat))
            if hits:
                return hits[0]
    return None


def main(argv):
    if len(argv) < 2:
        sys.exit("usage: oracle_gate.py <jg_dump_frame> [compare_frames.py]")
    dump = Path(argv[1])
    root = Path(__file__).resolve().parent.parent.parent
    tool = Path(argv[2]) if len(argv) > 2 else root / "tools" / "compare_frames.py"

    data = os.environ.get("JUNGLE_DATA")
    if not data:
        print("skip: JUNGLE_DATA is not set", file=sys.stderr)
        return 77
    container = Path(data) / SCENE
    if not container.exists():
        print(f"skip: {container} not found", file=sys.stderr)
        return 77
    ref = find_reference()
    if ref is None:
        print("skip: no oracle frame (set JUNGLE_ORACLE_REF); see"
              " findings/oracle.md for the capture recipe", file=sys.stderr)
        return 77
    try:
        import PIL  # noqa: F401
    except ImportError:
        print("skip: Pillow is not installed (needed for the diff tool)",
              file=sys.stderr)
        return 77

    import json
    import tempfile

    worst = 0
    for label, ticks, min_cov, min_match in CASES:
        # `ticks` is one value, or a sequence to sweep: the best phase wins
        # (used for the animation case, where the capture's phase is unknown).
        sweep = ticks if isinstance(ticks, tuple) else (ticks,)
        cov = match = None
        best_tick = None
        for t in sweep:
            with tempfile.NamedTemporaryFile(suffix=".json", delete=False) as tf:
                report = tf.name
            try:
                cmd = [sys.executable, str(tool),
                       "--container", str(container),
                       "--reference", str(ref),
                       "--dump-bin", str(dump),
                       "--ticks", str(t),
                       "--tile", "0",
                       "--clusters", "0",
                       "--json", report]
                mouse = os.environ.get("JUNGLE_ORACLE_MOUSE")
                if mouse:
                    cmd += ["--mouse", mouse]
                r = subprocess.run(cmd, capture_output=True, text=True)
                if r.returncode != 0:
                    print(f"FAIL {label}: compare_frames.py exited"
                          f" {r.returncode}", file=sys.stderr)
                    sys.stderr.write(r.stderr)
                    worst = 1
                    break
                with open(report) as fh:
                    stats = json.load(fh)
            finally:
                try:
                    os.unlink(report)
                except OSError:
                    pass
            c, m = stats.get("coverage"), stats.get("positional_match")
            if c is None or m is None:
                continue
            if match is None or m > match or (m == match and c > cov):
                cov, match, best_tick = c, m, t
        if worst == 1:
            continue
        if best_tick is not None and len(sweep) > 1:
            label = f"{label} [best tick {best_tick}]"
        pct = lambda v: "n/a" if v is None else f"{100.0 * v:.2f}%"  # noqa: E731
        print(f"  {label}: coverage {pct(cov)}, exact match {pct(match)}"
              f"  (floors {100 * min_cov:.1f}% / {100 * min_match:.1f}%)")
        # A reference with no painted pixels (or an engine frame with none)
        # leaves these None; that is a broken gate, not a pass.
        if cov is None or match is None:
            print(f"FAIL {label}: the reference frame has no painted pixels"
                  " -- is it the right capture?", file=sys.stderr)
            worst = 1
        elif cov < min_cov or match < min_match:
            print(f"FAIL {label}: below the floor (coverage >= {min_cov},"
                  f" match >= {min_match})", file=sys.stderr)
            worst = 1
    if worst:
        return 1
    print("oracle: menu frame within the pinned floors")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
