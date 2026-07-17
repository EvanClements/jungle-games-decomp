# Jungle Games Decompilation — Project Notes

*Living document. Update as findings land. Started 2026-07-06.*
*Quick status board / checklist: see TODO.md.*

## What this is

Reverse engineering of **Disney's Timon & Pumbaa's Jungle Games** (7th Level, 1995;
Windows 3.1, 16-bit) with the end goal of a **clean, portable rewrite in modern C + SDL**.

The shipped game lives in `JUNGLE/`. It is built on 7th Level's in-house engine
(the EXE identifies itself as "Runtime Player 1.2 (C) Copyright 1995 7th Level, Inc.").

## Findings

### Original toolchain — CONFIRMED

The game was built with **16-bit Microsoft Visual C++ 1.0** (C/C++ 8.00,
Segmented Executable Linker 5.50), **not** Borland C++ 4.5 as first suspected.
Verified empirically by building test programs under DOSBox and comparing binaries.

Evidence:

| Fingerprint | Game binaries | Notes |
|---|---|---|
| NE header linker stamp | 5.50 | = MS Segmented Linker 5.50 (VC++ 1.0). Our VC1.0 test build reproduces it exactly; VC1.52c stamps 5.60 |
| CRT error table | `R6000`–`R6021` strings | Microsoft crt0msg, statically linked; byte-identical to our VC1.0/VC1.52c builds |
| FP emulation | imports `WIN87EM` | Microsoft's FP emulator DLL (Borland used its own) |
| Entry code | `33 ed 55 9a ...` | MSC Win16 crt0; matches VC1.0 **medium/large-model** crt0 byte-for-byte (see below) |
| Borland artifacts | none | zero Borland RTL strings anywhere |

Additional detail:

- **Memory model: medium or large (far code).** JUNGLE.EXE's crt0 uses far calls
  (`9a`) on its exit paths; matches our `/AM` and `/AL` builds exactly
  (jump displacements `74 ec` / `72 e2`), not `/AS`.
- **UNINSTAL.EXE stamps 5.60** → built with VC++ 1.5x (LINK 5.60), separate from the game.
- Compile flags to start from when matching: `/AM /GA /Ox` (model TBD medium vs large).

### Shipped binaries (`JUNGLE/`)

| File(s) | Role |
|---|---|
| `JUNGLE.EXE` | 7th Level "Runtime Player 1.2" — engine host (116 KB) |
| `JUNGU01.DLL` | Utils Library 1.2 — has the CRT + WIN87EM; other DLLs import it |
| `JUNGA01.DLL` | Audio Library 2.2 |
| `JUNGS01.DLL` | Sprite Library 1.2 |
| `JUNGR01.DLL` | Resource Library 1.2 |
| `JUNG*.BIN` (12 files, ~60 MB) | Scene containers, 7th Level `7L` format — **structure decoded, see below**. One per scene/minigame: MAIN, INT1/INT2 (intros), OPTS, SCOR, CRED, PRTY + minigames HIPP (Hippo Hop), BUGD (Bug Drop), BURP (Burper), PINB (Pinball), SHOT (Slingshooter) |
| `JUNGLE.DIB` | splash bitmap |
| `HYENA.TTF/.FOT` | game font |
| `UNINSTAL.EXE`, `README.ICO` | installer leftovers |

All five game binaries: Windows 3.1 NE format, GUI, imports limited to
KERNEL/USER/GDI/MMSYSTEM/TOOLHELP + each other. No version resources.

### Build environment (working, in `MS/`)

- **`MS/vc10pro/MSVC10P/`** — VC++ 1.0 **Professional**, reassembled from 20 floppy
  images (SZDD-expanded). Has the optimizing backend (`C23216.EXE`). **This is the
  matching toolchain.**
- `MS/vc10/MSVC10/` — VC++ 1.0 Standard (14 disks). Quick backend (`Q23.EXE`) only;
  superseded by Pro.
- `MS/vc152c/iso/MSVC15/` — VC++ 1.52c, runs directly from ISO tree. Wrong linker
  stamp (5.60) for the game, but useful as a second compiler for sanity checks.
- `MS/vc10nt/` — VC++ 1.0 for Windows NT. 32-bit only, cannot target Win16. Dead end.
- Test builds + working invocations: `MS/test/` (1.52c), `MS/test10/` (1.0 Std),
  `MS/test10p/` (1.0 Pro).

