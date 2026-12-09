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

### 3a. Finding the guest's code selector (measured 2026-12-08)

A Win16 binary runs at selectors the loader assigns, so `BP 1008:5e9a` is
meaningless until the selector is known. The workflow that works:

1. `EXEC LDT` -- every selector with base/limit/type.
2. Pick the code candidates (`type: 1B`) and match limits against the NE
   segment sizes: JUNGLE's Code2 is 62,798 bytes (`1008:0000..f54d`).
3. **Confirm by content, not by size.** `EXEC MEMDUMP <sel>:5e9a 18` and compare
   with Ghidra's bytes at `1008:5e9a`
   (`55 8b ec 83 ec 0c 57 56 8b 5e 04 81 fb 9e 15 76 07 8d bf 31 75 eb 23 90`).

Measured this boot: selector **`14CC`**, base `0x807AD000`, limit `0x0000F55F`,
and `14CC:5e9a` matched byte-for-byte. `EXEC BP 14CC:56c2` (the create teardown)
was then accepted, `EXEC BPLIST` listed it, `EXEC RUN` resumed, and `EXEC CPU`
returned `cr0/cr2/cr3/eflags/GDT/IDT/TR/LDT` with `cpl=3` -- i.e. the guest's
protected-mode state, from the host.

Two more traps found here:

* **The debugger uppercases the whole command line**, filename included, so
  `MEMDUMP <sel>:5e9a 18 /tmp/x.txt` silently writes `/TMP/X.TXT`. Use the
  default filename (the emulator's working directory) or an upper-case path.
* **`[cpu] core = dynamic` warns** that single-stepping may be unreliable; set
  `core = normal` for stepping work.

### 3b. A breakpoint hit, measured on Win16 code (2026-12-08)

Selector `14CC` reproduced on the next boot (bytes at `14CC:5e9a` identical), so
it is stable for a given image and load order -- still worth re-confirming each
boot, since it is the loader's choice.

`EXEC BP 14CC:56c2` (the create teardown) + `EXEC RUN` produced, in the pty log:

```
[ControlClient] mcp command REQ 5 EXEC RUN
(Running)
14CF:000056C2 55        bp
14CF:000056C3 8BEC      mov bp,sp
```

so the breakpoint fires on 16-bit protected-mode code and DOSBox-X stops at the
instruction. (`14CF` vs `14CC` is the same LDT entry with a different RPL: the
selector is `(index<<3)|RPL` and the guest maps the code with RPL 7; `BP` matches
them as one segment.)

**Operational lesson that cost a run:** a hit stops the guest and nothing
resumes it -- so a session that sets a breakpoint and then watches the *screen*
looks exactly like "the emulator is too slow" or "the game is waiting for
input". The guest had stopped at the breakpoint within seconds; every later
"the title screen never advances" observation was this. Always read the pty log
(`(Running)` followed by a stop address) before blaming cycles.

**What the summary cannot tell you.** `EXEC CPU` returns only
`cr0/cr2/cr3/eflags/GDT/IDT/TR/LDT`; the general registers (EAX..ESP, CS:EIP)
exist *only* in the ncurses screen, which is why the fork ships
`src/agent/parser/debugger_output_parser.cpp` and a Python client
(`client/python/dosbox_agent`) whose stop results carry a register snapshot. For
this project's next question that is avoidable: the teardown is called from
`1008:5fb3`, so a breakpoint at the **return address** `14CC:5fb6` fires exactly
when the create-failure path runs -- no stack parsing, no parser, one run.

Also measured: a breakpoint on `56c2` alone is too broad -- it also fires from
`FUN_1008_64b8`'s resource-release path early in the boot, which is what the
first hit was.

### 3c. Guest input: the keyboard works, the mouse does not (measured)

**Keyboard is proven.** With the emulator window focused, an XTest `alt+F4`
chord closed the running game: 4,400 of 4,800 sampled pixels changed. So X11 ->
SDL -> guest keyboard delivery is sound, and the harness can type into the guest.

**Mouse is not, in any configuration tried.** Five setups, each with a measured
sensor (`sign-region delta`: the BUG DROP sign area against a baseline, with a
same-position control to separate animation noise from a hover highlight):

| setup | observation |
|---|---|
| `mouse_emulation = locked`, `autolock = false` (shipped) | Windows cursor drawn in-frame, frozen at one spot; absolute and pin-then-delta motions ignored (locked mode forwards only while captured, and nothing captures) |
| `mouse_emulation = integration`, `autolock = true` | guest cursor leaves the frame (host cursor), sign-region delta **0** for clicks and moves |
| `locked`, `autolock = true` (click-to-capture, then relative aiming) | the game hides the Windows cursor (so it owns the pointer) but no read-out remains; a blind sweep of five scales (1.0-3.0) gave delta **0** -- motion not arriving, not mis-scaled |
| `integration` + `usesystemcursor = true` | signal **0**, noise **0**: moving onto the sign changes nothing |
| `locked`, `autolock = true`, capture toggled by **keyboard** `ctrl+F10` (since keys work, capture need not be a click) | still **0** |

The guest side is alive: the boot log shows `INT 15h mouse initialized to 3-byte
protocol`, `mouse reset`, `mouse device ID 0x00` (Windows 3.1's PS/2 driver is
talking to the BIOS mouse services), and `[dos] biosps2 = true` by default. So
the break is in host->guest forwarding, not in the guest driver.

**The menu's letter shortcuts do not fire either.** JUNGMAIN binds `B`/`D`/`H`/
`P`/`S` on the event table's slot 2, each one calling `res32(index)` — `D` is
Bug Drop (`findings/input_path.md` §1.2a). Pressing `d` at the menu, with and
without a preceding click to activate the window, changed nothing beyond the
menu's idle animation (181-298 of 4,800 sampled pixels, same as no input), while
`alt+F4` in the same session *does* reach Windows. Two candidate
explanations, both testable: slot 2 is not the keyboard's source slot (the four
slots may be input sources/players, with the keyboard on 0/1), or the game's
event table needs its own activation state. This is a device-input question, not
a debugger one.

