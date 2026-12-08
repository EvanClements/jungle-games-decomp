# The debugger instrument: DOSBox-X with a scriptable built-in debugger (2026-12-08)

The calibrated oracle (`tools/oracle.sh`, dosbox-automation 0.85.1) has no
debugger: no breakpoints, no stepping, and neither its REST memory route nor its
Lua sandbox can reach above 1 MB, where `RESLOADRESOURCE` keeps the sprite heap.
Every "why did this code path fail?" question therefore had to be answered by
static analysis plus a content patch — see `findings/create_gate.md` and
`findings/residency.md` for what that cost.

`salva/dosbox-y` is an experimental DOSBox-X fork (`5c3d2a0`, 2026-11-10) whose
stated focus is debugger integration, Lua automation, MCP support and state
persistence. **It builds and runs this project's guest, and its debugger is
drivable from the host.** That is the missing instrument; this note is the
recipe and the measured status.

## 1. Build (4 minutes on 20 cores)

```sh
git clone --depth 1 https://github.com/salva/dosbox-y /tmp/dosbox-y
cd /tmp/dosbox-y && ./autogen.sh

# SDL2_net is NOT optional: without it src/debug/debug_mcp.cpp compiles to a
# stub and the control port never opens, silently. Build it into a prefix:
#   cmake -S SDL_net-2.2.0 -B build -DCMAKE_INSTALL_PREFIX=/tmp/sdl2net && ...
CPPFLAGS="-I/tmp/sdl2net/include" LDFLAGS="-L/tmp/sdl2net/lib" \
PKG_CONFIG_PATH=/tmp/sdl2net/lib/pkgconfig \
  ./configure --enable-debug=heavy --enable-sdl2 --enable-debug-lua \
              --disable-avcodec --prefix=/tmp/dosbox-y/inst
make -j20
```

`config.h` must end up with `C_DEBUG`, `C_HEAVY_DEBUG`, `C_DEBUG_LUA`,
`C_SDL2` and `C_SDL2_NET`. The binary needs `LD_LIBRARY_PATH=/tmp/sdl2net/lib`.

**The debugger needs a terminal.** Started with stdout redirected it refuses:
`Debugger is not available unless you start DOSBox-X from a terminal`. Run it
under a pty:

```sh
script -q -c "DISPLAY=:99 ./dosbox-x -conf /tmp/dbxy.conf -noconfig -fastlaunch" tty.log
```

## 2. Guest configuration

`oracle.conf`'s shape works as-is — `machine = svga_et4000`, `memsize = 16`,
`mount C <the oracle's C:>`, `win c:\jungle\jungle.exe` — plus one key:

```ini
[dosbox]
mcp_server = 58991
```

Windows 3.1 boots off the same installed `svga256.drv` (mode 0x2E), the title
screen comes up and the menu follows on the usual ~110-150 s timeline. So the
image, the driver and the game are compatible with a DOSBox-X core.

## 3. Driving it: the engine is the TCP *client*

At debugger init the engine dials `127.0.0.1:<mcp_server>` and reconnects if the
connection drops, so the host listens and the emulator connects. Protocol
(`src/debug/debug_mcp.cpp`), line-oriented:

```
REQ <id> PING | BREAK | EXEC <debugger command>
BEGIN <id> OK|ERR
<zero or more output lines>
END <id>
```

Events arrive unsolicited as `BEGIN event ... END event`. `tools/dbxy_debug.py`
is the host side; measured session against this build:

| request | result |
|---|---|
| `PING` | `PONG` |
| `BREAK` | enters the debugger |
| `EXEC CPU` | full register dump (`cr0`, `eflags`, GDT/IDT/TR/LDT) |
| `EXEC BPLIST` | the breakpoint list |
| `EXEC HELP` | the build's whole command set |
| `EXEC RUN` | resumes (`OK`) |

`EXEC` only works while the CPU is stopped, so a session is `PING BREAK
"EXEC ..." ... "EXEC RUN"`. The command set includes `BP`/`BPM`/`BPINT`/`BPDEL`/
`BPLIST`, `MEM`/`MEMREAD`/`MEMDUMPBIN`, `PAGING`, `CPU`, `VGA <cmd>`, `VRD`,
`STATEREAD`/`STATEWRITE`, `LUA`/`LUAFILE` and `RUN`/`STEPIN`/`RUNANY`.

## 4. What is settled, and what is not

* **Settled:** the instrument runs this guest, and breakpoints/stops/registers/
  memory are reachable from the host with `tools/dbxy_debug.py`.
* **Not settled: pixel compatibility.** An X11 capture is not comparable: the
  emulator opens a 640x400 window inside the 640x480 root (40 black rows) even
  with `[sdl] aspect=false` and `[render] aspect=false, doublescan=false,
  scaler=none`, so X11 loses rows. The *palette*, however, matches exactly —
  dominant colours agree to +-1 (`#926d38` vs `#926d39`, `#6d450c`, `#695914`,
  `#512400`) — so the DAC model carries over and the right capture is a guest
  framebuffer dump (`MEMDUMPBIN` at the VBE linear base, or the `VGA` sub-commands,
  whose help only appears in the pty log), not a screenshot.
* **Therefore the split stays:** dosbox-automation remains the *pixel* oracle
  (its reference frames and the 95.3/95.8/96.8 floors are calibrated to it);
  dosbox-y is the instrument for *why*.

## 5. The payoff, one step away

With `BREAK`/`EXEC` proven, the Bug Drop question is a breakpoint session:
`BP 1008:5e9a` (create) and `BP 1008:56c2` (the teardown reached from its
failure path), then read `AX` on return from `RESLOADRESOURCE` — `0` says the
load failed and which allocation, non-zero says the object existed and was
removed later. The only remaining prerequisite is input: the oracle boots to the
menu and needs a mouse click on the BUG DROP sign, and this headless X session
has no `xdotool` — a ~40-line ctypes XTest client (libXtst is installed) or
`apt install xdotool` closes that gap.