Recipe (headless DOSBox; dosbox is installed, wine cannot run Win16 here):

```
# dosbox conf: [cpu] core=dynamic, cycles=max; [dosbox] memsize=63
# autoexec:
mount c <...>/MS
SET PATH=C:\VC10PRO\MSVC10P\BIN
SET INCLUDE=C:\VC10PRO\MSVC10P\INCLUDE
SET LIB=C:\VC10PRO\MSVC10P\LIB
cl /nologo /AM /GA /Ox /c FILE.C
LINK /NOI /NOD /BATCH FILE.OBJ,FILE.EXE,NUL,MLIBCW+MLIBFPW+WIN87EM+LIBW+NOQWIN,FILE.DEF
```

Gotchas: no VC1.0 disk ships the combined libs (`SLIBCEW` etc.) — SETUP created them
at install time from model + math + WIN87EM libs, hence the explicit lib list.
`NOQWIN.LIB` satisfies the crt0's QuickWin stubs. Always pass `/BATCH` or LINK
hangs on an interactive prompt under DOSBox. Run dosbox with `SDL_VIDEODRIVER=dummy`.

### 7L container format (decoded 2026-07-06; parser: `tools/parse7l.py`)

Each `.BIN` is one scene: a header, a flat resource heap, then metadata sections
at the end. Layout (all little-endian):

```
0x000  "7L", u16 version (0x011E in all files), u32 = 2
0x054  u32 = 2
0x060  u32 directory size (duplicates slot 5's size)
0x0BE  9 x {u32 file_offset, u32 size} section slots, in file order:
       [0] resource index  [3] small table (TBD, not always present)
       [4] name table      [5] directory/command stream   [6] palette
0x110  resource heap start
```

- **Resource index**: N × `{u16 type, u32 offset, u32 size}`; offsets relative to
  0x110; entries are contiguous and end exactly at the index's own position.
  Confirmed on all 12 files (279 resources in OPTS … 7,110 in HIPP).
- **Name table**: NUL-separated strings — WIN.INI profile keys
  (`Timon and Pumbaa's Jungle Games.HippoHop`), printf formats, key names.
  (This table is also where the game title is spelled out.)
- **Palette**: `{u8 r,g,b,0}` × ~236 entries (256 minus the 20 Windows system
  colors — classic Win3.1 palette discipline). Per-scene palettes.
- **Directory/command stream**: tagged records — **framing SOLVED 2026-07-16**
  by decoding the engine's own record-size routine (JUNGLE.EXE `0xD478`, see
  "Command-stream architecture" below). Per-tag sizes are in `tools/7l.ksy`
  and `tools/parse7l.py` (`RECORD_SIZES` / `record_size()`;
  `parse7l.py dir FILE.BIN` walks a stream). Record *semantics* (what each
  tag does) remain the open item.
- **Resource types** observed: **1** = RLE sprites — **fully decoded and
  verified** (118/118 sprites in OPTS render clean; see below);
  **7** = large high-entropy blobs (audio, likely compressed/ADPCM);
  **14** = misc structs (resource #0 is always a scene descriptor w/ dimensions,
  e.g. 800×600 for credits); **9/10/13/15** = small-alphabet byte streams
  (text in custom encoding, or sequence data — TBD); 4/11/16 appear only in
  minigame files.

### Sprite format (type 1) — SOLVED (tools/render7l.py, spec in tools/7l.ksy)

Sprite objects may start mid-chunk and span consecutive index chunks
(reassemble the stream before parsing). Layout:

```
20-byte header: u16 0x0014, u16 width, u16 dest_stride, u16 count,
                u16 flags=0x8000, i16 hot_x, i16 hot_y, u16 uid, u32 0
count × u16   : cumulative row-end offsets, stored in REVERSE row order,
                relative to table start (last entry == table size).
                Stored rows = count − 1.
row data      : RLE per row; every row decodes to exactly `width` px:
                  0x00        end of row (2nd consecutive 00 = end sprite)
                  0x01..0x7F  run: c copies of next byte
                  0x80..0xFE  literal run of (0xFF − c) bytes
                  0xFF NN     literal run of NN bytes
                Transparent = runs of pixel 0.
```