**Recommended way past it: do not drive the menu.** The click chain ends in
`res32(index)` (`findings/scene_switch.md`), where BUG DROP is index **2** and
the argument is simply `v139b`, so patching a *copy* of the container to run
that call at startup reaches the pre-roll with no input at all -- the same
technique as the `0x0688` -> `0x0000` patch. Worth one more look only if the
content patch is awkward: SDL2's X11 mouse path in this build (e.g. a
`SDL_VIDEODRIVER=x11` run with `xinput2` on, or a Wayland/`SDL_MOUSE_*` hint).

### 3d. Reaching the scene with no input: the case is submittable (2026-12-08)

The content patch works. The menu's command stream ends with an 8-byte `tag 0x05`
behaviour bind at stream offset `0xC40`; replacing it with the 8-byte `op1-var`
record

```
01 00 EF 8A 00 01 D1 8A      ; tag 0x0001, script uid 0x8AEF (=res32), arg uid 0x8AD1 (=index 2 = jungbugd)
```

makes the menu call `res32(2)` as the last thing it does, so the scene switch is
requested at startup. Verified by re-walking the patched stream (`0xC40 tag=0x1`
8 bytes, the preceding records and the `0xC48` end-block untouched), installed
into the oracle's C: image as `JUNGMAIN.BIN` (vanilla kept alongside), and
restored afterwards.

**Result on the device:** the game boots, plays its opening cinematic, reaches
the menu, and **switches into Bug Drop's pre-roll with no input of any kind** --
the mouse problem is bypassed. So the whole "cannot click" obstacle is gone.

**New problem, precisely:** the pre-roll then sits on its first frame (curtains
closed, `PLAYER CHOOSE YOUR LOG`) and does not advance -- 17-23 of 4,800 sampled
pixels change per capture, i.e. nothing -- even though the debugger reports the
CPU running, and a synthetic key press does not move it either. **Corrected in
3f: the guest is not frozen, and that screen is not the pre-roll's first frame;
it is the player-*logo* chooser, which waits for input and keeps animating.**
The likely cause of the *card* being skipped is that `res32` is the *last* step
of the click chain (`res551` -> step machine `res556` -> `res32`), so calling
it directly skips whatever the machine sets up first. The `BP 14CC:5FB6` (frame-load failure) did **not** fire during the load,
but that is not yet conclusive: the create can also fail earlier, at `S_009`'s
object allocation, which returns without reaching `5fb6`.

