# Reference oracle: the original running headless (2026-12-09)

The rewrite's correctness criterion is behavioural, and until now nothing
compared it to the original. This is the working oracle. The captured frames
are **copyrighted game content and stay out of the repo** (`.gitignore` covers
`*.iso`/`*.img`); only the recipe, hashes and numbers live here.

## Why not DOSBox + GDB/QMP

Two different `dosbox-mcp` lineages exist and they are not interchangeable:

| project | engine | transport |
|---|---|---|
| `jdmichaud/dosbox-mcp` (README) | `lokkju/dosbox-x-remotedebug` fork | GDB stub + QMP |
| `dosbox-automation/dosbox-mcp` **0.2.4** (installed here) | **`dosbox-automation`** 0.85.x | HTTP REST `/api/v1/...`, bearer token |

The installed bridge wants the second; building the first is wasted effort
(verified the hard way). Engine: prebuilt `dosbox-automation-0.85.1-*-linux-x86_64`
from its releases, unpacked at `~/.local/opt/dosbox-automation/`, and
`binary = …/dosbox-automation` in `~/.config/dosbox-mcp/config.toml`. The
bridge reads that file **at startup**, so a running MCP process keeps using the
old value until restarted — driving the same REST API with `curl` works
immediately and was used for everything below.

Auth: token in `~/.config/dosbox-automation/webserver/api_token` (or
`$DOSBOX_API_TOKEN`), headers `Authorization: Bearer <64 hex>` and
`X-Client: mcp`. Useful endpoints: `/api/v1/status`, `/api/v1/dosbox/info`,
`/api/v1/video/text`, `/api/v1/video/frame` (+`/frame/info`), `/api/v1/input/type`,
`/api/v1/input/sequence`, `/api/v1/io/port`, `/api/v1/memory/search`,
`/api/v1/capture/{audio,video}/*`, `/api/v1/script/*`, `/api/v1/dosbox/shutdown`.
`/api/v1/hello` 404s on 0.85.1. Conf headless form:

```
[dosbox]
machine = svga_s3
memsize = 16
[webserver]
webserver_enabled = true
webserver_port = 8387
webserver_token_file = false        ; or true + DOSBOX_API_TOKEN
[autoexec]
mount C <drive_c>
C:
```

## Installing Windows 3.1 and the game

- Media: 6 x 1.44 MB Win 3.1 floppies + a bootable MS-DOS 6.22 floppy. The
  **merged-directory route works**: extract every disk's files into one
  directory, mount it as `C:\W31`, and run
  `setup /H:SETUPVGA.SHH /S:C:\W31` — no floppy swapping needed.
- The game CD (`.ISO`) is the *game*, not an OS; its payload is byte-identical
  to the corpus we already have (`JUNGLE.EXE` md5 `a4befb3f94e9750ac19ce2fb037bb7a0`,
  `JUNGBUGD.BIN` md5 `bfc75c9f1f226e4a7a6b5c84944d40e0`), so nothing needs
  installing: copy `JUNGLE.EXE`, `*.DLL`, `*.BIN` into `C:\JUNGLE`.
- **256-colour driver is required.** Win 3.1 retail's "Super VGA" is
  800x600x16 and the game aborts with *"This program requires 256 colors or
  more to run."* The S3 Trio64V+ 1.70.04 Win 3.1 driver (from the
  DOSBox-targeted `DOSBOX-Win 3xx-s3drivers` archive) in 386-enhanced mode
  gives 640x480x256 (VESA 0x101), which the game accepts.
- Launch: `win`, then Program Manager File > Run `c:\jungle\jungle.exe`
  (or `WIN C:\JUNGLE\JUNGLE.EXE`). Logos then ~80 s of animated intro then the
  JUNGMAIN menu. No CD prompt, no config screen.
- `program/state` reports `is_shell: true, segment_name: KRNL386` while the
  game runs (the DOS shell context stays resident) — do not read it as "the
  game exited".

## Reproducing it: `tools/oracle.sh` (2026-12-07)

The recipe above was a hand-driven session; `tools/oracle.sh` makes it
repeatable. It keeps every citation-free artefact outside the repo
(`$ORACLE_DIR`, default `~/.cache/jungle-oracle`) and drives the instance over
the REST API the same way `dosbox-mcp` does, so the MCP bridge is not needed
(the two can coexist: the bridge owns port 8386, the script uses 8387).

| step | what it does | gotcha it encodes |
|---|---|---|
| `prep` | unzips the media, merges the six Win 3.1 disks with `mcopy`, copies the game, writes `oracle.conf` + token | the merged directory must be on the DOS side as `C:\W31` for `/S:C:\W31`; the `[autoexec]` needs `SET PATH=C:\WINDOWS` or `win` is "illegal command" |
| `install` | `setup /H:SETUPJ.SHH /S:C:\W31` with an answer file, then polls the screen | `SETUP.SHH` writes `network = lanman/...` **with spaces**, so clearing it needs `s/^network *=.*/network=/`; a LAN Manager dialog otherwise blocks the first boot. Windows 3.1's own "Run Tutorial" prompt is modal and is dismissed with Escape |
| `driver` | best-effort S3 driver install from an OEM disk | the driver archive is third-party and deliberately not fetched; installing by hand once + `snapshot` is equivalent |
| `snapshot` / `restore` | tar/untar `C:` (53 MB gzip) | the slow part (install) is cached; a re-spin is a restore |
| `run` | **cold** boots, then `win c:\jungle\jungle.exe`, waits for `bios_mode_number == 257` | typing `win` into a live Program Manager opens whatever the keystrokes match; a warm restart is also what loses 256-colour mode |
| `capture` | `/video/frame` with `Accept: image/png` (and `application/octet-stream` for the raw body), plus `/video/frame/info` and `/video/text` | the API's default frame body is **JPEG**; index comparisons need the PNG or raw form |
| `verify` | refuses to print numbers unless `bios_mode_number == 257`, then runs `tools/compare_frames.py` | a 16-colour adapter invalidates every coverage/match number |
| `smoke` | builds `tools/vtest.S` into `VTEST.COM` and runs it from the DOS prompt: VESA 0x101, DAC ramp, 64 KB window fill, then captures and checks the pattern (12 s) | separates "the engine cannot paint 640x480x256" from "a display driver paints nothing"; needs `as` + `ld` |
| `doctor` | checklist of engine, media, install, driver, snapshot, game files, VESA mode | it is what `B5` asks a human to eyeball |

