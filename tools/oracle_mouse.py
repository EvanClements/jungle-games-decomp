#!/usr/bin/env python3
"""Put the oracle's pointer at a known screen point, and click it.

The reference instance has no absolute mouse positioning: the REST API only
accepts *relative* motion, and the guest's driver clamps what a single event can
deliver (a -4000 sweep moves the cursor by a fraction of that). So the working
recipe, measured 2026-12-07, is:

  1. **pin** to the top-left corner with a long run of small negative events
     (200 x -25,-25 at 2 ms), which the driver clamps to the corner;
  2. **learn the scale** with two probe moves and read the cursor back -- the
     guest cursor moves ~2.0x the requested delta in this configuration
     (Windows 3.1 mouse sensitivity), and it is not exactly 2.0, so measure;
  3. **iterate**: read the cursor, move by (target - cursor)/scale, repeat until
     within a few pixels.

The cursor is found in the frame by its pure-white pixels (the Windows arrow,
73 of them in a 9x18 box) -- the game itself draws no white arrow, so this is a
reliable position read-out. That is also why `--capture` exists: a capture with
the pointer on a control is only meaningful if you know where it was.

    tools/oracle_mouse.py move 483 130 --capture /tmp/hover.png
    tools/oracle_mouse.py click 483 130 --capture /tmp/click.png
    tools/oracle_mouse.py probe 483 131 --blind --box 441,99,527,162

`probe` is the transient-state measurement: it pins away from the target,
waits for the box to settle, captures a baseline, then moves and samples raws
back-to-back, printing only the transitions. That is how the menu's hover was
shown to flash the SLINGSHOOTER sign orange for ~0.2 s (findings/oracle.md);
a capture taken later than that cannot see it.

Environment: ORACLE_PORT (default 8387), ORACLE_DIR (default
~/.cache/jungle-oracle) for the api token. Needs python3 only.

Exit codes: 0 reached, 1 could not place the cursor, 2 usage.
"""
import argparse
import json
import os
import struct
import sys
import time
import urllib.error
import urllib.request
from pathlib import Path

RAW_HEADER = struct.Struct("<IIIHB")
SCALE_DEFAULT = 2.0