**Two-breakpoint attempt (same day).** Arming `14CC:56C2` (the create teardown,
entry) together with `14CC:5FB6` (its frame-load failure return) on a boot where
the BPs were set 45 s in produced exactly one stop -- during the *cinematic*,
well before any scene switch -- at `14CF:000056CA`, i.e. inside `56C2`. That is
the `FUN_1008_64b8` resource-release path firing the breakpoint again, so `56C2`
cannot be armed across the boot. Worse, after that stop the guest reported
`native execution active` (running) yet the cinematic stopped advancing, so a
session that stops and resumes the guest is not trustworthy for timing-dependent
behaviour. The clean run remains the one with **only `14CC:5FB6` armed**: the
game booted, played the cinematic, reached the pre-roll, and `5FB6` never fired.

**`MEMDUMP` takes a SELECTOR, not a paragraph.** Dumping the first megabyte as
sixteen `seg:0 0x10000` paragraph ranges returned **sixteen byte-identical
files** (same md5, starting at the interrupt vector table), i.e. an invalid
segment silently falls back to the same window. `14CC:5e9a` worked precisely
because `14CC` is a real LDT entry. So "read `ctx+0x87C` by dumping the first
MB" does not work as written: the read has to go through a selector that covers
the context -- the `LDT` command lists every selector *with its base*, so the
next attempt is to dump through the candidate selectors (JUNGS01's data segment
is a 64 KB block whose base contains the palette) instead of guessing
paragraphs.

**Next runs, in order:** (1) patch the *click chain* entry instead
(`res551`/`res575` with the BUG DROP object) so the step machine runs; (2) set
breakpoints to separate the two failure modes -- `14CC:56C2` *entry* (both paths)
and `S_009`'s alloc; (3) only then read the answer.

### 3e. The Sprite context, found through the LDT (measured 2026-12-08)

The open question from 3d was "read `ctx+0x87C` at the pre-roll", which needed a
readable 16-bit *selector* covering `ctx`. It is now measured, and the premise
in the TODO was wrong in one respect: **`ctx` is not in a 64 KB block.**

**The LDT has no 64 KB data segment.** On the menu, `EXEC LDT` reports
`LDT Base:807A4000 Limit:00002FFF` -- 1536 descriptors, of which 905 are null,
445 are type `13` (RW data), 165 type `1B`, 18 type `12` and 3 type `1A`. Max
type-13 limit here is `0x1FFF`/`0x4B03F`-class; **not one type-13 entry has
limit `0xFFFF`**. So "JUNGS01's 64 KB data block" does not exist as a
descriptor: the context is a **17,088-byte (`0x42C0`) Win16 heap segment**:

| | |
|---|---|
| selector | **`1434`** (`SELINFO 1434` confirms) |
| base | `0x00073440` (paragraph-aligned) |
| limit | `0x000042BF` |
| type / dpl | `13` (data, RW) / 3 |
| `ctx` | **`base+0x4A` = linear `0x07348A`** |
| container palette | block `+0x4AC` = `ctx+0x462`, 232 entries * 4 bytes |
| object count | `ctx+0x87C` = block `+0x8C6` |

**How it was found: search memory, don't guess limits.** `MEMFIND`/`MEMS` is a
*value*-progressive search, not a pattern match, so it is the wrong tool. The
right one is the GDT's own flat code selector:

```
EXEC GDT          -> 0008 1A / 0010 12 / 0020 12 (base 800379B8, the GDT itself)
                     0028: b:00000000 type: 1A  l:FFFFFFFF dpl 0   <- flat, base 0
                     0030: b:00000000 type: 12  l:FFFFFFFF dpl 0
```

`MEMDUMP`/`MEMDUMPBIN` accept any selector, so **`28:<linear> <len>` reads any
linear address in the machine** -- this supersedes "guess a paragraph". Sixteen
`MEMDUMPBIN 28:<n>00000 100000` commands dump all 16 MB in ~45 s.

Scanning those 16 MB for the 16-byte palette signature (`oracle_objects.py`'s
pattern: JUNGMAIN palette entries 0..3 as `r g b <any>` at `ctx+0x48A`) gives 8
hits; only two have a sane context header, and **those two are the same bytes**:
`ctx = 0x07348A` and `ctx = 0x68C48A` (0x619000 higher, a linear alias -- both
regions compare equal for all 17,088 bytes, and no LDT entry covers the second).
The other six hits are coincidences (count/base/end do not cohere).

**Proof at `1434:0`** (`MEMDUMPBIN 1434:0 42C0 CTX1434.BIN`, byte-identical to the
flat slice `28:73440`):