Measured on this machine (dosbox-automation 0.85.1): `prep` 0.1 s, `install`
about 60 s to a 640x480x16 Program Manager (VGA driver), `snapshot` 53 MB.
With no S3 driver the game starts and stops on its own message box,
**"This program requires 256 colors or more to run."**, which is exactly the
state `B5` describes -- so the script also pins that gate.

REST endpoints used (all under `/api/v1`, bearer token in
`$ORACLE_DIR/api_token`): `status`, `program/state`, `video/frame`,
`video/frame/info`, `video/text`, `input/type`, `input/sequence`,
`dosbox/shutdown`. Two behaviours worth knowing:

- `input/type` types printable characters only; Enter is a
  `KBD_enter` press+release in `input/sequence`.
- the engine admits **one sequence replay at a time** and answers
  `409 Replay already in progress` while the previous one drains, so every
  key send has to retry (a 40 x 250 ms back-off is enough here).

## The S3 256-colour driver (2026-12-07): disk is sufficient, palette is not

The missing piece was the driver disk. `S3 Trio 64V+ Win31 Win95 Drivers.img`
(1.44 MB, volume label **BRAVO VGA**, from archive.org) has both halves in
directories: `::/WIN31` and `::/WIN95`. The Win 3.1 side is a normal OEM disk —
`OEMSETUP.INF` plus the driver — and the INF is self-describing:

```
[display]
D608 = 1:s3trio.drv, "S3 Trio64V 1.64.06  640x480  256 col","100,96,96",
       1:vgacolor.2gr, 1:vgalogo.lgo, 1:vdds3764.386, 1:s3911grb.3gr,,
       1:vgalogo.rle, D0608
[D0608]
1:RFMK2V.INI, 0: ; 1:8811_swc.ini, 0: ; 1:dciman.dll, 0:system
1:udh.dll, 0:system, ... ; 1:rfmdci.drv ... ; 1:rfmk2v.dll, 0:system
,,system.ini, DISPLAY, "screen-size=",     "screen-size=640"
,,system.ini, DISPLAY, "color-format=",    "color-format=8"
,,system.ini, DISPLAY, "dac-type",         "dac-type=nbt"
... polygon/ellipse support, scache, textrmw, fastmmio, dpi, virtualize-vga
```

That gives an install with **no keystrokes** (what `tools/oracle.sh driver`
does): copy `S3TRIO.DRV`, `VGACOLOR.2GR`, `VGALOGO.LGO/.RLE`, `S3911GRB.3GR`,
`VDDS3764.386`, `RFMK2V.INI`, `8811_SWC.INI`, `RFMK2V.DLL`, `RFMDCI.DRV` into
`C:\WINDOWS\SYSTEM`, then set in `SYSTEM.INI`:

| section | key | value |
|---|---|---|
| `[boot]` | `display.drv` | `s3trio.drv` |
| `[boot]` | `386grabber` | `vgacolor.2gr` |
| `[boot.description]` | `display.drv` | `S3 Trio64V 640x480 256` |
| `[386Enh]` | `display` | **`*vddvga`** (the shipped VDD stays) |
| `[display]` | `screen-size` / `color-format` | `640` / `8` (256 colours) |
| `[display]` | `dac-type`, `scache`, `textrmw`, `dpi` | `nbt`, `on`, `0`, `96` |
| `[display]` | `polygon-support`, `ellipse-support` | `on`, `on` |
| `[display]` | `fastmmio` | `off` (see below) |
| `[display]` | `font-caching`, `virtualize-vga` | empty |

**The third-party VDD is a trap, and the driver writes it itself.** The file
`VDDS3764.386` is internally named **`VDDVGA`** (`strings`: `#Win386 VDDVGA
Device (Version 1.0)`), so `[386Enh] display=*vdds3764` can never resolve --
WIN386 looks the name up by its *internal* device name and aborts with *"Cannot
find a device file that may be needed to run Windows in 386 enhanced mode …
vdds3764"*. Worse, the **S3 display driver writes that line itself** the first
time it initialises, so the first boot after the install comes up in 256
colours and every boot after it dies. `device=vdds3764.386` does not help
either (same static-name lookup), and the built-in `*vddvga` is the VDD that
actually works. `oracle.sh` therefore rewrites the line **offline** before each
cold boot (`fix_vdd`), which makes the two-boot sequence a single command.

**Editing `SYSTEM.INI` while the guest is up loses sections.** The file is
truncated-and-rewritten, and Windows 3.1 both reads it at boot and rewrites it
at shutdown. Doing that concurrently once dropped the whole 20-line
`[386Enh] device=` block (VTD, VPICD, …), after which WIN386 reported *"Invalid
VxD dynamic link call to device number 0003"*. `oracle.sh driver` now refuses
to run with an instance alive (`stop` + wait), and `tools/ini_set.py` writes
through a temp file + `os.replace` so a reader never sees a half file. Keep
that rule for any future INI work.

**Result: the mode gate is reproduced, one command.** With the above,
`tools/oracle.sh run` reports *"VESA 0x101 (640x480x256) up after 3s"* and
`/video/frame/info` returns `bios_mode_number 257`, `256-colour`, `VESA`,
`640x480`, graphics -- verified repeatedly on a fresh image, and the self-heal
was proven by setting `display=*vdds3764` by hand first.

**Remaining blocker: the frame is still all zeros.** In the right mode the
picture is black and byte-identical across seconds. The follow-up round below
(2026-12-07, later) settled what that is: **not** the palette and **not** the
engine -- the driver draws nothing, because every GDI operation goes through
the Trio64 blitter, whose register set this engine does not implement.

`$ORACLE_DIR/SYSTEM.INI.vga` keeps the original VGA-system INI, so
`oracle.sh reset` (or copying that file back) reverts cleanly.

## 2026-12-07 (later): the black frame is the blitter, not the palette

Follow-up to the "Remaining blocker" above. Everything below was measured on
this machine against the same image (`oracle.sh driver` recipe, `*vddvga`),
and every claim names the measurement that supports it.

### The engine is not the problem (this is now a test, not a belief)

`tools/oracle.sh smoke` builds `tools/vtest.S` into `VTEST.COM` (a 16-bit
.com: set VESA 0x101, program the DAC with the standard `0x3C8`/`0x3C9` path,
bank 0, fill the 64 KB window with a rolling `0..255`) and runs it **from the
DOS prompt**, with no Windows involved:

```
$ tools/oracle.sh smoke                      # 12 s end to end
  built C:\TEST\VTEST.COM (3880 bytes)
  65280 non-black pixels, 64 distinct bytes
  rows with content: 0..102
  PASS: the engine paints VESA 0x101 through the standard DAC
```

