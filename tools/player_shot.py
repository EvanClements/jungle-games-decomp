#!/usr/bin/env python3
"""Screenshot the real SDL player headlessly (Xvfb) as a palette-index frame.

`jg_dump_frame` renders the engine with no window; the player
(`build/jungle <scene>`, engine/src/main.c) presents the same frame through
SDL3. This tool runs *that* binary on a private Xvfb display sized exactly
640x480, grabs the window with ImageMagick's `import`, and inverts the RGB back
to palette indices, so the result is the same W*H byte layout
`jg_scene_render` writes and can be fed straight to
`tools/compare_frames.py --engine-frame`.

It exists because the two halves of the port have to agree: the headless
renderer is what the oracle gate measures, but the shipped path is the player
(SDL window, texture, palette LUT, audio pump, scene switches). A broken
present/palette shows up here and nowhere else.

The palette model: `jg_palette_build` maps index i to the container palette
entry i-10 verbatim (8-bit), and indices 0..9 to transparent black. The
original's VGA DAC truncates to 6 bits and the guest capture expands with
`expand6`, so *player frames* must be inverted with the raw palette while
*device captures* are inverted by compare_frames.py's model. This tool does the
player side.

Usage:

  tools/player_shot.py --scene JUNGMAIN.BIN --ms 1500 --out /tmp/player.png
  tools/compare_frames.py --container JUNGMAIN.BIN \\
      --reference REF.raw.bin --engine-frame /tmp/player.raw

  # compare the player against the headless renderer (best tick in a window)
  tools/player_shot.py --scene JUNGMAIN.BIN --compare

Exit codes: 0 ok, 1 error, 2 usage, 77 the environment cannot run it (no
Xvfb / no `import` / no player binary / no scene).
"""
import argparse
import os
import shutil
import signal
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import parse7l  # noqa: E402

SKIP = 77
W, H = 640, 480


def free_display(start=90, end=140):
    for n in range(start, end):
        if not Path(f"/tmp/.X11-unix/X{n}").exists():
            return n
    raise RuntimeError("no free X display number")


def palette_map(container):
    """RGB tuple -> palette index, exactly as jg_palette_build writes it."""
    d = Path(container).read_bytes()
    _, slots = parse7l.parse_header(d)
    pal = parse7l.parse_palette(d, slots)
    rgb2idx = {}
    for i, rgb in enumerate(pal):
        rgb2idx.setdefault(tuple(rgb), i + 10)
    if not rgb2idx:
        raise RuntimeError(f"{container}: empty palette")
    return rgb2idx