* `ctx+0x462` = **232/232** JUNGMAIN palette entries, byte-exact. Slots
  `v = 0..9` hold the EGA/VGA defaults (`00000000 80000000 00800000 80800000
  00008000 80008000 00808000 c0c0c000 c0dcc000 a6caf000`) and `v = 242..255` the
  DAC leftovers (`…a0a0a400 80808000 ff000000 00ff0000 ffff0000 0000ff00
  ff00ff00 00ffff00 ffffff00`), i.e. `S_005` writes a *whole 256-entry DAC image*,
  not just the 232 container entries.
* Header at `ctx`: cursor `0x0916` (2326), end `0x093A` (2362 = base + 2*51),
  list base `0x08D4` (2260), reset `0`, count **`0x0033` = 51**, frame `0x0001`.
* **The three loader hooks the app installed** (`findings/create_gate.md` 2) are
  at `ctx+0x0C/0x10/0x14`, and they read back as the code addresses the static
  analysis says they must:

  | slot | value | what it is |
  |---|---|---|
  | `ctx+0x0C` | `c59e:14cf` | `FUN_1008_c59e`, message/other dispatch (`S_035`) |
  | `ctx+0x10` | `807c:14cf` | `FUN_1008_807c`, the animation stepper (`S_050`) |
  | `ctx+0x14` | `69e4:14cf` | `FUN_1008_69e4`, the sprite load/release hook (`S_059`) |

  `0x14CF` is JUNGLE's Code2 selector `14CC` with RPL 7 -- the same
  `14CC`->`14CF` fact section 3b measured. This is the strongest single proof:
  the block is not merely palette-shaped, it holds the very callback far
  pointers JUNGLE's sprite-system init wrote.
* `EXEC MEMDUMP 1434:8C6 2` -> `33 00`; `EXEC MEMDUMP 28:7348A 10` ->
  `16 09 3A 09 D4 08 00 00 00 00 00 00`. The count is one command away now.

**Two traps, both new:**