**Grammar verified against the original engine decoder** — JUNGR01.DLL file
offset 0xBC0 (reached via `RESEXPANDBITMAP` → dispatcher at 0x1D5A → stream
reader 0xCAA): every branch matches (`xor cl,0xFF` for literal counts, 0xFF
escape → explicit count byte, `rep stosw` runs). The header's third word is
the **destination stride** (decoder adds `stride − width` per row end), and
flags bit 15 means "compressed" — the engine expands sprites in place and
clears the bit (decompress-once cache).

The sprite `uid` fields ascend across the container and are the IDs the
directory/script stream references.

### Command-stream architecture (decoded 2026-07-16)

How JUNGLE.EXE consumes the directory/command stream — all addresses are
file offsets in JUNGLE.EXE (rizin maps NE at raw file offsets, `va:false`):

- **`0xD478` = RecordSize(record far\*)**: reads the record's leading u16 tag,
  119-case jump table (table at file `0xD494`), returns total record size.
  Variable tags: 0x01 → `(byte[5]+3)*2`; 0x4C → u16 at +2; 0x4D → u16 at +4.
  Unknown/compound tags (0x4E, 0x59, 0x4A, 0x4F, …) return 0 = "stop".
  Full size table transcribed into `tools/7l.ksy` + `tools/parse7l.py`.
  Verified against all 12 .BINs: every size matches observed record
  boundaries. (Note: a *linear* walk covers small streams nearly fully
  (CRED 94%) but only the head of large ones — most of a big stream is the
  per-UID sub-stream heap plus variable-size records like 0x2B whose length
  only the executor's handler computes; correct full parsing needs the
  descriptor/index model, not a flat scan.)
- **Sub-stream model**: the stream is not one flat script. Each **UID** maps
  to an 8-byte descriptor `{far ptr, u16 len}` = one records sub-stream.
  UID classification (recurring idiom): `< 0x13FE` → table `DS:0x151E`;
  `0x13FE..0x159E` → reversed table at `DS:0x27FC`; `> 0x159E` → `+0x7531`.
  Descriptor fetch via `0x784A` (handle → slot in banked 8-byte-entry arrays
  at `DS:0x10A4/0x10A6`, bank = handle/0x1FBD).
- **`0xD6FE`** counts records in a UID's sub-stream (loop: RecordSize, advance,
  until len exhausted). **`0xE236` = GetNthRecord(uid, n)** — first calls
  `0x787C(uid, 9)`: sub-streams are resources of **type 9** (the
  "small-alphabet byte streams" — now identified as script record streams).
  Globals: `0x1512` current uid, `0x1514` nesting depth (max 30, error 0x6A).
- **`0x787C` = per-resource-type dispatcher** (the old `jump_table_787c`
  worked notes): maps uid → handle, calls JUNGR01 **RESGETTYPE** (import
  fixup at site `0x78C0`), verifies expected type, then a 16-case switch on
  type 1..16 — case indices are **7L resource types** (1=sprite, 7=audio, …),
  matching the observed type set exactly. Case bodies now decompiled in the
  DB (`functions.source = 'reseed'`).
- **Tag 0x4E** (in-stream, size = u16 at +6): scene linkage — header
  `{u16 tag, u16 0, u16 lenA, u16 lenB, u16 count}` then `count` × 22-byte
  entries `{u16 0x12, char name[14] "jungXXXX.bin", u16 1, u16 0x25, u16 off}`
  naming the other .BIN scenes, then a 6-byte-stride tag-0x71 ref table.
  All 12 streams share an identical ~1.5 KB prologue containing it.

### Command-stream OPCODE semantics (first pass, 2026-07-16)

The tag executor is **`0xD904` = ExecuteStreamRecord(u16\* out_size, record
far\*)**: optional trace hook (`lcall [DS:0xe34]`), then a second 119-case tag
switch (table at file `0xD93A`), one stub per tag (0xDA28–0xE18A) that sets
`out_size` and calls a per-tag handler. **`0xD5F8` = RunStreamForUid(uid)** is
the interpreter main loop: resolve descriptor, `ExecuteStreamRecord`, advance
by out_size, stop on return 0 / size 0 / length exhausted.

Full per-tag table (handler address, imports called, subsystem, notes) lives
in DB table **`stream_tag_ops`** (94 rows); `parse7l.py dir` labels known
tags. Confirmed highlights:

| Tag | Semantics |
|---|---|
| 0x02 / 0x03 | **create / destroy object by UID** — both do uid→handle + RESGETTYPE, then feed the *create* dispatcher `0x787C` resp. the *destroy* dispatcher `0x7698` (a third per-type dispatcher sits at `0x79D3`) — a per-resource-type vtable trio |
| 0x2C / 0x2D | **END** (returns size 0, stops interpreter) / **NOP** |
| 0x1D, 0x23, 0x40, 0x6A | set engine globals (`[0x14E6]`, `[0x14E8]`, `[0x14E2]`, `[0x40B0]`) |
| 0x48 | set indexed global array `[0x4064 + i*2] = v` — script "registers" |
| 0x4C | statement record `{u16 size, RPN expr}` — see "Script expression VM" below |
| 0x3B / 0x3C | bind uid → resource numbers (`0x8000`-flagged res indices) |
| 0x13 | timer/wait (calls `timeGetTime`) |
| 0x21 | debug print (`_DEBUGSTR`) |
| 0x45 | file I/O (`mmioOpen`/`mmioClose` + MAKEFULLPATH) |
| 0x31, 0x3E, 0x41/0x42, 0x32 | geometry ops (GETANGLE, GETINTERSECT, SINE/COSINE, NORMALIZEANGLE) — minigame physics |
| 0x05, 0x0A/0x0B, 0x19, 0x1C, 0x24, 0x27, 0x28, 0x2A, 0x37, 0x3F, 0x44, 0x47, 0x4B, 0x60, 0x61 | sprite ops (single JUNGS01 `S_xxx` ordinals each) |
| 0x08, 0x09, 0x0E, 0x0F, 0x12, 0x50, 0x51, 0x5C, 0x5D | audio ops (JUNGA01 `A_xxx`; 0x12 carries an 8.3 filename) |
| 0x77 | copy record payload into global string buffer `DS:0x5AAC` |

Method that produced this (reusable): per-tag handler address from the
0xD93A jump-table stubs (16-bit near-call targets need `& 0xFFFF` wrap that
rizin gets wrong), handler byte-range from `functions.size_bytes`, then
`relocations × exports` join = imports per handler. All 68 handlers
decompiled into `pseudocode` via `4_reseed_exe.py --seeds`.

### Script expression VM (decoded 2026-07-16)

The scene script is a **compiled C-like language**. `0x2DD2 =
EvalExpression`: an RPN bytecode VM with value stack at `DS:0x70E` (index
`DS:0x40AC`), token dispatch via a 39-case jump table at file `0x2E0A`.
Full token table in DB **`stream_expr_tokens`**; `parse7l.py` has
`decode_expr()` and the `dir` command now disassembles script records:

```
tag 0x4c STMT  RPN: &v13a7 v138a = ;            // v13a7 = v138a
tag 0x4d IF    if-false-skip 45, RPN: v13a7 ||skip9 v000c 53 <= || ;
tag 0x4c STMT  RPN: &v000c 140 callfn(argc=0) = ;  // v000c = builtin_140()
```

