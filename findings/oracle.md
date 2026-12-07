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
and no `[display]` key changes that. The remaining routes, cheapest first:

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

### How to inspect the guest while the *game* runs (2026-12-07, later)

Everything in the next section was measured with Windows up but no Win16 app
running. With `JUNGLE.EXE` actually executing in its graphics session the
whole memory family is dead: a `POST /api/v1/memory/search` over
`0x100000..0x400000`, a flat `GET /api/v1/memory/1048576/32` and the segment
form `GET /api/v1/memory/607/5440/2` (DS, a live Win16 selector) all time out
with no bytes, and from then on **`cpu/state` and `script/status` time out too**
while `/status` and `/video/frame/info` keep answering instantly. The emulation
thread is wedged; a cold boot (`oracle.sh reboot`) is the only recovery, and the
first timed-out request is the one that did it, so retrying does not help.

Consequence for analysis: **no live script-variable trace is possible on this
engine build.** Any question that needs the original's `DS:0x151E` table while
the game runs (e.g. "what advances `v0011`", `findings/behaviour_records.md`
§14) is blocked behind B6, not behind more script reading. `dosbox/info`
reports `"debugger": false`, so there is no breakpoint route either.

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