* **A null descriptor silently dumps the wrong memory.** `0x0FFC` is a type-`00`
  entry with base 0 / limit `0xFFFFF`; `MEMDUMPBIN 0FFC:0 10000` and
  `0FFC:60000 20000` returned the *same* window (and not `28:0`'s), i.e. an
  unusable selector falls back without an error. Only type `12`/`13`/`1A` work.
* **The object list is stale in this state, the count is not.** 51 entries but
  only 15 non-zero offsets (`2E54 2EC8 2F3C 1270 1528 0C40 12E4 1358 13CC 1440
  14B4 19CC 1ECC 159C 159C`, then 36 zeros) -- exactly the caveat
  `oracle_objects.py` documents. All offsets land inside the 0x42C0 block, so the
  block is right; only `ctx+0x87C` should be trusted.

**Recipe for the pre-roll datum** (selectors and bases are loader-assigned, so
re-find them each boot; `0x28` is Windows's own GDT flat selector and was
identical here, but re-confirm it with `EXEC GDT` first):

```
PING
BREAK
EXEC GDT                                   # 0028 base 0 limit FFFFFFFF?
EXEC MEMDUMPBIN 28:0 100000 LIN0.BIN       # + 15 more, 100000 .. F00000
# offline: find the container palette signature at ctx+0x48A, then
EXEC MEMDUMP 28:<ctx+0x87C> 2              # -> the object count
```

`tools/dbxy_ctx.py` is all of that in one command (it dumps through `28:`,
scans, validates, and reports the palette match, the list, the three hooks and
the covering LDT selector):

```
tools/dbxy_ctx.py --container JUNGMAIN.BIN --dumpdir /tmp/dosbox-y/src \
    --check-hooks --ldt --resume
# -> ctx 0x7348a  objects 51  cursor 2356  base 2260  end 2362  frame 1
#    palette 232/232 entries of JUNGMAIN.BIN match
#    ctx+0x0C: c59e:14cf  message dispatch (S_035)
#    ctx+0x10: 807c:14cf  animation stepper (S_050)
#    ctx+0x14: 69e4:14cf  sprite load/release hook (S_059)
#    LDT 1434: base 00073440 limit 000042BF type 13 dpl 3  (ctx at +0x4a)
```

It takes the socket from `tools/dbxy_debug.py` (stop that first; the engine is
the client and reconnects), and `--reuse` rescans dumps already on disk so a
second query costs no emulator time.

### 3f. The "frozen pre-roll" is the player-logo chooser, and it ticks (2026-12-08)

3d left a "new blocker": after the patched-entry boot the device "sits on its
first frame" and never advances. Measured again on dosbox-y with the same
content patch (`JUNGMAIN.BIN`'s `0xC40` record replaced by `01 00 EF 8A 00 01
D1 8A`; vanilla md5 `a61e531f...`, patched `3f7447e5...`, restored afterwards):

* The patched boot reaches **`PLAYER CHOOSE YOUR LOG`** (curtains closed, the
  warthog and Timon above) about 30 s after the menu appears -- i.e. the direct
  `res32` call *skips the rules card* and lands on the logo chooser, which is
  the screen §8 of `bugdrop_intro_timeline.md` reaches only after clicking the
  card's OK.
* **It is not frozen.** Two stops 6 s apart (`MEMDUMPBIN 28:73440 42C0`) show
  the walk cursor moving 2278 -> 2268 and **36 bytes** of the context changing
  (animation timers at `ctx+0x24..0x32`, two object fields, a timer at
  `0x19D4`/`0x1B0C`). X11 captures taken 7 s apart differ in ~800-1100 of
  307,200 pixels, i.e. the same idle animation the menu shows.
* **Its object count is 22**, with `base 2260`, `end 2304` (= base+2*22) and
  `frame 0`, on the **same** linear address as the menu boot (`ctx 0x7348A`,
  deterministic), and the palette is JUNGBUGD's **229/229**. 22 is also the
  oracle's pre-roll number, so the count cannot distinguish "pre-roll" from
  "logo chooser" -- it distinguishes *card* (28) from *no card* (22), and this
  path has no card, exactly as `F1` at the pre-roll does on the oracle.
* **`F1` does nothing on this screen** (1311 changed pixels = idle noise), so
  the card builder is a pre-roll-only state, not a global help key.

**Mouse: still broken on this engine too, and `BPINT 33` is not the probe.**
An absolute XTest click on the BUG DROP banner (590,310) from the menu changed
nothing (13,817 pixels = the character walk-in, no scene switch), so dosbox-y
reproduces the oracle's host->guest break. `BPINT 33` -- armed, run, idle for
6 s, then XTest moves -- **never fired**: Windows 3.1's PS/2 path goes through
VMD and the controller's ports, not the BIOS mouse services, so INT 33h/INT 15h
are not usable as delivery probes. A guest-side probe has to be the VMD callback
(`INT 2Fh` device `VMD`) or the driver's own port reads.

### 3g. A count trace through the intro, and F1 builds the card here too (2026-12-08)

With the flat-selector reads the object count can be *sampled*, not just
snatched: `tools/dbxy_ctx.py --ctx <linear> --watch 2500 --seconds 120` keeps
one connection open and loops BREAK -> `MEMDUMPBIN 28:<ctx> 900` -> RUN. One
cold boot with the `res32(2)` content patch, sampled every 2.5 s:

| t (s) | count | palette vs JUNGBUGD | state |
|---|---|---|---|
| 121.8 | **52** | 8/229 | menu (the count oscillates 51/52, a hover transient) |
| 162.3 | **22** | **229/229** | scene switched to Bug Drop; `end = 2304 = 2260+2*22` |
| 162.3 .. 221.7 | 22 | 229/229 | **pinned at 22 for a minute -- the card is never created** |

So the direct `res32(2)` entry reproduces the switch and the pre-roll but never
runs the card builder: the whole intro is 22 objects. ("22" is therefore the
*no-card* number in every state this path reaches.)

**F1 at the pre-roll builds the card on dosbox-y as well.** Repeating the boot
and pressing `F1` (XTest, via `tools/x11_input.py`) the moment the count first
read 22:

```
162.5  count 22  palette 229/229        <- pre-roll
165.2  count 26  palette 229/229        <- RULES/KEYBOARD card on screen
167.9  count 26  ...
171.0  count 26  ...                     <- stays
```

The frame is the §9 card (paper, RULES + KEYBOARD banners, both key tables, four
buttons). Two facts follow:

* **Keyboard input reaches the guest on this engine** -- only the *mouse* is
  blocked (3f) -- so every device experiment that needs one key is available
  without any mouse work.
* **The delta is +4 here and +6 on the oracle** (`bugdrop_intro_timeline.md` §11:
  22 -> 28), while the port's own `113 -> 95 -> 114` chain adds *five*. Three
  numbers for the same reveal is an open discrepancy; the frames agree, so it is
  a difference in how many list entries the assembly leaves behind (or in what
  the oracle's +6 included).

**`ctx+0x882` is a flag, not a frame counter.** With the card at rest it
toggles 0/1 between samples while the count does not move, so earlier "frame
0/1" readings were a dirty/pause bit, not elapsed frames.

**The F1 assembly is exactly four objects.** Pressing `Esc` on that card (the
documented dismissal) traced `26 -> 23 -> 22`: the build adds 4, the dismissal
removes 4, and 23 is a mid-dismissal transient. A second `F1` after that did
**not** rebuild the card (count stayed 22), which matches script 113's gate
(`IF v068b != 0`, set by script 111): the builder is one-shot per intro.

**The keyboard reaches the event table's slot 0, not slot 2.** On the *oracle*
(dosbox-automation, `/input/sequence` with `KBD_d`): the count stayed at 52/53
for 40 s, i.e. the menu's `D` binding -- a slot-2 letter -- did not fire, while
the same route's `KBD_f1` (slot 0) does build the card. That is the second
instrument confirming "slot 2 is not the keyboard's source"
(`findings/input_path.md` §1.2a), and it is why the content patch (
`res32(2)`) remains the way to enter a minigame without a mouse.

**Negative result: the click chain cannot be entered this way.** Replacing the
same `0xC40` record with `res551(<uid>)` -- copied from the six real sites in
`res0550` (a type-9 uid sub-stream: `01 00 f6 8c 00 01 18|1b|1e|21|24|27 8d`,
i.e. `res551(uid 585/588/591/594/597/600)`) -- leaves the menu up and the count
unchanged. So `res551` alone is not a click: the step machine it starts
(`res556` -> timer -> `res559`) needs state the menu's own event path
establishes, and which of the six uids is the BUG DROP sign is not yet known.
The mouse-free route to the card is `F1`, above.

### 3h. Two sampling traps: a stopped guest, and a booted-too-often one (2026-12-08)

* **`--watch`/single-shot runs need `--resume`.** Without it the guest stays
  stopped after the read, so a polling loop measures a frozen machine (the count
  sat at 4, the pre-game value, for 3 minutes). Every sample is
  BREAK -> read -> RUN; only the *last* one may leave the guest stopped.
* **Do not sample a cold boot.** Polling a boot every 5 s produced

  ```
  Application Error
  JUNGLE caused a Page Fault in module KRNL386.EXE at 0001:31D6
  ```

  at ~180 s, with the guest still in its pre-game state. The same cadence
  survived on another boot, so this is a race: a stop inside a KRNL386 critical
  section sometimes faults on resume. Rule: let the boot run untouched, detect
  the state you want from the *screen* (X11 is free), and only then break.
  This also matters for the earlier "stop+resume is untrustworthy" note (3b) --
  it is not merely timing drift, it can kill the guest.

### 3i. The 5FB6/56C2 breakpoint run: 5FB6 never fires, and boot-time BPs kill the guest (2026-12-08)

The last outstanding BP question was whether BUGD's rules-card create *fails* on
the device (`findings/create_gate.md` 5). The decisive address is `14CC:5fb6`,
the return taken inside `FUN_1008_5e9a` when the frame load fails; `14CC:56c2`
is the teardown entry, which earlier notes warn is also reached from
`FUN_1008_64b8`'s *release* path.

Run 1 (arm `5e9a` + `5fb6` + `56c2` at the cinematic, ~56 s in, log every hit's
`CS:EIP` via `EXEC EV CS` / `EXEC EV EIP`, resume immediately):

```
per-address counts: {'14cf:5e9a': 57, '14cf:56c2': 24}     # 5fb6: 0
```

So creates (`5e9a`) and teardowns (`56c2`) both happen in bursts, and **`5fb6`
never fires** -- the frame-load-failure return is not what the device hits. That
independently explains the earlier note: arming `56c2` alone "catches
`FUN_1008_64b8`'s release path", because those 24 hits are releases, not create
failures. `56c2` is therefore **not** a create-failure indicator, and `5e9a`
plus `5fb6` is the pair that discriminates.

Run 2 (arm **only** `5fb6`, let the boot run untouched, watch the screen for the
pre-roll): no stop was recorded (`stops seen: none`) and the boot ended frozen on
the cinematic with the CPU in win386 ring-0 idle (`CS:IP = 0028:80006ce8`). That
is the **third** boot-time BP session in a row to kill the guest (3h recorded the
KRNL386 page fault from a sampling loop; 3b recorded the earlier
"stop+resume freezes the cinematic"). The instrument's usable rule is now firm:
**`BP` may be armed and stepped only after the guest has settled into a scene;
any breakpoint set during boot can hang or crash win386, so a boot-time BP
experiment is not available on this fork.**

What that leaves the card question with: `5fb6` never firing rules out the
create-frame-load failure, and the object count (22 at the pre-roll, §3g) rules
out created-then-removed. The remaining branch is "the create was never
attempted", which is what the port models (`create_gate.md` 7) -- with the
observable reproduced and the cause still open, as documented.

## 4. What is settled, and what is not

* **Settled:** the instrument runs this guest; breakpoints, stops, registers and
  memory dumps are reachable from the host with `tools/dbxy_debug.py`; and the
  guest's code selector can be found and confirmed against Ghidra (section 3a).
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

### 3j. A second tool author's recipe: `moralrecordings/win16-debug` (reviewed 2026-12-08)

`https://github.com/moralrecordings/win16-debug` (BSD-3) is a small set of
Win16 RE scripts for DOSBox + IDA. Reviewed all three against this project:

| script | what it does | verdict for us |
|---|---|---|
| `get_segtable.py` | scrapes the **in-memory NE header copy** for a module's path, then reads each segment-table entry's *loader-patched selector* (+0x08, i.e. 10-byte entries where the file has 8) and joins it with the LDT | **adopted** (see below) |
| `convert_log.py` | converts DOSBox `LOGC` CPU-coverage logs into IDA's fake-32-bit map (Lighthouse) | idea only: our fork has `LOGC`/`LOGS`/`LOGL`, and the segment map below is what such a converter would need; no code taken |
| `optloader.py` | unpacks OPTLINK/OPTLOADER-packed EXEs (Macromedia Director) | **not applicable** -- this game is MSVC 1.0 / LINK 5.50 |

**Adopted: `tools/dbx_segmap.py`** (our own implementation; the technique is
theirs, the parsing is 30 lines of `struct` so the `mrcrowbar==0.7.1` dependency
is not needed, and this repo already has an NE parser and an LDT parser). One
command now prints a module's whole selector map:

```
$ tools/dbx_segmap.py --module 'C:\JUNGLE\JUNGS01.DLL' --dumpdir /tmp/dosbox-y/src --reuse
module C:\JUNGLE\JUNGS01.DLL  NE @ 0x076341 (path @ 0x076584), 2 segments
  seg1  selector 13C7  base 000568A0  limit 000070DF  type 1B  size 0x70c6  alloc 0x70c6
  seg2  selector 13BE  base 0007DBC0  limit 000042BF  type 13  size 0x0020  alloc 0x0bfc
```

That is 3a's hand-rolled procedure ("`EXEC LDT`, pick the type-`1B` candidates,
match limits against the NE sizes, confirm by bytes") collapsed to one command,
and it answers the *data* segment too -- which 3a could not. Two things fall out
of this one run:

* the **code selector is `13C7` on this boot**, not the `14CC`/`143F` of earlier
  boots: the numbers really do move, exactly as 3a warned;
* JUNGS01's **data segment is `13BE`, base `0x7DBC0`, limit `0x42BF`** -- the
  0x42C0-byte block 3e found by its palette. So the sprite context *is* a module
  segment (JUNGS01's DGROUP, grown by Windows from the file's `alloc 0x0bfc`),
  and `ctx = DGROUP + 0x4A` is confirmed independently of the palette signature.

**Two recipe corrections** (the reference's own steps fail in this fork):

1. `MEMDUMPBIN` wants `seg:off`, not `seg off`: `MEMDUMPBIN 0000 00000000 2000000`
   answers "Invalid memory dump arguments", while `0000:00000000` works.
2. The in-memory NE header is **not** 32-byte aligned here (the reference
   filters on `% 32`), so `dbx_segmap` accepts a *plausible parse* instead
   (segment count, table offset, non-zero sizes) -- with the alignment filter
   the module is simply not found.

**And one thing that matters for our open work:** the reference dumps *two*
ranges, low (`0000:00000000`, 32 MB) and the extended-memory mirror at
**`0000:80000000`** (16 MB). This repo had only ever read 0..16 MB, i.e. it could
not see the 0x80000000 mirror at all -- which is where `WINMALLOC` blocks and the
Win16 heap live. (The two are mirrors: the same bytes at `X` and at
`0x80000000+X`, so the high dump adds reach, not content.)

**The descriptor bank: located, and the handle->uid map now works (2026-12-08).**
The obstacle was not the bank, it was the *address space*: `MEMDUMPBIN sel:off`
resolves the selector and goes through the page tables, while `MEMDUMPBIN
0000:<phys>` reads raw physical memory. The bank is a `WINMALLOC` block in the
Win16 heap, whose selector base is a *linear* address that is not
identity-mapped, so every physical dump of "base + offset" returned unrelated
RAM -- which is exactly what made three candidate pointers look wrong.

Two reads fix it, and both must go through selectors:

* the **bank pointer lives in JUNGLE.EXE's DGROUP**, not the sprite library's:
  `FUN_1008_666a` is JUNGLE code and reads `DS:0x10A4/0x10A6`. Break there
  (`BP <Code2>:666a`, armed *after* the scene settles) and `EXEC EV DS` gives
  `0x143F` -- the module table's `dgroup_segid 5` with RPL 1. Reading the same
  offsets out of **JUNGS01's** data segment returns its own data (`08BF:1AEA`),
  which is why that pointer looked plausible but empty;
* then `MEMDUMPBIN <bank_sel>:<ofs> 5200` gives the table itself.

Measured at the BUG Drop pre-roll, with `tools/dbx_bank.py` (22 of 22 objects
joined; context found by the container palette, palette and `DGROUP:0x44 ==
0x4A` both cross-checked):

| object | key | handle | uid | payload |
|---|---|---|---|---|
| `0x1944` | 0 | 2354 | 0x9401 | 08D7:C125 |
| `0x1a38` | 0 | 1629 | 0x912C | 08D7:627D |
| `0x1b70` | 10 | 1662 | 0x914D | 08D7:65F9 |
| `0x19bc` | 30 | 2214 | 0x9375 | 08D7:B742 |
| `0x1af4` | 31 | 2235 | 0x938A | 08D7:BCBD |
| `0x1594`,`0x15f8`,`0x16a0`,`0x1748`,`0x17f0`,`0x1898` | 40 | 2309, 2254, 2275, 2326, 2292, 2343 | 0x93D4...0x93F6 | 08D7:... |
| `0x0d20`,`0x0d90`,`0x0e00`,`0x0f08`,`0x1010`,`0x1118`,`0x1220`,`0x1328` | 28000 | **2805..2812** | 0x95C4..0x95CB | 1287/08BF:... |
| `0x0cb0` | 29000 | **109** | 0x8B3C | 1297:21ED |
| `0x1430` | 29000 | 537 | 0x8CE8 | 1297:8EBD |
| `0x0c40` | 30000 | 53 | 0x8B04 | 1297:087E |

Three things that settles:

1. **`res109` is the object at `0xcb0`** -- the card paper, exactly as the port's
   `res109 -> 29000` mapping predicted. The whole chain (`+0x0C` key -> handle ->
   object offset) now closes on the device.
2. **The eight `28000` objects do *not* map to real handles.** The scan matched
   them at bank positions 2805-2812, i.e. beyond the container's 2595-entry index,
   so those are coincidences in the table's uninstantiated tail, not resources.
   (Two other point the same way: handles 466/469/471/474 -- the four resources
   whose own `+0x0C` *does* read 28000 -- have all-zero bank entries, so the
   device never instantiates *those*, and the second chunk pointers
   `DGROUP:0x10A8/0x10AA` are zero here, so nothing lives in chunk 1 either.) The
   eight objects therefore exist in the ctx list without a bank registration,
   which is what the raw create routine (`1000:110c8`, and the re-create at
   `1000:11514` that inherits `[di+0x38]`) does -- their handles are still
   unknown, and the read must cover both chunks once one is populated.
3. **Resources 2221/2227/2242/2248 are not in the instantiated set** -- their bank
   entries are all zero, i.e. never attempted, not created-then-destroyed. So the
   port's four extra objects at key 0xFFEC are a *port* gate to fix, and the
   device datum is now certain rather than inferred.

**Caveat found while joining the two:** the reference recipe reads *physical*
memory (`0000:off`), while `tools/dbxy_ctx.py` reads *linear* through the GDT's
flat selector (`28:`). This boot they diverge (the ctx is at physical `0x7DC0A`
but the linear scan lands elsewhere), so the two spaces must not be mixed: read
the ctx from the same `0000:` dump that the module table came from.