class Oracle:
    def __init__(self, port, token_file):
        self.api = f"http://127.0.0.1:{port}/api/v1"
        self.token = Path(token_file).read_text().strip()

    def _request(self, method, path, body=None, accept="application/json"):
        data = json.dumps(body).encode() if body is not None else None
        req = urllib.request.Request(self.api + path, data=data, method=method)
        req.add_header("Authorization", "Bearer " + self.token)
        req.add_header("X-Client", "oracle-mouse")
        req.add_header("Accept", accept)
        if data:
            req.add_header("Content-Type", "application/json")
        # The engine admits one input replay at a time and answers 409 meanwhile.
        for _ in range(60):
            try:
                with urllib.request.urlopen(req, timeout=25) as r:
                    return r.read()
            except urllib.error.HTTPError as exc:
                if exc.code == 409:
                    time.sleep(0.25)
                    continue
                raise
        raise SystemExit("input replay never drained")

    def raw_frame(self):
        return self._request("GET", "/video/frame",
                             accept="application/octet-stream")

    def png(self, path):
        Path(path).write_bytes(self._request("GET", "/video/frame",
                                             accept="image/png"))

    def cursor(self):
        """Top-left of the white arrow, or (None, None) when it is not visible."""
        data = self.raw_frame()
        w, h, pitch, fmt, _pal = RAW_HEADER.unpack_from(data, 0)
        if fmt != 32:
            raise SystemExit(f"unexpected pixel format {fmt} (want 32)")
        body = data[RAW_HEADER.size:]
        best = None
        for y in range(h):
            row = body[y * pitch:]
            for x in range(0, w):
                p = x * 4
                if row[p] == 255 and row[p + 1] == 255 and row[p + 2] == 255:
                    if best is None:
                        best = (x, y)
                    else:
                        best = (min(best[0], x), min(best[1], y))
        return best if best else (None, None)

    def nudge(self, dx, dy, step=25, delay=12):
        events, left_x, left_y = [], dx, dy
        while abs(left_x) or abs(left_y):
            sx = max(-step, min(step, left_x))
            sy = max(-step, min(step, left_y))
            events.append({"type": "mouse_move", "x_rel": sx, "y_rel": sy,
                           "delay_ms": delay})
            left_x -= sx
            left_y -= sy
        if not events:
            events = [{"type": "mouse_move", "x_rel": 0, "y_rel": 0,
                       "delay_ms": delay}]
        self._request("POST", "/input/sequence", {"events": events})

    def click(self, button="left"):
        self._request("POST", "/input/sequence", {"events": [
            {"type": "mouse_button", "button": button, "pressed": True,
             "delay_ms": 20},
            {"type": "mouse_button", "button": button, "pressed": False,
             "delay_ms": 80}]})

    def press(self, down, button="left"):
        self._request("POST", "/input/sequence", {"events": [
            {"type": "mouse_button", "button": button, "pressed": down,
             "delay_ms": 10}]})

    def move_blind(self, x, y, scale=SCALE_DEFAULT):
        """Pin to the corner, then one scaled move -- for when the guest hides
        the cursor (it does after the game takes the pointer, so the arrow is no
        longer drawn and the position cannot be read back). Best effort: the
        scale was measured at ~2.0 on this configuration, and the pin is exact,
        so the error is a few pixels."""
        self._request("POST", "/input/sequence", {"events": [
            {"type": "mouse_move", "x_rel": -25, "y_rel": -25, "delay_ms": 2}
            for _ in range(200)]})
        time.sleep(0.5)
        self.nudge(int(round(x / scale)), int(round(y / scale)))
        time.sleep(0.4)

    def move_to(self, x, y, tol=4, verbose=False):
        # 1. pin to the corner
        self._request("POST", "/input/sequence", {"events": [
            {"type": "mouse_move", "x_rel": -25, "y_rel": -25, "delay_ms": 2}
            for _ in range(200)]})
        time.sleep(0.6)
        start = self.cursor()
        if start[0] is None:
            return None
        # 2. learn the scale from two orthogonal probes
        self.nudge(40, 0)
        time.sleep(0.35)
        after_x = self.cursor()
        self.nudge(0, 40)
        time.sleep(0.35)
        after_y = self.cursor()
        sx = (after_x[0] - start[0]) / 40.0 if None not in after_x else SCALE_DEFAULT
        sy = (after_y[1] - after_x[1]) / 40.0 if None not in after_y else SCALE_DEFAULT
        sx = sx if abs(sx) > 0.2 else SCALE_DEFAULT
        sy = sy if abs(sy) > 0.2 else SCALE_DEFAULT
        if verbose:
            print(f"  pinned at {start}, scale {sx:.2f},{sy:.2f}", file=sys.stderr)
        # 3. converge
        cur = after_y
        for step in range(8):
            if cur[0] is None:
                return None
            dx, dy = x - cur[0], y - cur[1]
            if abs(dx) <= tol and abs(dy) <= tol:
                return cur
            self.nudge(int(round(dx / sx)), int(round(dy / sy)))
            time.sleep(0.35)
            cur = self.cursor()
            if verbose:
                print(f"  step {step}: {cur}", file=sys.stderr)
        return cur


def burst(oracle, x, y, box, seconds, blind, scale, save_dir):
    """Does the guest paint something in `box` right after the pointer arrives?

    This is the measurement the menu's hover needed (findings/oracle.md): pin
    away from the target, capture a baseline, then make the move and capture
    raws back-to-back from *this* process -- the flash lasts ~0.2 s, so a gap
    between the move and the first capture hides it. Prints only transitions
    and returns the list of (t, diff) samples. """
    oracle._request("POST", "/input/sequence", {"events": [
        {"type": "mouse_move", "x_rel": -25, "y_rel": -25, "delay_ms": 2}
        for _ in range(200)]})
    # The menu keeps animating after it appears (the idle chain and the
    # warthog), so a baseline taken at an arbitrary moment is not "unhovered
    # and settled". Wait for two consecutive frames to agree inside the box.
    time.sleep(1.0)
    base = oracle.raw_frame()
    for _ in range(30):
        time.sleep(0.25)
        nxt = oracle.raw_frame()
        if box_diff(base, nxt, box) == 0:
            base = nxt
            break
        base = nxt
    else:
        print("warning: the box never settled; the baseline may be mid-animation")
    if blind:
        oracle.nudge(int(round(x / scale)), int(round(y / scale)))
    else:
        oracle.move_to(x, y)
    t0 = time.time()
    samples = []
    prev = None
    while time.time() - t0 < seconds:
        d = oracle.raw_frame()
        n = box_diff(base, d, box)
        samples.append((time.time() - t0, n))
        if n != prev:
            print(f"  +{samples[-1][0]:5.2f}s  changed-in-box {n}")
            prev = n
        if save_dir and n:
            Path(save_dir).mkdir(parents=True, exist_ok=True)
            (Path(save_dir) /
             f"box_{samples[-1][0]:.2f}_{n}.raw").write_bytes(d)
    hits = [t for t, n in samples if n > 50]
    if hits:
        print(f"burst: {len(hits)}/{len(samples)} samples differ, "
              f"+{hits[0]:.2f}s .. +{hits[-1]:.2f}s")
    else:
        print("no burst: nothing in the box changed")
    return samples


