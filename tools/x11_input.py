#!/usr/bin/env python3
"""Drive a GUI program on a private X display: pointer, clicks, keys, focus.

Why this exists: the debugger-capable engine (dosbox-y, see findings/debugger.md)
has no REST input route, and this host has no `xdotool`. XTest is part of every
X server, so ctypes against libX11 + libXtst is enough -- and it gives what the
dosbox-automation REST API cannot: *absolute* pointer positioning (one event
instead of the oracle_mouse.py corner-pin + scale-learning dance).

Typical use, on an Xvfb display running dosbox-y:

    tools/x11_input.py --display :99 focus                 # focus the emulator
    tools/x11_input.py --display :99 click 600 230         # the BUG DROP sign
    tools/x11_input.py --display :99 key ctrl+F5           # guest screenshot
    tools/x11_input.py --display :99 move 10 10 click

`key` takes keysyms, optionally chained with '+' for modifiers
(`ctrl+F5`, `alt+F12`, `shift+tab`), and any number of them:

    tools/x11_input.py --display :99 key ctrl+F5 Down Escape

    # once the emulator has CAPTURED the pointer, SDL reads XTest moves as
    # relative deltas and warps the cursor back to the window centre, so
    # absolute screen coordinates stop meaning anything. Pin, then move by a
    # guest-space delta from the pinned corner:
    tools/x11_input.py --display :99 pin 320 240
    tools/x11_input.py --display :99 guest 600 230 click

Coordinates are screen pixels on that display. `focus` raises the first window
whose name matches `--match` (default "DOSBox") and gives it the input focus;
without a window manager nothing else does that.

Exit codes: 0 success, 1 no window to focus, 2 usage, 3 X library missing.
"""
import argparse
import ctypes
import ctypes.util
import sys
import time

KEYSYM_PREFIX = {"ctrl": "Control_L", "alt": "Alt_L", "shift": "Shift_L"}


class X11:
    def __init__(self, display):
        self.x11 = ctypes.CDLL(ctypes.util.find_library("X11"))
        self.xtst = ctypes.CDLL(ctypes.util.find_library("Xtst"))
        self.x11.XOpenDisplay.restype = ctypes.c_void_p
        self.dpy = self.x11.XOpenDisplay(display.encode() if display else None)
        if not self.dpy:
            raise RuntimeError(f"cannot open display {display!r}")
        self.x11.XStringToKeysym.restype = ctypes.c_ulong
        self.x11.XKeysymToKeycode.restype = ctypes.c_ubyte
        self.x11.XKeysymToKeycode.argtypes = [ctypes.c_void_p, ctypes.c_ulong]
        self.x11.XStringToKeysym.argtypes = [ctypes.c_char_p]
        self.x11.XFlush.argtypes = [ctypes.c_void_p]
        self.x11.XSync.argtypes = [ctypes.c_void_p, ctypes.c_int]
        # The prototypes below must exist BEFORE the calls: a default `int`
        # return truncates a 64-bit Window and the next X call segfaults.
        self.x11.XDefaultRootWindow.restype = ctypes.c_ulong
        self.x11.XDefaultRootWindow.argtypes = [ctypes.c_void_p]
        self.x11.XQueryTree.restype = ctypes.c_int
        self.x11.XFetchName.restype = ctypes.c_int
        self.x11.XRaiseWindow.restype = ctypes.c_int
        self.x11.XSetInputFocus.restype = ctypes.c_int
        self.root = self.x11.XDefaultRootWindow(self.dpy)
        self.xtst.XTestFakeMotionEvent.argtypes = [
            ctypes.c_void_p, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_ulong]
        self.xtst.XTestFakeButtonEvent.argtypes = [
            ctypes.c_void_p, ctypes.c_uint, ctypes.c_int, ctypes.c_ulong]
        self.xtst.XTestFakeKeyEvent.argtypes = [
            ctypes.c_void_p, ctypes.c_uint, ctypes.c_int, ctypes.c_ulong]

    def flush(self):
        self.x11.XSync(self.dpy, 0)

    # --- pointer ---------------------------------------------------------
    def move(self, x, y):
        self.xtst.XTestFakeMotionEvent(self.dpy, -1, int(x), int(y), 0)
        self.flush()

    def click(self, x=None, y=None, button=1):
        if x is not None:
            self.move(x, y)
            time.sleep(0.05)
        self.xtst.XTestFakeButtonEvent(self.dpy, button, 1, 0)
        self.flush()
        time.sleep(0.03)
        self.xtst.XTestFakeButtonEvent(self.dpy, button, 0, 0)
        self.flush()

    # --- pointer inside an SDL relative-mode window ---------------------
    def pin(self, cx, cy, step=300, times=40):
        """Drive the *guest* pointer into its top-left corner.

        In SDL relative mode the cursor is warped back to the window centre
        after every event, so each move to (cx-step, cy-step) is delivered as
        the same large negative delta and the guest clamps at (0,0).
        """
        for _ in range(times):
            self.move(cx - step, cy - step)
            time.sleep(0.02)
        self.move(cx, cy)

    def guest(self, cx, cy, gx, gy, scale_y):
        """Move the captured pointer by a guest-space delta from the corner.

        `cx,cy` is the window centre, `scale_y` the window/guest height ratio
        (e.g. 400/480 when a 640x480 guest is shown in a 640x400 window).
        """
        self.move(cx + int(gx), cy + int(gy * scale_y))

    # --- keyboard --------------------------------------------------------
    def _code(self, name):
        sym = self.x11.XStringToKeysym(name.encode())
        if not sym:
            raise RuntimeError(f"unknown keysym {name!r}")
        return self.x11.XKeysymToKeycode(self.dpy, sym)

    def key(self, spec):
        """One key chord: 'ctrl+F5' presses Control_L, F5, releases both."""
        parts = spec.split("+")
        mods = [KEYSYM_PREFIX.get(p.lower(), p) for p in parts[:-1]]
        key = parts[-1]
        codes = [self._code(m) for m in mods] + [self._code(key)]
        if 0 in codes:
            raise RuntimeError(f"unmapped key in {spec!r}")
        for c in codes:
            self.xtst.XTestFakeKeyEvent(self.dpy, c, 1, 0)
            self.flush()
        for c in reversed(codes):
            self.xtst.XTestFakeKeyEvent(self.dpy, c, 0, 0)
            self.flush()

    # --- focus -----------------------------------------------------------
    def windows(self, win=None, depth=0, out=None):
        """Collect (window, name) for the tree under `win` (recursive)."""
        out = [] if out is None else out
        root_ret = ctypes.c_ulong()
        parent = ctypes.c_ulong()
        children = ctypes.POINTER(ctypes.c_ulong)()
        n = ctypes.c_uint()
        self.x11.XQueryTree.argtypes = [ctypes.c_void_p, ctypes.c_ulong,
                                        ctypes.POINTER(ctypes.c_ulong),
                                        ctypes.POINTER(ctypes.c_ulong),
                                        ctypes.POINTER(ctypes.POINTER(ctypes.c_ulong)),
                                        ctypes.POINTER(ctypes.c_uint)]
        if not self.x11.XQueryTree(self.dpy, self.root if win is None else win,
                                   ctypes.byref(root_ret), ctypes.byref(parent),
                                   ctypes.byref(children), ctypes.byref(n)):
            return out
        for i in range(n.value):
            w = children[i]
            out.append((w, self.name_of(w)))
            if depth < 3:
                self.windows(w, depth + 1, out)
        return out

    def name_of(self, win):
        name = ctypes.c_char_p()
        self.x11.XFetchName.argtypes = [ctypes.c_void_p, ctypes.c_ulong,
                                        ctypes.POINTER(ctypes.c_char_p)]
        if self.x11.XFetchName(self.dpy, win, ctypes.byref(name)) and name.value:
            return name.value.decode("utf-8", "replace")
        return ""

    def focus(self, match):
        cands = [(w, n) for w, n in self.windows() if match.lower() in n.lower()]
        if not cands:
            return None
        win, name = cands[0]
        self.x11.XRaiseWindow.argtypes = [ctypes.c_void_p, ctypes.c_ulong]
        self.x11.XRaiseWindow(self.dpy, win)
        self.x11.XSetInputFocus.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_int, ctypes.c_ulong]
        self.x11.XSetInputFocus(self.dpy, win, 1, 0)   # RevertToPointerRoot
        self.x11.XFlush(self.dpy)
        return name