Rows 0..102 are exactly the 64 KB window (65536 / 640 = 102.4 rows) and the 64
distinct colours are the DAC ramp. So the mode, the DAC, the framebuffer and
the capture route are all healthy; a black *Windows* frame is squarely the
display driver's fault.

### What the S3 driver actually does

- **Its whole I/O trace is one port.** The engine log for a `win` boot is
  24,000+ lines of `XGA: Wrote to port bee9 with 0, IO width=2` and nothing
  else. `0xBEE8` is the Trio64's I/O-mapped BitBLT base; `XGA_Write` is the
  engine's 8514/XGA-compatible blitter handler (`VGA_SetupXGA`,
  `XGA_DrawWait`, `XGA_DrawRect`, … in `strings`), and it logs that sub-port
  through its *default* case, i.e. the write is dropped.
- **The VRAM window it leaves behind is untouched.** `A000:0000` reads back
  `0xFF` in 65,523 of 65,536 bytes (the 11 zeros are stale), i.e. the driver
  never wrote through the banked window, so it draws via the blitter (or the
  LFB) or not at all.
- **Nothing visible is index 255 either.** Painting DAC entry 0 red turned the
  bottom 120 rows red (so those bytes are index 0) and painting entry 255
  white changed *nothing*, so the picture is not the uninitialised `0xFF`
  window -- the visible bytes really are index 0, i.e. a cleared screen with
  nothing drawn on it.
- **The desktop alone is already black.** `win` without the game reaches
  0x101 in 3 s and captures 0 non-black pixels, so this is the driver, not
  the game's own renderer.
- **Wait it out.** The game was also left to run 120 s (past the ~80 s intro).
  Still 0 non-black pixels and *silent* audio capture, i.e. it is sitting on
  an invisible (driver-drawn) dialog or a dead intro, not animating behind a
  black palette.

### Toggles tried and refuted (all still black)

`dac-type=byt` (already known: misses the mode), `scache=off`,
`fastmmio=on` **and** `off`, `polygon-support=off` + `ellipse-support=off` +
`textrmw=1`, `[boot] 386grabber=vga.2gr` instead of the OEM grabber, and
`machine=vesa_nolfb` ("no linear framebuffer", the one engine-side switch that
would force banked drawing) -- with `vesa_nolfb` the window still reads
`0xFF`, so the driver is not choosing the LFB path and then failing; it is
simply not drawing. `oracle.sh driver` restores the 15 canonical keys, so
`driver` (or the six `ini_set.py` calls it makes) undoes any of these.

Conclusion: this 1996 `S3TRIO.DRV` (OEMSETUP `D0608`) has no software
fallback -- every fill/blit is a Trio64 blit, the engine drops those writes,
and no `[display]` key changes that. **Route 1 below is the one that worked;
see "B6 closed" further down.** The routes as they stood:

1. **A generic software VESA 256-colour driver.** Windows for Workgroups 3.11
   ships `SVGA256.DRV` (generic "Super VGA 640x480 256", no acceleration at
   all). It needs the WfW 3.11 media, which this checkout does not have --
   that is a fetch, not a code change, and it is the most likely fix.
2. **An older S3 driver** whose blitter sits at the **`0x9AE8`** base (S3
   801/805/911/924 generation) instead of the Trio64's `0xBEE8`. The engine's
   handler is registered for `0xBEE8` only, so whether `0x9AE8` behaves is an
   open question -- check with `smoke`-style port pokes before investing in a
   disk. Not on the driver disk we have (only the 1996-04 build).
3. **An engine with a Trio64 BitBLT implementation** (DOSBox-X has one at
   `0xBEE8`). This loses the REST automation that `tools/oracle.sh` is built
   on, so it is a last resort, not a swap.
4. Win 3.1's own `8514.DRV` is **not** a workaround: the engine's 8514/XGA
   register set is registered at the S3 base (`0xBEE8`), while the IBM 8514/A
   driver writes `0x82E8`.

### B6 closed: the generic WfW driver draws, on an emulated ET4000 (2026-12-07)

The oracle now renders the real menu at 640x480x256, palette-exact, and
`oracle.sh verify` measures the engine against it end to end. Two facts make
that work, and both were discovered the hard way; the *driver* is
WfW 3.11's `SVGA256.DRV`, not the S3 one.