def box_diff(a, b, box):
    """Differing pixels inside (left,top,right,bottom), cursor pixels masked.

    The guest's arrow is pure white, so a pure-white pixel on either side is
    the cursor and is not counted (the same convention as compare_frames.py).
    """
    wa, ha, pa, _fa, _xa, ba = unpack(a)
    _wb, _hb, pb, _fb, _xb, bb = unpack(b)
    if (wa, ha) != (_wb, _hb):
        return -1
    n = 0
    for y in range(box[1], min(box[3], ha)):
        for x in range(box[0], min(box[2], wa)):
            i = y * pa + x * 4
            if ba[i:i + 3] == b"\xff\xff\xff" or bb[i:i + 3] == b"\xff\xff\xff":
                continue
            if ba[i:i + 3] != bb[i:i + 3]:
                n += 1
    return n


def unpack(data):
    w, h, pitch, fmt, pal = RAW_HEADER.unpack_from(data, 0)
    return w, h, pitch, fmt, pal, data[RAW_HEADER.size:]


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("command", choices=("move", "click", "press", "probe"))
    ap.add_argument("x", type=int)
    ap.add_argument("y", type=int)
    ap.add_argument("--capture", metavar="FILE", help="save a PNG afterwards")
    ap.add_argument("--capture-held", metavar="FILE",
                    help="press, capture, release (so the held state is on "
                         "record); the button is released again before exit")
    ap.add_argument("--port", type=int,
                    default=int(os.environ.get("ORACLE_PORT", "8387")))
    ap.add_argument("--token", default=str(Path(os.environ.get(
        "ORACLE_DIR", Path.home() / ".cache" / "jungle-oracle")) / "api_token"))
    ap.add_argument("--verbose", action="store_true")
    ap.add_argument("--blind", action="store_true",
                    help="position without reading the cursor back (it is hidden "
                         "once the game owns the pointer): pin + one scaled move")
    ap.add_argument("--scale", type=float, default=SCALE_DEFAULT,
                    help="guest cursor scale for --blind (default 2.0)")
    ap.add_argument("--box", metavar="L,T,R,B",
                    help="probe: the rect to watch (default the menu's sign)")
    ap.add_argument("--seconds", type=float, default=1.5,
                    help="probe: how long to sample after the move")
    ap.add_argument("--save", metavar="DIR",
                    help="probe: write the frames whose box changed as raws")
    a = ap.parse_args()

    oracle = Oracle(a.port, a.token)
    if a.command == "probe":
        box = tuple(int(v) for v in (a.box or "441,99,527,162").split(","))
        if len(box) != 4:
            print("error: --box wants L,T,R,B", file=sys.stderr)
            return 2
        burst(oracle, a.x, a.y, box, a.seconds, a.blind, a.scale, a.save)
        return 0
    if a.blind:
        oracle.move_blind(a.x, a.y, a.scale)
        print(f"moved blind to ~{a.x},{a.y}")
        if a.command == "press" or a.capture_held:
            oracle.press(True)
            time.sleep(0.5)
            if a.capture_held:
                oracle.png(a.capture_held)
                print(f"captured (held) {a.capture_held}")
            time.sleep(0.2)
            oracle.press(False)
            time.sleep(0.6)
        if a.command == "click":
            oracle.click()
            time.sleep(1.2)
            print("clicked")
        if a.capture:
            oracle.png(a.capture)
            print(f"captured {a.capture}")
        return 0
    pos = oracle.move_to(a.x, a.y, verbose=a.verbose)
    if pos is None or pos[0] is None:
        print("error: the cursor is not visible; is the guest at the desktop "
              "with the game running?", file=sys.stderr)
        return 1
    print(f"cursor at {pos} (wanted {a.x},{a.y})")
    if a.command == "press" or a.capture_held:
        oracle.press(True)
        time.sleep(0.5)
        if a.capture_held:
            oracle.png(a.capture_held)
            print(f"captured (held) {a.capture_held}")
        time.sleep(0.2)
        oracle.press(False)
        time.sleep(0.6)
    if a.command == "click":
        oracle.click()
        time.sleep(1.2)
        print("clicked")
    if a.capture:
        oracle.png(a.capture)
        print(f"captured {a.capture}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