def main(argv=None):
    ap = argparse.ArgumentParser(
        description=__doc__.split("\n\n")[0],
        formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--display", default=":99")
    ap.add_argument("--match", default="DOSBox", help="window-name substring for focus")
    ap.add_argument("--centre", default="320,240",
                    help="window centre in screen pixels (default 320,240)")
    ap.add_argument("--scale-y", type=float, default=400 / 480,
                    help="window/guest height ratio (default 400/480)")
    ap.add_argument("actions", nargs="+",
                    help="focus | move X Y | pin CX CY | guest GX GY | "
                         "click [X Y] | key CHORD [...]")
    args = ap.parse_args(argv)

    try:
        x = X11(args.display)
    except (OSError, RuntimeError) as e:
        print(f"error: {e}", file=sys.stderr)
        return 3

    i = 0
    while i < len(args.actions):
        a = args.actions[i]
        if a == "focus":
            name = x.focus(args.match)
            if name is None:
                print(f"error: no window matching {args.match!r}", file=sys.stderr)
                return 1
            print(f"focused {name!r}")
            i += 1
        elif a == "move":
            x.move(int(args.actions[i + 1]), int(args.actions[i + 2]))
            i += 3
        elif a == "click":
            if i + 2 < len(args.actions) and args.actions[i + 1].isdigit():
                x.click(int(args.actions[i + 1]), int(args.actions[i + 2]))
                i += 3
            else:
                x.click()
                i += 1
        elif a == "pin":
            x.pin(int(args.actions[i + 1]), int(args.actions[i + 2]))
            i += 3
        elif a == "guest":
            gx, gy = int(args.actions[i + 1]), int(args.actions[i + 2])
            cx, cy = (int(v) for v in args.centre.split(","))
            i += 3
            x.guest(cx, cy, gx, gy, args.scale_y)
            if i < len(args.actions) and args.actions[i] == "click":
                x.click()                      # click at the new position
                i += 1
        elif a == "key":
            i += 1
            while i < len(args.actions) and args.actions[i] not in ("focus", "move", "click", "key"):
                x.key(args.actions[i])
                i += 1
        else:
            print(f"error: unknown action {a!r}", file=sys.stderr)
            return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