**1. `SVGA256.DRV` is not a VBE driver.** It looks like "the software VESA
driver", but its chip table is `OAK / ATI / WD / Cirrus542x / 6420 / Trident /
Tseng / V7` -- **no S3 and no VESA path** -- and it selects a *legacy vendor
BIOS mode* (the classic 640x480x256 numbers 0x2E/0x53/0x5D/0x5F/0x62), which is
why under `machine = svga_s3` the engine log shows

```
INT10H: Trying to set invalid video mode: 53h / 5Dh / 5Fh / 62h / 2Eh
```

and Windows stops with **"An error occured while trying to initialize the
video adapter."** The fix is the machine, not the driver: under
`machine = svga_et4000` the driver takes its Tseng path and DOSBox's ET4000
supplies **BIOS mode 0x2E = 640x480x256**. So the display driver and the
emulated chip are one decision, and `tools/oracle.sh` now pins both
(`svga` -> `machine = svga_et4000`; `driver` -> `svga_s3`) and re-derives the
machine from SYSTEM.INI at boot (`sync_machine`), so a restored C: from an
earlier session still boots.

**2. The VDD must be named by file, not by `*` name.**
`SETUP.INF`'s `8vga480` row says VDD `vddsvga.386`, but writing
`[386Enh] display=*vddsvga` gives

```
Cannot find a device file that may be needed to run Windows in 386 enhanced mode.
vddsvga
```

before Windows starts, for the same reason the S3 VDD hit: the LE *module*
name inside `VDDSVGA.386` is **VDDVGA** (offset 0x1b9, `\x06VDDVGA`), so the
`*name` form looks for a module that does not exist. `display=vddsvga.386`
(the filename form) loads it, and it answers to VDDVGA, which is what the rest
of Windows uses.

**The install** (`oracle.sh svga`) copies `SVGA256.DRV`, `VDDSVGA.386`,
`VGADIB.3GR`, `VGALOGO.LGO`, `VGALOGO.RLE` into `C:\WINDOWS\SYSTEM` and writes
11 SYSTEM.INI keys from the `8vga480` row plus its `[svga640]` work section
(`resolution=1`, `SysVMIn2ndBank=FALSE`). The file set comes from the WfW 3.11
3.5" OEM disk set (archive.org `microsoft-windows-for-workgroups-3.11-oem-3.5-1.44mb.-7z`);
disks 1-2 carry them KWAJ-compressed (`SVGA256.DR_`, `VDDSVGA.38_`,
`VGADIB.3G_`, `VGALOGO.LG_`, `VGALOGO.RL_`), which neither MS-DOS EXPAND (SZDD
only) nor 7-Zip reads -- `tools/kwaj_expand.c` does it with libmspack, and the
expanded files were byte-compared against libmspack's own output. As with the
S3 disk the bytes stay outside the repo; the recipe is committed.

**100% palette-exact, and the old model still holds.** A captured menu frame is
`expand6()` of the JUNGMAIN palette for **307,200/307,200 pixels, 207 distinct
colours**, exactly as the S3 captures were -- so this driver's DAC path is
indistinguishable from the documented one and no compare tool changed.

**The title-screen trap.** 640x480x256 comes up for the game's *title* screen
first (Timon & Pumbaa on the waterfall, drawn from another container), and the
menu proper appears **~65 s later**. Diffing the title frame looks like a
catastrophic palette failure -- 92.8% of its pixels are "not in the container
palette" -- which is just its own palette. `tools/menu_gate.py` separates them
by the palette, scoring painted pixels only (a black screen used to pass):
title 10.3% explained, menu 100.0%, black 0% + unpainted. `oracle.sh run` and
`capture` now wait on that gate.

**Measured** (fresh cold boot, 3 frames 400 ms apart, engine at tick 0):
non-black engine 98.0% / reference 98.0%, coverage 100.1%, **95.5% exact index
match** (287,529 px), shared palette entries 200/200 of the engine's, 0 weak
80px tiles. A small tick sweep gives 94.6-95.4% (best 95.36% at tick 120): the
residual is the animated waterfall and the walking warthog, i.e. phase, not
content -- the same cluster structure the earlier S3-era captures showed.

### B1: the menu's pointer — hover and click, measured (2026-12-07)

`tools/oracle_mouse.py` (also `tools/oracle.sh pointer X Y`) puts the guest's
pointer on a screen point. There is no absolute positioning over the API, only
relative motion, and the guest driver **clamps what one event delivers** (a
single `-4000` sweep moves the cursor by a fraction of that), so the working
recipe is: pin with 200 x `(-25,-25)` events, *learn* the scale with two probe
moves, then iterate on `(target - cursor)/scale`. Measured scale on this
configuration: **2.00x (x), 1.98x (y)**; convergence is one step from the pin.
The read-out is the cursor itself: the Windows arrow is the only pure-white
thing in a menu frame (73 px in a 9x18 box), and it starts at its top-left.

Two traps, both hit before the numbers below:

- **The pin sweep is a gesture.** Dragging the pointer across the menu fires
  enter/leave for everything it crosses, and the guest's hover state persists,
  so a capture taken after a sweep is not a "nothing hovered" baseline.
- **The guest hides the cursor once it owns the pointer** (after the first
  click the arrow is simply not drawn, and stays hidden across moves until the
  game restarts). Position and capture *before* clicking, or use `--blind`
  (pin + one scaled move, a few px of error).

**What the engine does on hover** (object point (483,130), the SLINGSHOOTER
sign; `jg_dump_frame --mouse`): the hover handler (res64) runs — script calls
92 -> 94 — and object handle 0x7b is rebound from behaviour `0x2c` to `0x69`
with its *type-15 frame index advanced 0 -> 1*. That frame is an **orange**
variant of the sign: 937 pixels change inside (446,99)-(518,160) at tick 60,
and by tick 200 the object is back on the blue frame.

**What the original does**: nothing visible -- **superseded below** (the
flashes are ~0.2 s long and this protocol started too late; the sign *does*
go orange). With the pointer verified on the sign (closed loop, cursor at
(483,131)), three captures 450 ms apart and three with the pointer parked
elsewhere are **identical inside the sign box** (0 px within each group); the
only difference between the groups is the cursor itself (374 px). A
press-hold-release at the same point (blind, fresh boot) also left the sign at
0 px difference -- a measurement with the same timing limitation. A click there starts nothing visible
within 3 s, and the guest then hides the pointer -- so the click *reaches* the
game, but the sign neither highlights on hover nor acts on that single click.

So the engine paints a state the original never shows (or so it looked), and
the first suspect is the frame index: on a tag-0x05 rebind the engine advances
the object's type-15 frame (0 -> 1), while the original evidently keeps drawing
frame 0. The next experiment is cheap now that the tooling exists: capture the
*held* state at a point the original does react to (once one is known), and
read `S_039`'s frame handling in JUNGS01 (`1000:45b2` / `4b16`) to see whether
it keeps `obj+0x46` or resets it. **Both were done the same day -- see below:
the sign does go orange, and the frame rule was never the cause.**

**Follow-up, same day: the suspect is dead, and the orange is a burst.**
`S_039`'s frame handling is one routine, `FUN_1000_6364` (contract in
`findings/descriptor_bank.md` §8). It is now ported exactly (kind 1's frame
restarts on `first`, kind 15's window is `[+4,+6]`, and a window whose
endpoints are not frames of the object's bank is rejected outright), and the
menu is unchanged: `oracle_menu` still measures 95.53 / 95.73 / 96.60 % (the
same numbers as before the change), with byte-identical frames for all 13
containers at tick 30. So the frame rule was never what made the sign orange.
The chain that does is the shipped content's own: JUNGMAIN `res62` ends with
`111(64)` (register `res64` as the mouse-over handler), `res64` is
`switch (v13fe) { IF v13ff 65 = v13fe else 66 = v13fe }` (i.e. it runs *the
hovered object's own script* through tag 0x41 with arg1 = 1/0), and the enter
arm rebinds the object to behaviour `res105` = kind 1 `[0,1]`, interval
333 ms. The sign's bank `res123` holds **two** frames (0x8b4b blue, 0x8b4c
orange), so the count gate passes and frame 1 is exactly what the scripts ask
for. The original's `35cc` steps on the first tick after
the rebind too (a zeroed deadline is already due), so a *transient* orange is
the faithful reading of the engine's behaviour, not a divergence.

Measured how transient (2026-12-07, `jg_dump_frame --mouse 483,131` vs the
same frame unparked, pixel diff inside (441,99)-(527,162)): 0 at tick 0,
**937 px at ticks 10-20**, 0 at 25-40, **937 px again at 50-60**, 0 at 70-200.
The object's frame goes 1 -> 0 -> 1 -> 0 over that span, i.e. two sub-second
bursts. A capture protocol that starts seconds after the pointer arrives (the
pin sweep plus the closed-loop probes take longer than that) cannot see them,
so the earlier "the original never highlights" result is **not yet evidence**.

**The oracle says the burst is real (2026-12-07, same day).** Measured with
`tools/oracle_mouse.py probe X Y --box L,T,R,B [--blind]`, which pins away from
the target, waits for the box to settle, captures a baseline, then makes the
move and captures raws back-to-back from the same process -- no gap between the
last move event and the first capture, which is what the earlier protocol got
wrong. On a fresh boot the guest draws no cursor, so the pointer is placed
blind (pin to the corner with 200 x (-25,-25), then one scaled move). Diff
inside the sign box, cursor pixels masked:

| t after the pointer lands | sign box |
|---|---|
| 0.00 - 0.16 s | unchanged (blue) |
| 0.16 - 0.47 s | 53 px at (484,132)-(495,151) -- **the cursor glyph itself** |
| **0.47 - 0.69 s** | **937 px over (441,99)-(525,160) -- the orange sign; the crop is unmistakable** |
| 0.70 s - 4.0 s | back to blue; only the cursor's 53 px remain |

A later run with the probe, on a menu that had cycled back to the painted
phase, saw **two** bursts 0.67 s apart (973 px at +1.12 s, blue again at
+1.47 s, 937/973 px at +1.79 s) and a 605-px intermediate frame between them --
so the two-burst shape the engine shows is the original's shape too, and the
earlier "the original never shows it" was purely a sampling artifact.

**Phase matters.** The menu's idle animation periodically rolls the signs up
(a later capture shows every sign blank and Timon and Pumbaa walking across;
the signs come back some ten seconds later). A probe run during that phase
measures nothing at all -- pointer moves included -- so any hover/click
measurement has to check that the sign is painted in the baseline, not just
that the box is stable.

Where that leaves the two halves:

- The *period* agrees; the *start* does not, and should not be expected to.
  The engine's first burst begins on the first animate tick after the mouse is
  set (orange at ticks 5-20 = 80-320 ms, blue at 25-40, orange again at
  50-60), while the original's first burst was seen at 0.47 s, 1.1 s, 1.75 s
  and once 8.8 s after the move -- the guest's input/pump latency, not a game
  difference. So there is nothing to reconcile in the port here; the hover
  schedule is closed.
- **The click works, on one press-release** -- but only if the input pipeline
  has drained first. Pin, wait 12 s, move the pointer onto the sign, wait
  12 s, then *one* click: the screen changes 307k pixels at +4.8 s and lands in
  the **Slingshooter jungle scene**. The earlier "a click starts nothing" (and
  the "it needs a second click" reading of the 60 s pair) were input-latency
  artifacts: the guest drains a replay slowly -- one hover enter was measured
  8.8 s late -- so a click sent a fraction of a second after a 200-event pin
  sweep can be coalesced or delivered after the state it needed. Protocol for
  any future click test: **move, drain ~10-12 s, then click, then watch ~10 s**
  (the transition itself takes ~4.8 s).
  The chain is confirmed in the engine too: `jg_dump_frame --click 483,131:5`
  posts one event and runs res575 -> res576 -> res11 -> res63 -> res552 ->
  res551, the same scripts; what the port cannot do yet is the *transition*
  (loading JUNGSHOT.BIN), which is a Phase 3 item, not a click-path bug.
- The **hover loop**, measured over 6 s with the probe: orange ~0.33 s, blue
  ~0.33 s, period ~0.66 s, repeating for as long as the pointer stays on the
  sign. That is exactly JUNGMAIN res105 -- kind 1 `[0,1]` with interval 333 ms
  followed by kind 6 `{0,0,back 0}`, an unbounded loop -- and exactly what the
  engine does (`test_behaviour_kind6_loop`). The earlier "one flash then blue"
  and "orange persists after a click" notes were both single-sample reads of
  this loop.

The sprite path `FUN_1008_23c8` also *drags* the hit object by the pointer
delta (`S_051` -> `FUN_1000_37ca` relative, last-hit point in
`DS:0x10AE/0x10B0`), yet the sign does not shift when the pointer lands on it.
Either the drag is gated somewhere unread so far, or the pointer's first hit
arrives with a delta the object's own behaviour undoes; the engine does not
port the drag (`findings/input_path_p3.md` §6.1 is the related decode). Note
that on the very first hit `DS:0x10AE/0x10B0` are still zero, so a naive port
would throw the sign 483 px right and 131 px down -- do not add it without
settling that.

### How to inspect the guest while the *game* runs (2026-12-07, corrected)


The first measurement here blamed the wrong thing, so the correction matters
more than the original note.

**Single reads work.** With the game at the menu,
`GET /api/v1/memory/<flat>/<len>` answers in ~6 ms (32 bytes at `0x100000`,
`cpu/state`, `script/status` all fine). What wedges the emulation thread is
the *bulk* call: `POST /api/v1/memory/search` over a multi-megabyte range never
returned, and every request after it -- memory, `cpu/state`, `script/*` --
then times out while `/status` and `/video/frame/info` keep answering. A cold
boot is the only recovery. So: small reads yes, `memory/search` no.

**The segment route is real mode, not protected mode.**
`GET /memory/607/5440/2` returns exactly the bytes at linear `607*16 + 0x1540
= 15152` (verified against the flat route), so a Win16 *selector* is silently
treated as a real-mode paragraph. `cpu/state` exposes selector numbers only
(`cs=40 ds=48`, or `cs=279 ds=607` depending on which VM is scheduled) with no
base/limit, and `dosbox/info` reports `"debugger": false`, so there is no
LDT/GDT route either.

**Consequence.** Win16 selector-addressed state -- the script variables at
`DS:0x151E`, i.e. exactly what "what advances `v0011`" needs
(`findings/behaviour_records.md` §14) -- is not reachable from outside the
emulator on this build, even though linear memory is readable. Reaching it
would need either a DGROUP-base leak (a debugger-enabled engine, DOSBox-X, or
an engine API that reports descriptor bases) or a byte-pattern anchor inside
the app's DGROUP that is known *before* it is overwritten. The one such anchor
this analysis produced -- the 10 s idle timer's entry, `interval=10000`,
`slot=0`, `uid=0x8ADD`, `flags=0` at `DS:0x55F1` -- is one-shot and the poll
*removes* the entry when it fires, so it only exists for the first 10 s of the
menu, and the client has to find the whole table before then. Not attempted.

### The live object table (2026-12-08)

`tools/oracle_objects.py` answers "what objects does the scene hold right now?"
against the running guest. `S_001(ctx)` (JUNGS01 `1000:0024`) walks a 64 KB
context segment: `ctx+0` cursor, `ctx+2` end, `ctx+4` list base (u16 object
offsets), `ctx+0x87C` count, `ctx+0x882` frame counter, and `ctx+0x462` the
256x4 palette S_005 wrote (pixel value v -> container entry v-10).

Finding `ctx` is the interesting part: it is a Win16 segment with no base the
API reports, but it lives in the **first megabyte** (linear `~0x6C0CA` here),
so the **Lua sandbox** reaches it, and the active container palette at
`ctx+0x462` is a 16-byte signature. The tool loads one Lua script that scans
0..1 MB in 64 KB `dosbox.mem_read` chunks, validates candidates against the
header fields, then snapshots (and can `--watch`) the count and the list.

The wedge warning is confirmed and sharper than before: **one 64 KB REST read
while the menu animates never completes** and from then on every
emulation-thread request (`memory`, `cpu/state`, `script/*`, even
`input/sequence`) times out while `/status` and `/video/frame` keep answering;
only a cold boot recovers. Small reads had worked on a static screen (the
rules card), so it is load-dependent -- use the Lua route for anything while
the game runs, and keep REST reads tiny if you must.

Measured with it: the Bug Drop card assembly does not exist during the
pre-roll and is created at the reveal -- `findings/bugdrop_intro_timeline.md`
section 11.

### How to inspect the guest while it is in graphics mode (no app running)

The `2026-12-07` note that "the memory route hangs under a graphics load" is
too coarse; what actually happens is:

- `GET /api/v1/memory/<offset>/<len>` and `GET /api/v1/io/port` execute
  between CPU steps, so they work in a DOS text mode and *usually* in a
  Windows session -- but a read of the **VGA window** (`0xA0000`…`0xBFFFF`)
  can wedge the emulation thread for good: every later request (including
  `cpu/state`, `script/*`) then times out, while `/status` and
  `/video/frame` keep answering. Recover by cold-booting the instance; there
  is no API-level "reset" for it.
- **Use the Lua sandbox for guest memory.** `POST /api/v1/script/load` +
  `POST /api/v1/script/start` with `dosbox.mem_read(segment, offset, length)`
  runs *on* the emulation thread and is reliable: it read `A000:0000`
  (16-bit segment, so ≤ 1 MB + 64 KB) and `0:0` while Windows ran, and gave
  the `0xFF` window above. `dosbox.output` takes the results back out.
  The instruction budget is small -- count bytes with `select(2,
  d:gsub("%z", ""))`, not a per-pixel Lua loop (that hits "instruction limit
  exceeded").
- **The DAC is readable/writable through the REST I/O endpoint.** Set the read
  index with a byte write to `0x3C7`, the write index with `0x3C8`, and read
  `0x3C9` three times per entry; writing entry 0 red made the bottom 120 rows
  red, which is how the "visible bytes are index 0" claim above was proven.
  The guest rewrites the DAC constantly, so a full 256-entry ramp survives
  only if written in one burst (`tools/` note: 768 writes take ~2.4 s).

These three techniques are what any future oracle debugging should start
from; `smoke` is the guard that keeps an engine regression from being
mistaken for a driver fault.

## The palette, proven exactly

The captured frame is 640x480 8bpp VESA, delivered as BGRX32. Reconstruction
that explains **100.00% of 307,200 pixels, 208 distinct indices**:

```
rgb(i) = round(((palette[i] >> 2) * 255) / 63)      per channel
```

i.e. the container palette (slot 6, 4-byte entries, 232 entries) truncated to
a 6-bit DAC and expanded with rounding. Consequences:

- **`PALETTE_BASE = 10` is confirmed by observation**, not just by reading
  code: every pixel maps back to a container entry with no leftover.
- The other two candidate expansions are refuted on this content:
  floor-expand explains 36.87%, bit-replication (`(v<<2)|(v>>4)`) 65.54%,
  round-up-to-6-bit 54.71%. Keep the rounding rule in any comparison tool.
- Because the mapping is bijective here (no duplicate colours), the reference
  frame can be **recovered as palette indices** — that is the form to diff
  against `jg_scene_render`, which draws indices. No RGB round-trip needed.

**Re-captured 2026-12-04** from the still-running instance (the earlier
artefacts had been lost): `JUNGMAIN_menu.png` md5 `7f147f10565bb336f34fc1f05408889d`,
`JUNGMAIN_menu.raw.bin` md5 `f2022ceb60e1ab80b9cfb2e03d3de62f`, and
`JUNGMAIN_menu_nocursor.raw.bin` md5 `5c7495f4b20eac7b2b120ebb18af9780` (the
Window cursor paints 73 white pixels; they are masked to black). Against this
capture the engine scores 285,351 / 300,960 = 94.8 % exact at tick 0 and
95.3 % at tick 22, coverage 100.1 %. The reference's warthog is res579 frames
113 + 116 (`findings/behaviour_records.md` §8), not the earlier capture's
res1004 frame 12.

Reference artefacts (outside the repo): `JUNGMAIN_menu.png` (640x480 RGB,
md5 `6cc554ccdec59fe459650fe76718f90f`), `JUNGMAIN_menu.raw.bin` (BGRX32,
pitch 2560), `…info.json` (`bios_mode 257`, VESA, 256-colour),
`…text.json` (`is_text_mode: false`).

## First diff: the engine reproduces 10.7% of the menu

Same container, same 640x480, `jg_scene_run_main` + render, indices vs
reference indices:

| metric | engine | original |
|---|---|---|
| non-black pixels | 32,864 (10.7%) | 300,569 |
| distinct palette entries | 129 | 208 |
| entries also used by the original | 122 / 128 (95%) | — |
| 80x80 tiles with <10% of the original's coverage | **36 of 48** | — |

The 95% index overlap says the *palette and the sprites are right*; the
coverage says the *layout* is not. Visually the engine painted a corner
fragment: part of the Options/Score panel and the Bug Drop sign, plus foliage,
everything else black. The cause turned out not to be missing move records
(JUNGMAIN has none) but the missing **centred world origin** and the tag-0x06
**playfield backdrop**; see `findings/scene_viewport.md`. The intro does not
arrange the menu.

So the menu is now a concrete, measurable target rather than a guess, and the
next layout work can be driven by "which tile still differs".

## The in-repo harness

`tools/compare_frames.py` automates the diff above; `engine/tools/dump_frame.c`
(built as `jg_dump_frame`) is its headless engine side. No SDL needed.

```
cmake -S engine -B build
cmake --build build --target jg_dump_frame
python3 tools/compare_frames.py \
    --container JUNGLE/JUNGMAIN.BIN \
    --reference /tmp/winbox/JUNGMAIN_menu.raw.bin \
    --diff-png /tmp/menu_diff.png --json /tmp/menu_diff.json
```

It accepts the API's raw body (`*.raw.bin`, 15-byte header + BGRX32) or a PNG,
recovers reference palette indices through the proven expansion, runs
`jg_dump_frame` with optional `--ticks`/`--tick-ms`/`--mouse`, and reports
non-black coverage, exact positional agreement, palette-entry overlap, the
indices one side never paints, and a per-tile (default 80x80) layout report
worst-first. `--diff-png` writes grey = agree-on-content, dimmed = missing,
red = wrong index, green = engine-only. `--engine-frame` skips the engine run.

**Black is normalised to index 0 on both sides.** Reserved DAC slots 0..9 and
any container entry that expands to `(0,0,0)` all capture as RGB black, and the
API does not expose the guest's index. In the JUNGMAIN palette one entry (194)
is black, and the reference frame contains 6,631 such pixels; the engine paints
3,911 pixels with it (3,898 of them over reference content). Counting on-screen
black as unpainted is the honest comparison, and it is why the harness says

| metric | first diff | + viewport | + backdrop | + create gate | + 100 ticks | original |
|---|---|---|---|---|---|---|
| non-black (screen) | 28,953 (9.4%) | 76,198 (24.8%) | 301,905 (98.3%) | 301,217 (98.1%) | 301,220 (98.1%) | 300,569 (97.8%) |
| coverage | 9.6% | 25.4% | 100.4% | 100.2% | 100.2% | — |
| exact positional match | 272 | 10,412 | 223,681 | 279,647 | **283,158** | — |
| match of reference paint | 0.1% | 3.5% | 74.4% | 93.0% | **94.2%** | — |
| palette entries / shared | 127 / 121 (95.3%) | 128 / 128 (100%) | 193 / 193 | 199 / 199 | 200 / 200 | 207 |
| 80x80 tiles <10% covered | 36 / 48 | 24 / 48 | 0 / 48 | 0 / 48 | 0 / 48 | — |

The earlier raw-index 10.7% counted 3,911 black-aliased engine pixels as
painted; `--keep-black-indices` reproduces that view.

**The viewport and the tag-0x06 backdrop are now on by default.**
`jg_dump_frame` sets the viewport from `--w/--h` exactly like the player;
`--no-viewport` reproduces the "first diff" column and `--ticks N` drives the
animations. Two corrections to the story above:

- **There is no multi-container resource pool.** The game has exactly one
  `.BIN` open at the menu (`/proc/<dosbox>/fd`), JUNGMAIN's own 640x480 page
  flipped vertically reproduces 87.85% of the frame, and the cross-container
  "matches" were upside-down/sparse-sampling artefacts (`tools/render7l.py`
  decodes in storage order; the engine and the screen are top-down).
- **The PAUSE sign is a creation failure, not a hide.** Type-15 payload
  `+0x0C` is the initial-sprite uid; JUNGMAIN's pause object names `0xFFFF`,
  which resolves out of range, so the original's `S_009` fails and the object
  is never created. The engine now applies the same gate.

The residual 5.8% is animation phase: at 100 ticks the menu settles at 94.2%,
and the diff is scattered moving sprites (birds, logs, branches, the Pumbaa
figure, the BURPER lettering). `findings/scene_viewport.md` has the model,
the evidence and the per-stage numbers; a gated corpus test is still deferred
until the animation clocks are pinned.

## The player under Xvfb (2026-12-08)

Everything above measures `jg_dump_frame`, which renders the engine with no
window. The *shipped* path is `build/jungle <scene>` (`engine/src/main.c`):
SDL3 window + texture, `jg_palette_build`'s LUT, the audio pump, and scene
switching. None of that was tested, and a broken LUT or present path would be
invisible to the oracle gate.

`tools/player_shot.py` closes that: it starts a private **Xvfb** display sized
exactly 640x480x24 at 96 dpi, runs the player on it, grabs the window with
ImageMagick's `import`, and inverts the RGB back to palette indices -- the same
W*H byte layout `jg_scene_render` writes, so the result goes straight into
`compare_frames.py --engine-frame`.

```
python3 tools/player_shot.py --scene JUNGMAIN.BIN --ms 1200 --compare
python3 tools/compare_frames.py --container JUNGMAIN.BIN \
    --reference ~/.cache/jungle-oracle/refs/JUNGMAIN_menu_000.raw.bin \
    --engine-frame /tmp/player.raw
```

Two things to know:

* **The palette inversion is the raw one, not the DAC's.** `jg_palette_build`
  maps index i to container entry i-10 verbatim (8-bit) and 0..9 to
  transparent black. The device's capture is `expand6(v >> 2)`, so
  `compare_frames.py`'s model applies to *device* frames; a player screenshot
  must be inverted with the container palette as-is. The tool does exactly
  that and reports any colour it cannot place (JUNGMAIN: 0 unexplained).
* **The player's tick is wall-clock**, so the grabbable frame is at an unknown
  tick. `--compare` searches a +-window for the best `jg_dump_frame` tick; the
  agreement is what is asserted, not the tick.

Measured 2026-12-08 (JUNGMAIN, 1200 ms, SDL3 on Xvfb, audio driver dummy):

| comparison | result |
|---|---|
| best `jg_dump_frame` tick in +-250 ms | **98.43 %** exact at tick 79 (302,362/307,200) |
| device `JUNGMAIN_menu_000` (no phase search) | **96.0 %** of reference paint |
| device `JUNGMAIN_menu_001` / `_002` | 95.7 % / 95.5 % |

The ~1.6% against the headless renderer is animation phase (the capture lands
between ticks); the rest against the device is the same residual the oracle
gate measures. `ctest player_gate` runs the first row and requires >= 95%;
it exits 77 when Xvfb, `import`, Pillow, the SDL player or `JUNGLE_DATA` are
missing, like the other corpus gates.

Window scaling is part of the test: on a display that is not 640x480 SDL3
scales the 640x480 window up (the first Xvfb grab, 800x600, came back at 1.25x
with thousands of interpolated colours), which is why the tool pins the
display size and rejects a screenshot that is not 640x480.

## Reproducing

```
SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy \
  ~/.local/opt/dosbox-automation/dosbox-automation -conf <conf> &
# read $token, then:
curl -H "Authorization: Bearer $token" -H "X-Client: mcp" \
     http://127.0.0.1:8387/api/v1/video/frame > frame.bin
curl … /api/v1/video/frame/info        # width/height/pitch/format
```


## 2026-12-04 (later): the capture is a moving target

The reference frame is one moment of a *running* animation. Six captures
350 ms apart show Pumbaa walking left with a changing tail, and two captures
an hour apart put him at (446,326) and then (166,405) — the menu's idle
sequence moves him. Consequences measured against the same engine build:

| reference | engine tick | exact match |
|---|---|---|
| 08:32 capture | 0 | 94.97 % |
| 08:32 capture | 22 | 94.39 % |
| 09:52 capture (pointer parked at 160,240) | 0 | 95.04 % |
| 09:52 capture | 22 | 95.10 % |
| 09:52 capture | **110** | **96.60 %** |

So a fixed tick mixes "is the shape right" with "what phase was the capture
at". The gate now has three cases: the load state, tick 22, and a **best-phase
sweep** (ticks 0..120 step 5, best wins) whose floor is 0.960. The fixed-tick
cases still pin the load frame; the sweep measures the animation.

### Capture recipe additions

1. **Park the pointer and record where.** The menu's hover state follows it.
   Sweep past a corner first (`x_rel:-4000, y_rel:-4000` pins the pointer to
   the top-left) and then move by the wanted offset; a capture taken with the
   pointer at (160,240) is the current reference. Tell the gate with
   `JUNGLE_ORACLE_MOUSE=160,240`.
2. **Mask the Windows cursor** (73 white pixels in an unparked capture):
   replace `(255,255,255)` BGRX with black in a copy — the committed recipe
   does that only when needed (the parked capture had none).
3. **Prefer a fresh boot for phase-sensitive work** (relaunch, capture the
   first second), or compare with the best-phase sweep rather than a fixed
   tick.

Current reference: `/tmp/winbox/jungle/JUNGMAIN_menu.raw.bin`
(`f2022ceb60e1ab80b9cfb2e03d3de62f`) and its cursor-free variant
(`5c7495f4b20eac7b2b120ebb18af9780`); the 09:52 neutral-mouse capture is
`/tmp/ref_center_nc.raw.bin` (outside the repo, as always).


## 2026-12-04: a fresh boot does not sharpen the phase — the walk path is the residual

Relaunched the game (`Alt+F4`, Program Manager → Run `c:\jungle\jungle.exe`),
parked the pointer at (160,240), waited out the intro and captured a **burst of
12 frames 300 ms apart** as the menu settled. Matching every frame against
every engine tick 0..120 step 10 gives a plateau, not a peak:

```
best pair: fresh8 x tick 120 = 96.51 %   (worst pair 94.12 %)
```

So the residual is not a phase offset that a lucky tick removes. The clusters
at the best pair (7,218 px total) name the actual defects:

| cluster | px | what |
|---|---|---|
| (160,382)-(236,459) 77x78 | **2,126** | the warthog |
| (334,234)-(395,300) 62x67 | 1,655 | the frog composite |
| (190,133)-(249,215) 60x83 | 1,041 | the waterfall (res71 frames) |
| (50,0)-(90,25), (241,138)-(273,176) | 577 + 577 | signs / foliage |
| (219,255)-(284,283) | 475 | the waterfall's lower sprites |

The warthog is again the largest single item, and the trace shows **why**: the
engine's object `0x8D12` reaches behaviour 599 (`res579` frame 112, box
(418,360)-(445,386)) for exactly one tick at t=174 and then rebinds to
res1004 + behaviour 1005 (the `res559` case-599 branch, because `v0024` is
1005). The reference instead shows a ~77x78 warthog at **(160,382)-(236,459)**
— a *different* window of the same bank (`res709`-ish, the 603 window) at a
**different anchor**: the engine paints that window at (115,216)-(184,319).
So the walk *path* (the object's anchor movement) differs, not just the phase:
roughly 120 px vertically at the same window.

Next fidelity work is therefore the warthog's **anchor path** — which kind
moves `0x8D12` and with what step (the behaviours' kind 9/10/12 records and
the movers' timing) — rather than more phase hunting. The static leftovers
(frog 1.7 k, waterfall 1.0 k) are second.

## The guest's wave driver — audio works now (2026-12-08)

The L2 audio lane was blocked by a guest configuration, not by the game: the
image ships MMSYSTEM but **no wave device**. `SYSTEM.INI` had
`sound.drv=mmsound.drv` and `[drivers] timer=timer.drv / midimapper=midimap.drv`
only, so every `waveOut*` call failed and the mixer output never reached the
emulated DAC. Measured before the fix: an 18 s menu capture was **-91 dBFS on
every sample** (digital silence, exactly the finding from 2026-12-07).

The fix is in the Windows 3.1 media the image was installed from. `SETUP.INF`
1113 says it:

```
soundblaster = 3:sndblst.drv, "Wave,MIDI", "Creative Labs Sound Blaster 1.0", 3:vsbd.386,, msadlib
```

i.e. the stock Microsoft Sound Blaster driver, present as `C:\W31\SNDBLST.DR_`.
Expanding it needs care: this file uses a **14-byte SZDD header** (signature,
mode `A`, one extra byte, then the u32 size), not the documented 13, so
`tools/mssexpand.py` detects which header the size field and the `MZ` result
agree on. Then:

```ini
[drivers]
wave=sndblst.drv
midi=sndblst.drv
aux=sndblst.drv

[sndblst.drv]
port=220
int=7
dmachannel=1
```

(`port`/`int`/`dmachannel` are the driver's own key names, from its string
table; 220h/IRQ7/DMA1 is what DOSBox's `sbtype=sb16` answers on, and the SB 1.0
driver only needs the 8-bit channel.) `tools/oracle.sh snd` does all of it
offline, keeps `SYSTEM.INI.nosnd` as the revert path, and verifies both lines.

**Measured after a cold boot** (`POST capture/audio/start` → `stop`; the capture
is `pcm_s16le 48 kHz stereo`):

| capture | length | mean | max |
|---|---|---|---|
| menu only, driver installed | 15 s | -39.7 dBFS | **-16.7 dBFS** |
| whole run (boot → intro → menu) | 224 s | -26.2 dBFS | **-6.0 dBFS** |
| menu only, no wave device | 18 s | -91.0 dBFS | -91.0 dBFS |

The per-500 ms RMS of the 15 s menu capture is a quiet bed near -48 dBFS with a
swell to -30 dBFS at 9.5-11.5 s, i.e. structured content (an animation/menu
cue), not noise. So the oracle now carries the game's mixer output and L2's
"verify against DOSBox audio captures" can start: capture, decode, and diff
against the port's mixer.