def shot(scene, out_png, ms, assets=None):
    player = ROOT / "build" / "jungle"
    for tool in ("Xvfb", "import"):
        if not shutil.which(tool):
            print(f"player_shot: {tool} not installed", file=sys.stderr)
            return SKIP
    if not player.is_file():
        print(f"player_shot: {player} missing (build with SDL3)", file=sys.stderr)
        return SKIP
    if not Path(scene).is_file():
        print(f"player_shot: no such scene: {scene}", file=sys.stderr)
        return SKIP

    num = free_display()
    disp = f":{num}"
    xvfb = subprocess.Popen(
        ["Xvfb", disp, "-screen", "0", f"{W}x{H}x24", "-dpi", "96",
         "-nolisten", "tcp", "-ac"],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    sock = Path(f"/tmp/.X11-unix/X{num}")
    for _ in range(100):
        if sock.exists():
            break
        if xvfb.poll() is not None:
            print("player_shot: Xvfb exited", file=sys.stderr)
            return SKIP
        time.sleep(0.05)
    else:
        xvfb.kill()
        print("player_shot: Xvfb did not come up", file=sys.stderr)
        return SKIP

    env = dict(os.environ, DISPLAY=disp, SDL_VIDEODRIVER="x11",
               SDL_AUDIODRIVER="dummy")
    if assets:
        env["JUNGLE_ASSETS"] = str(assets)
    player_log = out_png.with_suffix(".player.log")
    try:
        with open(player_log, "wb") as log:
            proc = subprocess.Popen([str(player), str(scene)], env=env,
                                    stdout=log, stderr=subprocess.STDOUT)
            time.sleep(ms / 1000.0)
            alive = proc.poll() is None
            rc = subprocess.run(["import", "-display", disp, "-window", "root",
                                 str(out_png)], timeout=60).returncode
            proc.send_signal(signal.SIGTERM)
            try:
                proc.wait(timeout=10)
            except subprocess.TimeoutExpired:
                proc.kill()
    finally:
        xvfb.send_signal(signal.SIGTERM)
        try:
            xvfb.wait(timeout=10)
        except subprocess.TimeoutExpired:
            xvfb.kill()
    if rc != 0:
        print(f"player_shot: import failed (rc {rc})", file=sys.stderr)
        return 1
    if not alive:
        print(f"player_shot: the player exited before the grab "
              f"({player_log})", file=sys.stderr)
        return 1
    return 0


def to_indices(png, out_raw, container):
    try:
        from PIL import Image
    except ImportError:
        print("player_shot: Pillow is required to invert the screenshot",
              file=sys.stderr)
        return SKIP
    rgb2idx = palette_map(container)
    im = Image.open(png).convert("RGB")
    if im.size != (W, H):
        print(f"player_shot: screenshot is {im.size[0]}x{im.size[1]}, expected"
              f" {W}x{H} (the window must not be scaled)", file=sys.stderr)
        return 1
    data = im.tobytes()
    out = bytearray(W * H)
    missing = {}
    for i in range(W * H):
        key = (data[3 * i], data[3 * i + 1], data[3 * i + 2])
        idx = rgb2idx.get(key)
        if idx is None:
            if key != (0, 0, 0):
                missing[key] = missing.get(key, 0) + 1
            idx = 0
        out[i] = idx
    if missing:
        worst = sorted(missing.items(), key=lambda kv: -kv[1])[:5]
        print(f"player_shot: {len(missing)} screenshot colours are not in the"
              f" container palette: {worst}", file=sys.stderr)
        return 1
    Path(out_raw).write_bytes(bytes(out))
    return 0


def compare_to_dump(raw, container, dump_bin, centre, half):
    """Best exact match against jg_dump_frame over [centre-half, centre+half]."""
    import tempfile
    frame = Path(raw).read_bytes()
    if len(frame) != W * H:
        raise RuntimeError(f"{raw}: {len(frame)} bytes, expected {W*H}")
    best = (-1, 0)
    with tempfile.TemporaryDirectory() as td:
        out = Path(td) / "eng.raw"
        for t in range(max(0, centre - half), centre + half + 1, 2):
            subprocess.run([dump_bin, container, "--ticks", str(t),
                            "--out", str(out)], check=True,
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            eng = out.read_bytes()
            same = sum(1 for a, b in zip(eng, frame) if a == b)
            if same > best[0]:
                best = (same, t)
    total = W * H
    print(f"  best exact match {best[0]}/{total} = {100.0*best[0]/total:.2f} %"
          f" at tick {best[1]}")
    return best[0] / total


def main():
    ap = argparse.ArgumentParser(
        description=__doc__.split("\n\n")[0],
        formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--scene", required=True,
                    help="7L container to play (path, or a name under --data)")
    ap.add_argument("--data", default=os.environ.get("JUNGLE_DATA"),
                    help="directory the scene name is resolved under "
                         "(default: $JUNGLE_DATA)")
    ap.add_argument("--out", help="screenshot PNG (default: <scene>.png)")
    ap.add_argument("--raw", help="palette-index frame (default: <out>.raw)")
    ap.add_argument("--ms", type=int, default=1500,
                    help="how long to let the player run before the grab")
    ap.add_argument("--assets", help="JUNGLE_ASSETS directory for the player")
    ap.add_argument("--compare", action="store_true",
                    help="also diff the frame against jg_dump_frame over a "
                         "tick window (and print the best match)")
    ap.add_argument("--window-ms", type=int, default=500,
                    help="+- window searched by --compare (default 500 ms)")
    ap.add_argument("--tick-ms", type=int, default=16)
    args = ap.parse_args()

    scene = Path(args.scene)
    if not scene.is_file() and args.data:
        scene = Path(args.data) / args.scene
    if not scene.is_file():
        print(f"player_shot: no such scene: {args.scene}", file=sys.stderr)
        return SKIP
    # Default next to the caller, not next to the (read-only-ish) game data.
    out_png = Path(args.out) if args.out else Path.cwd() / (scene.stem + ".png")
    out_raw = Path(args.raw) if args.raw else out_png.with_suffix(".raw")

    rc = shot(scene, out_png, args.ms, args.assets)
    if rc:
        return rc
    rc = to_indices(out_png, out_raw, scene)
    if rc:
        return rc
    print(f"player: {out_png} -> {out_raw} ({W}x{H} indices)")
    if args.compare:
        dump = ROOT / "build" / "jg_dump_frame"
        if not dump.is_file():
            print("player_shot: jg_dump_frame missing", file=sys.stderr)
            return SKIP
        # The player's tick count is wall-clock, so search a window around the
        # expected one (the SDL window and the grab add a little latency).
        half = max(1, args.window_ms // args.tick_ms)
        centre = args.ms // args.tick_ms + half // 2
        frac = compare_to_dump(out_raw, scene, str(dump), centre, half)
        print(f"  (searched ticks {max(0, centre-half)}..{centre+half},"
              f" {args.tick_ms} ms each, around the {args.ms} ms grab)")
        return 0 if frac >= 0.95 else 1
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except BrokenPipeError:
        sys.exit(1)
