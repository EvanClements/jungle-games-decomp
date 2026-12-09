#!/usr/bin/env python3
"""Drive DOSBox-X's built-in debugger from the host (dosbox-y control protocol).

Why this exists: the calibrated oracle (`tools/oracle.sh`, dosbox-automation
0.85.1) has no debugger -- no breakpoints, no stepping, and its REST/Lua memory
paths cannot reach above 1 MB, where the sprite heap lives. That left every
"why did this code path fail?" question to static analysis. `salva/dosbox-y`
is a DOSBox-X fork whose debugger is exposed over a small line protocol, and
this tool is the host side of it. See findings/debugger.md for the build recipe
and the measured status.

The engine is the TCP **client**: at debugger init it dials the port named by
`[dosbox] mcp_server` and reconnects if the connection drops. So this script
listens, the emulator connects, and the commands go down the same socket:

    REQ <id> PING | BREAK | EXEC <debugger command>
    BEGIN <id> OK|ERR / <output lines> / END <id>          (events: BEGIN event)

Usage:

  # start the listener first, then the emulator
  tools/dbxy_debug.py --port 58991 -- PING BREAK "EXEC CPU" "EXEC BPLIST" "EXEC RUN"

  # a scripted session (one command per line, '#' comments)
  tools/dbxy_debug.py --port 58991 --script /tmp/probe.txt

  # decode a command's help from the build's own debugger
  tools/dbxy_debug.py --port 58991 -- BREAK "EXEC HELP" "EXEC RUN"

  # an interactive session: commands are lines written to a FIFO, answers are
  # appended to a log (this is how a breakpoint hunt is driven while the guest
  # runs: echo 'EXEC CPU' > /tmp/dbg.fifo)
  tools/dbxy_debug.py --port 58991 --fifo /tmp/dbg.fifo --log /tmp/dbg.log

Gotchas that cost time, recorded so they do not again:

  * Without SDL2_net the control server is compiled to a stub and the port
    never opens, silently. The configure line must find it.
  * The DOSBox-X debugger refuses to initialise unless stdout is a terminal:
    "Debugger is not available unless you start DOSBox-X from a terminal".
    Start the emulator under a pty (`script -q -c "./dosbox-x ..." log`).
  * `EXEC` only works while the CPU is stopped, so a session starts with BREAK
    and ends with RUN; a bare PING works any time.

Exit codes: 0 all commands accepted, 1 a command returned ERR, 2 usage/socket.
"""
import argparse
import itertools
import os
import socket
import sys
import time


class DosboxYX:
    def __init__(self, conn, verbose=False):
        self.conn = conn
        self.conn.settimeout(120)
        self.buf = b""
        self.ids = itertools.count(1)
        self.verbose = verbose

    def _line(self):
        while b"\n" not in self.buf:
            chunk = self.conn.recv(65536)
            if not chunk:
                raise RuntimeError("connection closed by the emulator")
            self.buf += chunk
        line, self.buf = self.buf.split(b"\n", 1)
        return line.decode("utf-8", "replace").rstrip("\r")

    def req(self, command):
        rid = str(next(self.ids))
        self.conn.sendall(f"REQ {rid} {command}\n".encode())
        while True:                       # skip unsolicited break events
            head = self._line()
            if head.startswith("BEGIN event"):
                if self.verbose:
                    print(f"-- {head}")
                while not self._line().startswith("END event"):
                    pass
                continue
            break
        parts = head.split()
        if len(parts) < 3 or parts[0] != "BEGIN":
            raise RuntimeError(f"malformed frame: {head!r}")
        ok = parts[2] == "OK"
        out = []
        while True:
            line = self._line()
            if line.startswith("END "):
                break
            out.append(line)
        return ok, out


def listen(port, timeout=300.0):
    srv = socket.socket()
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("127.0.0.1", port))
    srv.listen(1)
    srv.settimeout(timeout)
    print(f"[dbxy] listening on 127.0.0.1:{port}", file=sys.stderr, flush=True)
    conn, addr = srv.accept()
    print(f"[dbxy] emulator connected from {addr[0]}:{addr[1]}",
          file=sys.stderr, flush=True)
    srv.close()
    return conn


def serve_fifo(args):
    """Interactive mode: one request per FIFO line, answers to --log."""
    if os.path.exists(args.fifo):
        os.unlink(args.fifo)
    os.mkfifo(args.fifo, 0o600)
    log = open(args.log, "a", buffering=1) if args.log else sys.stdout

    def emit(s):
        print(s, file=log, flush=True)

    emit(f"[dbxy] fifo {args.fifo}")
    try:
        x = DosboxYX(listen(args.port), True)
    except OSError as e:
        emit(f"[dbxy] error: {e}")
        return 2
    emit("[dbxy] connected")
    while True:
        # Each open blocks until a writer appears; reopen after every batch so
        # `echo cmd > fifo` works repeatedly.
        with open(args.fifo, "r") as fifo:
            for raw in fifo:
                cmd = raw.strip()
                if not cmd or cmd.startswith("#"):
                    continue
                if cmd.startswith("sleep "):
                    time.sleep(float(cmd.split()[1]) / 1000.0)
                    emit(f"-- slept {cmd.split()[1]} ms")
                    continue
                try:
                    ok, out = x.req(cmd)
                except Exception as e:                 # noqa: BLE001 - report, keep serving
                    emit(f"== {cmd} -> EXC {e}")
                    return 1
                emit(f"== {cmd} -> {'OK' if ok else 'ERR'}")
                for line in out:
                    emit("   " + line)


def main(argv=None):
    ap = argparse.ArgumentParser(
        description=__doc__.split("\n\n")[0],
        formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", type=int, default=58991,
                    help="must match [dosbox] mcp_server (default 58991)")
    ap.add_argument("--script",
                    help="file with one debugger command per line ('#' comments)")
    ap.add_argument("--verbose", action="store_true", help="log unsolicited events")
    ap.add_argument("--fifo",
                    help="serve commands from this FIFO instead of the argument "
                         "list (create it here; one command per line)")
    ap.add_argument("--log",
                    help="with --fifo, append every request/answer to this file")
    ap.add_argument("commands", nargs="*",
                    help="PING, BREAK, EXEC <debugger command>, RUN")
    args = ap.parse_args(argv)

    if args.fifo:
        return serve_fifo(args)

    cmds = list(args.commands)
    if args.script:
        with open(args.script) as f:
            for line in f:
                line = line.split("#", 1)[0].strip()
                if line:
                    cmds.append(line)
    if not cmds:
        ap.error("give at least one command (or --script)")

    try:
        x = DosboxYX(listen(args.port), args.verbose)
    except OSError as e:
        print(f"[dbxy] error: {e}", file=sys.stderr)
        return 2

    rc = 0
    for c in cmds:
        ok, out = x.req(c)
        print(f"== {c} -> {'OK' if ok else 'ERR'}")
        for line in out:
            print("   " + line)
        if not ok:
            rc = 1
    return rc


if __name__ == "__main__":
    sys.exit(main())