Tokens: push imm/var/addr (0x01/0x02/0x04), array read/index (0x03/0x06),
deref (0x05), store (0x08), full arithmetic/comparison/bitwise/logical set
(0x0E–0x20), pre/post `++`/`--` (0x21–0x24), short-circuit `||`/`&&` as
forward-skip tokens (0x25/0x26), and function calls (0x0C/0x0D → `0x2CB4`,
fn id ≤ 0x8C dispatches into **`0x1E32` = the builtin-function library**, a
114-case jump table at file `0x1E52` — that's the 31 KB "mega-blob").

Record-level control flow (updated in `stream_tag_ops`): **0x4C =
statement** `{u16 size, RPN}`; **0x4D / 0x4F = if** `{u16 skip_if_false,
u16 size, RPN}` — the handler returns the consumed length, so taken/skipped
branches fall out of the record walk itself; **0x59 = expression statement**
(result → `DS:0x40AE`); **0x2B = switch-on-uid** with an embedded 3-word
match table; **0x0C = event/handler binding** into a 256×11-byte table at
`DS:0x4ADB` (the most frequent op, 208×). Slot 3 of the container = `{u16
uid, u16 init}` variable-init pairs — init values are VK key codes (arrows,
X/Z/C/1/2, OEM comma/period), i.e. the key-remap config the WIN.INI profile
keys refer to.

This answers the roadmap's open question: JUNGLE.EXE embeds a full script VM
(7th Level's authoring runtime); minigame logic is data-driven script, not
native C.

### Script functions, builtins, and calling convention (decoded 2026-07-16)

Three call namespaces behind the two call tokens:

- **Token 0x0C, id 0x1B–0x8C → engine builtins** (`0x1E32`, table at file
  `0x1E52`, ids offset by −0x1B; 52 distinct bodies for 114 ids, the rest
  return-only). Fingerprinted table in DB **`stream_builtins`**: math ops
  map 1:1 onto JUNGU01 exports (49=GETANGLE, 65/66=COS/SIN, 124=COLLIDE,
  126=DISTANCE, 127=REFLECTANGLE, 128=SQUAREROOT, 133=GETQUADRANT), string
  ops on KERNEL.88/90 (lstrcpy/lstrlen family), sprite/audio ops on
  S_xxx/A_xxx. Hot in shipped scripts: 108 (S_072), 109, 112 (A_025),
  68 (S_063), 90 (S_067+create).
- **Token 0x0C, id > 0x8C → external-function table** (`0x2CF0`): 6-byte
  stride entries in DS — the EXTERNALCALL/DLL bridge.
- **Token 0x0D → script-defined functions** (`0x2D3E`), full calling
  convention: operand `{u16 frame_size, u16 argc}`; pushes a locals frame
  (`DS:0x10AC -= frame_size*2`), copies argc args from the expr stack into
  locals, zeroes `DS:0x40AE`, runs the callee's record sub-stream
  (`0xE1C2`), pushes `[0x40AE]` as the call result, pops the frame.
  Corollaries: **uid range 0x13FE–0x159E = frame-pointer-relative locals /
  parameters** (that's why the 0x27FC table is indexed off `[0x10AC]`), and
  **tag 0x59's store to 0x40AE is the `return` statement**. Function
  handles are first-class values — scripts do `v = builtin_140(...)` then
  call through the variable.

Named from pseudocode (in `stream_builtins`): 46 = random(min,max), 98 =
abs, 135/136 = min/max, 110/130 = boolean-global setters, 105/129 =
current-object get/swap on the `0x14E2`-family globals, 118 = string copy.

**Control flow, unified model** (`0xDA4D` stub-tail family): the executor's
consumed-size IS the branch mechanism. `0x25` = relative JMP (operand =
distance), `0x4D`/`0x4F` = if (handler returns size@+4 taken / skip@+2 not
taken), `0x2B` = switch-on-uid (header `{uid, table_ofs, default_dist,
count}`, per-case RPN guard pool between header and 6-byte-entry match
table, matched entry word = branch distance), `0x2C` = end. RecordSize's
static values are the fall-through sizes — a full static listing of the big
streams therefore needs a branch-following disassembler (linear scan covers
CRED/JUNGLE ~90% but only the head of minigame streams, which continue with
bare RPN pools and `0x4A` uid-collection blocks).

**Descriptor build found** (scene-load cluster, `0xCC82` loop):
RESCOUNTRESOURCES → allocate up to 2 banks × 0x1FBD × 8-byte zero-initialized
descriptors at `DS:0x10A4` — one per .BIN resource; **handle = resource
index**, descriptors filled lazily on first load.

**Branch-following disassembler** (`parse7l.py dis FILE.BIN`, 2026-07-16):
recursive traversal following the real control flow (jmp/if/switch branch
distances, block chaining through end-markers, resync scan across uid-array
/ data regions with gap classification). Coverage on the shipped streams:
63.9–98.6% per file (~37k records total; remaining gaps are uid arrays and
runtime-only-entered blocks; ~2% of resync starts graze data and stop —
reported per file). Listings show real program structure, e.g. BUGD:
33-case `switch-uid` dispatching per-object `alloc` records that `goto` a
common merge, if/else chains over `arr[]` state, `callscript(frame,argc)`
calls.

**External-function bridge: CLOSED, unused in this title** (2026-07-16).
Registration found at `0x633F`: `RESLOADKEYRESOURCE(resfile, key=10, &size)`
loads a NUL-separated name list, then a loop `GetProcAddress`-resolves each
name into 6-byte `{flag(name[0]!='_'), off, seg}` entries at `DS:0xE48`
(reader `0x2CF0`, external id `0x8D+k` → entry k; a `{0x151E, DS}` globals-
base context struct is prepared for callees). The loop is size-guarded and
**key resource 10 is absent from all 12 shipped .BINs** (whole-file scans:
the only identifier lists anywhere are the slot-4 WIN.INI name tables), and
the corrected usage scan shows every real `callfn` id ≤ 0x8C. Rewrite
consequence: only the 114 builtins need reimplementing. (Likely target of
GetProcAddress when used: JUNGLE.EXE's own generic `RT_001`–`RT_040`
exports.)

**uid→handle binding: SOLVED** (2026-07-16). The 0x3B/0x3C records are
object-variable *definitions*: handler `0xBC48` dispatches by subtype to the
quartet `0xB9FA/0xBA7A/0xBAF2/0xBB7A`, each of which creates/loads an object
from the record's `0x8000`-flagged resource numbers (name buffer `DS:0xCE4`)
and writes the returned handle into the uid's slot in the `0x151E`/`0x27FC`
variable tables. Complete uid lifecycle: bind record defines `v_uid` =
object handle → scripts read it (token 0x02), call builtins on it, assign
over it; locals (0x13FE+) are frame-relative.

**S_/A_ ordinal semantics (first pass, 2026-07-16)** — 44 exports annotated
in DB table **`dll_export_notes`** from their decompiled bodies. JUNGS01 is
an object system: many exports are tiny field accessors on a sprite-object
struct (status byte `+0x4E`, flag bytes `+0x50..+0x5E`, `+0xA7E..+0xA82`,
coordinate word-pairs at `+0x08/+0x0A`, `+0x0C/+0x0E`, `+0x10/+0x12`,
`+0x14/+0x16`, `+0x44C/+0x44E`, busy word `+0x45C`). Notable: **S_005 =
SetPaletteEntries** (256×4 table at ctx+0x462 with dirty flags), **S_060 /
S_054 = GetRect / GetPoint**, **S_072 = show/hide one-or-all sprites**
(object list ctx+4, count ctx+0x87C) = hot builtin 108, **S_063 = get
status byte** = hot builtin 68, S_067/S_069 → the 21-case sprite dispatcher
0x6026 (builtins 90/91), S_015/017/019/020 = blit-family wrappers. JUNGA01
is channel/event audio: **A_021 = is-playing**, **A_025 = play/trigger on
active channel** (hot builtin 112), A_011/A_012 = per-object stop pair
(wave/midi), A_017 = position query, A_026 = volume/param set.

**Script layer closed out (2026-07-17).** All 114 builtin ids now have
`stream_builtins` rows (63 are return-only stubs — their 0x1E52 jump-table
entries all point at the shared dispatcher exit seg2:0x1ACB). Newly named:
47 = iskeydown (GetKeyState), 57/58 = strcmp/stricmp (USER.430/471), 99/100
= indexOf(hay, needle, start) → offset or −1 (lstrlen + strstr helper
seg4:0x718), 101/102 = create/destroy type-15 script object (the 0x787C /
0x7698 dispatchers + descriptor clear), 104 = print(uid) — expands a type-1
sprite and StretchDIBits it to a printer DC (StartDoc/StartPage/EndPage/
EndDoc; unused in shipped scripts), 116/117 = getchar/setchar on string
objects, 121/122/123 = ×10000 fixed-point ADD/MUL/DIV on a `{int,frac}`
script-var pair (MSVC `__aFlmul/__aFldiv/__aFlrem` at seg4:0x5E6/0x54C/
0x618; the pair is passed as trailing `&int,&frac` args — PINB/SHOT
physics), 137 = input-device select (two 0x200-byte player device slots at
DS:0x44BA, type byte +0x1FB: joystick via joySetCapture/joyGetPos, keyboard
via GetKeyState), 139 = getter for global [0x14D8] (drive index parsed from
the scene path's drive letter at scene load — CD-ROM query). Win16 ordinal
names were resolved by parsing the OMF import records of the period
LIBW.LIB/MMSYSTEM.LIB.

**Tag table closed (2026-07-17).** `stream_tag_ops` now covers all 119
executor cases. Tag **0x4A is NOT a record type** — the uid-collection
hypothesis is disproved: its executor stub (0xDA28) returns size 0, and
every `4a 00` in the shipped streams is operand/payload data (jmp
distances, VK codes — 0x4A = VK 'J' — expr bytes). 0x4A belongs to the 25
unassigned/data-only tags (0x33, 0x5A, 0x5B, 0x5F, 0x62–0x69, 0x6B–0x76)
that share the stop stub; 0x71's in-stream appearances are ref-table
payload of the 0x4E prologue. Bonus find: **tag 0x26 = IF-compare**
`{else_dist@+2, uidA@+4, uidB@+6, op_byte@+8}` — resolves both uids,
comparator 0x9826, consumed size = 10 (true) or else_dist (false); handler
0xA45C, 0xDA4D computed-size family. `parse7l.py dis` follows both arms.

**Disassembler noise fixed (2026-07-17).** `is_graze()` rejects resync
candidates whose record chain dies on a 0x8Axx–0x8Cxx word within a few
records (misaligned starts inside uid arrays); a scan-stall bug (a tried
candidate inside a data region silently ended all further resync) and a
`record_size` out-of-bounds crash on truncated tails (JUNGSCOR) are fixed.
Corpus results: stops 412 → 374 (HIPP 86→53, BUGD 180→168), JUNGSCOR now
disassembles (82.0%), coverage elsewhere equal or better — except PRTY/
SHOT lose a few hundred bytes of *fake* coverage, and JUNGMAIN's old 74%
was itself ~15 points of zero-padding parsed as end-block records (the
honest figure with identical record recovery is unchanged at 74.0%, now
with real records only).

Still open: deeper S_/A_ internals (blit pipeline, channel structs) — see
"Engine libraries" in TODO.md.

### NE relocation / inter-DLL call graph (added 2026-07-16)

`5_relocs_to_db.py` parses NE per-segment relocation tables (chains expanded
to every fixup site) into the `relocations` DB table — 1,875 sites across the
5 binaries. This is the ground truth rizin lacks: non-additive NE fixup sites
store the *chain pointer*, so raw disasm call operands are garbage (this is
also why `aaa` mega-blobs happen). Join `relocations` × `exports` for the
who-calls-what map, e.g. every RES\* call site in JUNGLE.EXE:
scene-load cluster `0xC95B–0xCD2C` (RESLOADNAMETABLE, RESLOADPALETTE,
RESOPENFILE, RESCOUNTRESOURCES…), case bodies calling
RESLOADRESOURCE/RESSEEKRESOURCE/RESTELL/RESREADDATA around `0x8A9D–0x8FA5`.

`4_reseed_exe.py` = worklist decompiler (fresh rizin per address, no `aaa`)
for functions swallowed by the mega-blobs; wrote the 0x787C case bodies into
`pseudocode` (`source='reseed'`). Note: rz-ghidra segfaults on the two
segment-relative jump-table dispatchers themselves (`0x787C`, `0xD478`) —
their semantics are captured in worked notes/disasm instead.

### Static-analysis database: `ne_analysis.duckdb`

DuckDB database with prior NE analysis of all 5 binaries: `segments`,
`entry_points`, `exports` (incl. 252 named exports from nonresident name
tables), `functions`, `pseudocode` (1,542+ rows), `resources`,
`relocations` (NE fixup sites = inter-DLL call graph, 2026-07-16), plus
worked notes (`jump_table_787c`, `branch_map_12e3b`, `stream_tag_sizes`,
`function_name_candidates`). Highlights: JUNGR01's real
API names (RESOPENFILE, RESLOADRESOURCE, RESEXPANDBITMAP, RESLOADPALETTE,
RESLOADNAMETABLE, RESCREATEWAVEEVENT, …) map directly onto the 7L sections;
JUNGS01/JUNGA01/JUNGU01 export by ordinal only (S_/A_/U_ prefixes).
Use this as the starting point for Phase 1 instead of re-deriving.

### Dead ends / red herrings

- `borland_cpp_4_5/` is Disk 1 only (installer, no compiler) — and irrelevant anyway,
  since the game is MSVC-built. Its `.PAK` files use Borland's `DS\0Z` install
  compression (no Linux extractor known).

## Roadmap to a modern C + SDL rewrite

### Phase 0 — Provenance (done)

- [x] Identify compiler/linker of shipped binaries (MS VC++ 1.0, LINK 5.50)
- [x] Determine memory model (medium/large — far code; pin down M vs L later)
- [x] Assemble working period toolchain under DOSBox (VC1.0 Pro)
- [x] Rule out Borland C++ 4.5
- [x] Put the repo under git (originals + toolchains gitignored)

### Phase 1 — Static analysis of the engine

- [x] Dump full NE metadata for all 5 binaries: segments, exported/imported entry
      points, relocations (`5_relocs_to_db.py` → `relocations` table, 2026-07-16)
- [~] Name the inter-DLL API surface: JUNGU01/A01/S01/R01 exports and who calls what
      — call-site data now in DB (`relocations` × `exports`); naming the
      ordinal-only S_/A_/U_ surface from usage context still to do
- [ ] Disassemble + annotate JUNGLE.EXE (Runtime Player): main loop, message pump,
      script/scene dispatch
- [ ] Identify how the player loads and interprets `.BIN` content (keys: file I/O
      calls, `7L` magic checks)
- [x] Decide matching-decomp depth: **behavioral reference** (decided
      2026-07-17). Rationale: the game logic is data-driven script, so
      correctness lives in VM/builtin/library behavior verified side-by-side
      against the original, not in instruction-level matching. Corollary:
      pinning medium vs large memory model is moot; the period toolchain is
      kept for verification experiments only.

### Phase 2 — Content formats (can run in parallel with Phase 1)

- [x] Reverse the `7L` .BIN container outer structure (header, index, heap,
      names, palette) — done; see format section above
- [x] Write an extractor tool for .BIN archives (`tools/parse7l.py` — raw
      resource + palette extraction working)
- [x] Decode image/sprite format (type 1) — solved & verified (118/118 OPTS
      sprites render; `tools/render7l.py`); Kaitai spec in `tools/7l.ksy`.
      Remaining niggles: meaning of header field B; objects mid-chunk scan
- [~] Decode the directory/command stream — **framing + sub-stream
      architecture + opcode semantics + expression VM done 2026-07-16**
      (`stream_tag_ops` + `stream_expr_tokens` in DB; executor/interpreter/
      EvalExpression mapped; `parse7l.py dir` disassembles script records);
      remaining: builtin-function library (114 fns @ 0x1E32), 0x4A/UID-array
      blocks, S_/A_ ordinal semantics, descriptor-table construction
- [~] Identify types 9/10/13/15 (small-alphabet streams) and 4/7/11/16 —
      type 9 = script record sub-streams (confirmed via 0xE236)
- [ ] Decode audio format(s) (Audio Library 2.2; MMSYSTEM import suggests WAV/MIDI)
- [ ] Decode animation/scene/script data driving each minigame
- [ ] Converters: assets → open formats (PNG/WAV/JSON) for the rewrite, with
      byte-exact round-trip tests against originals

### Phase 3 — Rewrite scaffold

- [ ] Choose SDL version (SDL3 recommended for a new codebase) and C standard (C11/C17)
- [ ] Repo layout: `engine/` (player + 4 library equivalents), `tools/` (extractors),
      `assets/` pipeline, `docs/`
- [ ] CMake (or similar) cross-platform build; CI for Linux/Windows/macOS
- [ ] Core loop: timing, event handling, 640×480 palettized rendering path
- [ ] Reimplement the four libraries against their documented API surface:
      Utils → platform/FS/memory; Resource → .BIN loading; Sprite → blitting,
      dirty rects, palette; Audio → mixer
- [ ] Runtime Player equivalent: scene/script interpreter running the original
      (converted) content

### Phase 4 — Game correctness

- [ ] Boot to main menu with original converted assets
- [ ] Each minigame playable: Hippo Hop, Bug Drop, Burper, Jungle Pinball, Slingshooter
- [ ] Intro/credits/options/score screens
- [ ] Side-by-side verification vs. original under DOSBox-with-Win3.1 or 86Box
      (input-scripted comparisons where feasible)
- [ ] Cleanup: no 16-bitisms, no undefined behavior, runs at arbitrary resolutions/
      refresh rates; document divergences from original behavior

### Open questions

- Medium vs. large model — check how game code (not crt0) handles data pointers.
- ~~Does JUNGLE.EXE embed a script VM (TopGun-style authoring runtime) or is
  game logic native C in the EXE?~~ **ANSWERED 2026-07-16: full script VM**
  (record executor 0xD904 + RPN expression VM 0x2DD2 + 114-builtin library
  0x1E32). Phase 3 is therefore mostly "reimplement the interpreter +
  builtins"; minigame logic ships as data in the .BINs.
- Legal: rewrite must be clean (no shipped assets in repo, no decompiled code
  verbatim); assets stay user-supplied from an original copy.
