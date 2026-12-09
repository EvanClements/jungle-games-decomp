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
0x110  no structural role; the media heap starts at 286 (0x11E)
```

- **Resource index**: N × `{u16 type, u32 offset, u32 size}`. The resource
  **type selects the address space** (corrected 2026-07-29 — see "The index
  has TWO address spaces" below): types 1/2/4/7/8 use **absolute file
  offsets** and tile `[286, index_offset)`; types 9/10/11/13/14/15/16 use
  offsets **relative to slot 5** and tile `[0, slot5_size)`. Both spaces
  tile exactly — no gaps, no overlaps — in all 13 files (279 resources in
  OPTS … 7,110 in HIPP).
- **Name table**: NUL-separated strings — WIN.INI profile keys
  (`Timon and Pumbaa's Jungle Games.HippoHop`), printf formats, key names.
  (This table is also where the game title is spelled out.)
- **Palette**: `{u8 r,g,b,0}` × ~236 entries (256 minus the 20 Windows system
  colors — classic Win3.1 palette discipline). Per-scene palettes.
- **Slot 5 ("directory")**: *not* one flat command stream — it is a second
  heap, carved up by the index into resources of types 9/10/11/13/14/15/16
  (see 2026-07-29 below). Record framing was SOLVED 2026-07-16 by decoding
  the engine's own record-size routine (JUNGLE.EXE `0xD478`, see
  "Command-stream architecture"); per-tag sizes live in `tools/7l.ksy` and
  `tools/parse7l.py` (`RECORD_SIZES` / `record_size()`). Walking each
  resource separately frames **100%** of the blob
  (`parse7l.py res FILE.BIN`), and `parse7l.py dis` now does the same for
  the type-14 scripts (100% accounted, 0 stops — see the 2026-07-31
  section). Only `parse7l.py dir` still walks the blob as one stream, which
  is why it stops at the first compound tag.
- **Resource types** — all 12 shipped types are now framed; see the
  2026-07-29 section and DB `resource_type_notes` for the table. Headlines:
  **1** = RLE sprites, fully decoded and verified (11,475 sprites across
  all 13 containers, 0 validation failures);
  **7** = audio, fully decoded and verified (2026-07-28): 28-byte header +
  4-bit IMA ADPCM → 22050 Hz mono 16-bit, 628/628 via `tools/audio7l.py`;
  largest category by bytes;
  **14** = **the command stream** (3,323 resources, 22k+ records);
  **13** = records in a second, unrelated opcode space (17 kinds);
  **9** = script records w/o control flow; **10/11/15/16** = fixed-layout
  uid tables. Still opaque: **2/4/8**, all rare media-space blobs.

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
                  0x80..0xFE  literal run of (0xFF − c) bytes — opaque only
                  0xFF NN     literal run of NN bytes — contains a pixel 0
                Transparent = runs of pixel 0.
```

The two literal forms are **not** a short/long count encoding; `0xFF` flags
a literal that carries transparency. Exact correlation over all 853,661
shipped rows — see "Asset converters are now two-way and round-trip
verified (2026-07-30)", which also gives the matching encoder.

**Grammar verified against the original engine decoder** — JUNGR01.DLL file
offset 0xBC0 (reached via `RESEXPANDBITMAP` → dispatcher at 0x1D5A → stream
reader 0xCAA): every branch matches (`xor cl,0xFF` for literal counts, 0xFF
escape → explicit count byte, `rep stosw` runs). The header's third word is
the **destination stride** (decoder adds `stride − width` per row end), and
flags bit 15 means "compressed" — the engine expands sprites in place and
clears the bit (decompress-once cache).

The sprite `uid` fields ascend across the container and are the IDs the
directory/script stream references.

The stride word is **`width` rounded up to a 4-byte boundary** — checked
exhaustively over all **11,506** type-1 sprites in the 13 containers, 0
exceptions (`stride == (width + 3) & ~3`; 317 distinct `(width, stride)` pairs,
8,682 of the sprites padded, e.g. 93->96, 99->100, 46->48, 57->60). So the pad
is an alignment artefact of the original's DWORD row writers, not content:
a rewrite may keep the padded stride or repack, as long as the index list (not
`width`) is treated as authoritative. The scatter form (`flags == 0`, 28
sprites) is decoded only when `width == stride`, and every shipped one does.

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
- **Tag 0x4E** (in-stream, size = u16 at +6) is a **switch block**, the
  same idea as 0x2B with a different header. Corrected 2026-12-07: header
  `{u16 0x4E, u16 0, u16 tbl, u16 size, u16 count}` then a **guard RPN
  expression** (typically `02 <uid> 00`, 4 bytes), then the case bodies.
  `tbl` is the offset of a `count`-entry tag-0x71 match table *from the
  record start*; it may lie **after** `size` (JUNGHIPP `res116`: size 0x48,
  table 0x54, with a one-record stub at +0x48 that jumps over it). Each
  entry `{0x71, match, distance}` selects a case at `record + distance`; the
  default is `+size`, the byte after the code. There are **322 shipped
  blocks** (PINB 95, BUGD 64, HIPP 58, SHOT 39, BURP 35, SCOR 14, OPTS 11,
  the rest one each) and **13 of them are the scene-link name tables**: one
  per container, whose cases are `0x12 <char name[14] "jungXXXX.bin"> 1`
  filename records. JUNGMAIN `res32` carries the scene list
  `jungburp, jungbugd, junghipp, jungpinb, jungshot`, and the scripts call
  `res32(index)` with the **1-based entry index** (they store it in `v139B`
  first) — the menu's exit, verified on the device. A name table's cases are
  data (the host parses the names); every other block's cases are ordinary
  record runs, which the port used to skip as inert. Port, tests and the
  per-container object/script deltas: `findings/scene_switch.md` §5.
  (The earlier "plain code block" reading was this: the code *is* the switch's
  case bodies.)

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
| 0x18 | **re-bind object**: `{word1 = new type-15, word2 = object, word3 = behaviour, word4 = script, u8 state-copy, u8 a312 flag}` (`FUN_1008_e7a6` → `e0ca` state copy, `64b8` frees the old object, `a312` binds the behaviour). The engine still maps word1 = object; see `findings/behaviour_records.md` §6 |
| 0x19 | **flag an instantiated type-15**: resolve the uid, and if its descriptor `+4` is set call `S_004(object, word2)` (`FUN_1008_899e`) |
| 0x20 | **type gate + script**: resolve word1, `FUN_1008_6782(RESGETTYPE, ...)` must accept it (type 15 = object instantiated), then run script word2 through `FUN_1008_cfe2`. Engine: implemented but default-off (`jg_runtime_enable_tag20`), see `findings/behaviour_records.md` §7 |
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

- **Token 0x0C, id 0x1B–0x8C → engine builtins** (rizin `0x1E32`, table
  at file `0x1E52`, ids offset by −0x1B; 52 distinct bodies for 114 ids,
  the rest return-only). **Re-located 2026-12-02 via Ghidra:** the real
  dispatch is the `cmp ax,0x8C` wrapper `1008:1ad4` → `FUN_1008_0c52` with
  the 114-entry word table at `1008:0c72` (ids 27..140, stubs → `1008:1acb`);
  the rizin addresses are mega-blob artifacts. Corrected 90/91 handlers:
  `1008:0f68` / `1008:0fbc` (see findings/sprite_object_struct.md).
  Fingerprinted table in DB **`stream_builtins`**: math ops
  map 1:1 onto JUNGU01 exports (49=GETANGLE, 65/66=COS/SIN, 124=COLLIDE,
  126=DISTANCE, 127=REFLECTANGLE, 128=SQUAREROOT, 133=GETQUADRANT); 124 is
  ported (findings/collide.md: the four pointer args are the script's own
  speed/angle/x/y variables, and its trig uses the DLL's 3.1415 sine table
  with truncating FPU rounding, not the `llround` helpers 49/65/66 use),
  string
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

  Two details that decide the interpreter (decode in
  `findings/script_frames.md`, 2026-12-04). **The locals window descends**:
  `addr(uid) = [DS:0x10AC] + 0x27FC - 2*uid`, so uid 0x13FE+k is the k-th
  word *below* the frame base, and the call handler parks argument k exactly
  there. Because the frame is only `frame_size` words wide, a callee's slot k
  aliases the caller's slot `frame_size + k` — shipped JUNGHIPP res2432
  passes `frame=1, argc=2` and depends on its own slot 0 surviving. **Tokens
  0x25/0x26 peek the top of stack** (never pop), push the short-circuit
  constant on top of it (net +1), and jump to `opcode + 1 + skip`, i.e. the
  distance includes their own 2-byte operand and the target is normally the
  `&&`/`||` that recombines the pair. Both were inverted in the engine until
  2026-12-04, which cost JUNGHIPP 200,127 bogus script calls and six
  expression-stack underflows per corpus run.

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

**uid→handle binding: RETRACTED 2026-12-03 — 0x3B/0x3C is INI profile
I/O, not object binding.** Handler `FUN_1008_aa68` (`1008:aa68`) reads
`{tag, slot, key-str, file-str, cipher, kind}` (10 bytes) and does
`slot = atoi(GetPrivateProfileString(key,file))` for 0x3B / `WritePrivateProfileString(key,itoa(slot))`
for 0x3C (string variants via `LSTRCPYN` into `DS:0xCE4`). It never touches
the resource bank; `0xBC48`/`0xB9FA`/`0xBA7A`/`0xBAF2`/`0xBB7A` were
misattributed file offsets (they land inside `FUN_1008_b96e` etc.).

The real uid→handle rule is `resolve()`: script word `< 0x13FE` = static slot
(`DS:0x151E + 2w`), `0x13FE..0x159E` = frame local, `>= 0x159F` = raw handle
`w + 0x7531 (mod 0x10000)` — i.e. **uid = resource index + 0x8ACF**, so a
script literal `0x8B16` resolves to handle `0x47` = resource 71. Objects are
created by tag **0x02** (`{tag, uid}`, 4 bytes -> `RESGETTYPE` -> `1008:669c`
-> type-15 instantiate `1008:5e9a` -> `S_009`) and tag **0x05**
(`{tag, obj_uid, behaviour_uid, flags}`, 8 bytes -> `1008:a312`), plus
builtin 101. Type-1 resources are never objects: they are animation *frames*
of a type-15. See `findings/descriptor_bank.md` §6.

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
is channel/event audio: **A_021 = is-playing**, **A_025 = pause/resume on the
active channel** (hot builtin 112: 0 = waveOutPause, 1 = waveOutRestart,
verified at seg1 0x0EDE), **A_029 = channel select + start** (tag 0x08),
A_011 = streaming-voice constructor, A_012 = per-object stop
(wave/midi), A_017 = position query, A_026 = volume/param set.

**The type-13 behaviour layer (2026-12-04)** — `findings/behaviour_records.md`:
the `DS:0x0BCE` kind-size table is initialised by `FUN_1000_4554`; `FUN_1000_4164`
is the walker (kind 6 = loop record `{count, reload, back}`, kind 0x14 = a
length-prefixed **wrapper whose payload is a command stream**, executed by the
host callback `FUN_1008_c59e` in JUNGLE); builtin 90/91 **appends** a record to
the object's behaviour block (`FUN_1000_5d06`) while tag 0x05 **replaces** it
(`S_039`); and the kind-21 staging chain (`592e` → `43be` → `c59e` → `c4a6` →
`c63e`) resolves every parameter through the uid store, so slot 0 receives the
step-id *value*. `v0022` (uid 0x22) is a host-set **phase selector** that the
menu scripts dispatch on (1403..1406 create the warthog object `res1447`); it
is the remaining blocker for the menu pose.

**Builtin 90/91 build records (2026-12-08)** — `findings/behaviour_records.md`
§15. The 21-case dispatcher's builders call `FUN_1000_52c6(kind, obj)` →
`FUN_1000_5d06`, so an object can hold several records at once. Builtin 90
(S_067) first calls `FUN_1000_5324`, which rewinds the array, so **90 replaces
the block and 91 appends**. Kinds 1, 9, 16 and 21 are ported that way
(`runtime.c` cases 90/91) with their exact layouts; kinds 5/7/8/10..22 still
feed the field model. Two timing corrections came with the port: 45b2 case
0x10 arms **timer B** with S_041 (the port had S_041/S_036 swapped), and kinds
5/9 tick on timer B (`due_b`/`interval_b`, `+0x14`/`+0x1C`), not timer A. The
record-size table also gained kinds 3/4/18/19/20/21 (21 = 14, which is now
load-bearing). Bug Drop's card page is the test case: four `91(109, …)` calls,
`y = -437 → -43` in 13 steps at 41 ms, then a kind-21 callback
(`test_bugdrop_card_records`).

**The live object table (2026-12-08)** — `tools/oracle_objects.py` reads the
running guest's Sprite context through the Lua sandbox (the REST linear memory
route wedges the emulation thread under load): palette at `ctx+0x462` locates
the segment, `ctx+0x87C` is the object count. It measured the Bug Drop card
assembly as *absent* during the pre-roll (22 objects) and *created* at the
reveal (28, +6 = card + 4 buttons + text, and −6 on Esc). Since `res988` runs
`559 -> 62 -> 93` unconditionally at load and no record can destroy the card,
the original's load-time *creation* must fail — the `S_009` -> frame-array
build (`S_003` -> `FUN_1000_1278`) gate, not a script-order difference. Detail:
`findings/bugdrop_intro_timeline.md` §11 (the create chain and why its only
reachable failure is the first frame's sprite pointer: §11.1).

**Frame windows (2026-12-07)** — kinds 1 and 15 share `FUN_1000_6364`
(`findings/descriptor_bank.md` §8): `6364(last, first, current, obj)` writes
`obj+0x48/+0x4A` (window), `obj+0x53` (direction), `obj+0x55` (`last !=
first`), `obj+0x51` (redraw) and a clamped `obj+0x46`, but only when both
endpoints are below `obj+0x40` (the sprite bank's frame count) — otherwise it
writes nothing. Kind 1 is `{1, first, last, count, interval}` and passes its
own `first` as *current*, so entering a window restarts the animation; kind 15
is `{15, current, first, last}` (window at +4/+6, all shipped records have
`current == first`). `35cc` → `36a2` → `63ee` is the stepper (`obj+0x46`) and
is ported, with tests.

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

**String builtin landed (2026-12-04).** Builtin 57 (`strcmp`, 22 shipped
sites) is ported with the decoded resolver `1008:e9c2`: handle 0 -> null,
bit-15 -> the resource-string namespace (scene hook), else the 1-based
`((handle & 0x7FFF) - 1)` slot in a 128-byte pool; the result is the raw
signed 16-bit `LSTRCMP` difference. Pool handles (8/9/10/11) are
**populated by nothing yet**: the loader `1008:bb7e` allocates one 24-byte
descriptor per resource file (`+0x12` count from `RESCOUNTSTRINGS`,
`+0x14/+0x16` the `count<<7` buffer) and `RESENUMVARIABLES`'s callback
`1008:be9a` fills the *uid table* at `+0x0E` (copied to `DS:0x151E`), but no
JUNGLE-side code writes the string buffer -- the filler is a JUNGR01 export,
so the pool's real contents stay an open decode. The engine therefore
resolves every pool slot to `""` today (documented divergence), with the
slot-4 names-table hypothesis behind an off switch; all other shipped
behaviour (sign, case, handle rules, resource namespace) is in place.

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

### JUNGS01 sprite-object struct: rect/timer fields (2026-07-26)

Traced the object-struct word pairs at `+0x08/+0x0C/+0x10/+0x14/+0x44C`
flagged in TODO as "pos-vs-velocity" candidates, via the tick/redraw
function at `0x158c` (called per-object each frame) and its sibling
`0x4872`, plus the small exported setters that write these fields
(rz names `entryNN`; content offset from `dll_export_notes.ordinal` by
+1, e.g. `entry60` = S_059, `entry53` = S_052 — naming quirk, not a new
struct). **Verdict: not position/velocity — two independent 32-bit
animation timers plus a current/previous rect-cache pair:**

- `+0x04/+0x06/+0x08/+0x0A` (4 words) = **current rect** `{x0,y0,x1,y1}`;
  this *is* `GetRect` (`entry61`/S_060: straight 4-word copy to caller
  buffer) and `GetPoint` (S_054) reads off the same block.
- `+0x0C/+0x0E/+0x10/+0x12` (4 words) = **previous-frame rect cache**,
  *not* a second coordinate/velocity pair. `fcn_0x158c` and its helper
  `fcn_0x3ef2` both do the same copy-back: `obj+0xC.. = obj+0x4..` gated
  by dirty flag `+0x56`, then call `func_0x00003f62(&rect)` — an
  invalidate/erase of the *old* box before the object is redrawn at its
  new one (classic dirty-rect double-buffer pattern; full decode of
  `0x3f62` below — it repaints the vacated rect via `S_020`/`S_015`).
- `+0x18/+0x1A` (32-bit due-time) + `+0x20/+0x22` (32-bit interval) =
  **Timer A**: gates flag `+0x51` and a frame-index remap through the
  global table at `+0x44C/+0x44E` (below); due/interval both seeded from
  `timeGetTime()`-family calls (`func_0x000001f5`/`func_0x000035d8`).
- `+0x14/+0x16` (32-bit due-time) + `+0x1C/+0x1E` (32-bit interval) =
  **Timer B**: independent second scheduler gating the rect-cache
  copy-back and a `func_0x0000401a(...)` draw/update call.
  `entry37`/`entry42` are matched setters that install one timer's
  interval and recompute *both* due-times from `now + interval`;
  `entry50` is the enable/disable toggle (`+0x58` flag; clears both due
  times to 0 on disable).
- `+0x44C/+0x44E` is **not a per-object field** — every read is
  `*(int16_t *)0x44 + 0x44c`, i.e. offset off a fixed global
  segment-pointer variable at absolute address `0x44`, not off the
  object (`arg_2h`). It's a far-pointer field in the module's *global*
  context struct: base of a frame/uid remap table (`v < 0x159F ?
  word_table[v] : v + 0x7531`). `entry53` (≈ S_052) installs it once,
  called with the global context pointer as its 3rd arg, not a sprite
  object.

Net effect on the rewrite: the sprite-object struct needs a rect field,
a shadow-rect field for erase, and two independent timer/interval pairs
— no velocity integration happens in this struct at all; motion must be
driven by scripts writing `+0x04.. ` directly (or by the still-unmapped
per-type dispatcher bodies in TODO's "Engine libraries" list). Animation
descriptor (`obj+0x34`) and the frame-remap table are a separate
open thread — see TODO.md.

### JUNGS01 S_ blit-family internals (2026-07-26)

Traced the four functions behind `S_015/017/019/020` (`dll_export_notes`),
flagged in TODO as "blit pipeline internals: dirty rects, transparency,
clipping." All four share one calling shape: `(width, height, header_ptr,
flags, ..., dest_desc_ofs, dest_desc_seg)` — the trailing two words are a
**far pointer to the destination-buffer descriptor** (struct identified
precisely in the `func_0x00003d5e` note below: `+2` height, `+4` row
stride, `+6` width, `+8` dirty flag, `+0x10/+0x12` far pointer to the
actual pixel data) — load a per-call segment/clip context via a shared
helper `fcn_0x2fe6` (asm-confirmed to run off this same descriptor
pointer via an `les` at the call site, not fully decompiled), and are
driven off a single flag byte on the *source* sprite header,
`*(header+9) & 0x80`. (Earlier revisions of this note called the
trailing arg "stride ctx+0x444/0x446" — that undersold it; it's a
pointer, not a scalar, and `ctx+0x444/0x446` is only one particular
instance of it, the module's shared composite/back buffer.)

- **`S_015` (`0x2740`) = the compressed (type-1 RLE) sprite decoder+blitter**
  — taken when header+9 bit 0x80 is *set*. Same run-length encoding already
  solved in `tools/render7l.py` (control byte ≥0x80 = skip run, low 7 bits =
  count, except 0xFF = escape to a byte-length extended run/literal
  pointer). New here: **the function contains two near-identical decode
  loops** (labels `code_r0x00002777` vs `code_r0x00002853`), selected by
  `arg_2h` — this is **horizontal-flip (mirror) support baked into the RLE
  decoder itself**: same opcode stream, but the mirrored path writes pixels
  back-to-front (`EDI` decrements, run-fill written in reverse) instead of
  forward. Not captured in the offline Python decoder (which only ever
  renders unflipped).
- **`S_019` (`0x3098`) = the uncompressed sprite blitter** — taken when
  header+9 bit 0x80 is *clear*, i.e. the header flag is a **compressed/raw
  toggle**, not sprite-type-specific. Copies literal pixel bytes with
  **colorkey transparency: source byte `0` is skipped** (dest left
  untouched), tested per-byte before each write. Mirror support here too:
  `arg_2h & 1` selects forward (`piVar22[+0], EDI+=2`) vs a byte-shifted
  reverse-read/reverse-write path (`piVar22[-2]`, writes at `EDI+3/EDI+1`)
  — same mirror convention as `S_015`.
- **`S_020` (`0x3958`) = solid-rect fill.** Plain dword-replicated memset:
  fill byte `arg_2h` (packed ×4 into a dword), row width `arg_6h` bytes,
  `arg_4h` rows; row stride (`+4`) and pixel-data pointer (`+0x10`) both
  read off the destination-buffer descriptor above, not a scalar arg.
  No transparency/clip logic — a flat clear/fill primitive, likely the
  background-clear or a debug/solid-color path.
- **`S_017` (`0x2964`) = conditional merge, asm-verified**: for each dest
  byte, `mov ax, es:[edi]`; `inc al`; only if that made `al==0` (i.e. the
  dest byte **was `0xFF`**) does it copy `ds:[esi]` over it, else the dest
  byte is left alone; advances both pointers regardless. I.e. **it writes
  source pixels only into dest bytes currently holding sentinel `0xFF`,
  everywhere else is a no-op.** The dirty-rect-restore hypothesis from
  the previous version of this note is **disproven** — see
  `func_0x00003f62` below, which turns out to be the erase/restore
  routine itself and calls `S_015`/`S_020` directly, never `S_017`.
  Real caller (traced via `relocations` → `JUNGS01` ordinal 17 in
  JUNGLE.EXE, asm-verified against rizin's own import-fixup label at
  file offset 0x4c0a): the **palette-fade routine** `0x4ba4` (the
  0x0A/0x0B fade-tag handler), which calls it exactly once — gated by
  `if ((*0xe32 | *0xe30) == 0)` — with args `(0, 1, *0x14d4, *0x14d6, 0,
  *0xe1e)` (screen-sized width/height-looking globals), then splits its
  32-bit register return into `*0xe30`/`*0xe32` and reuses that pair as
  width/height-shaped args to two later blit calls in the same function.
  Net: **role unresolved** — looks like a one-time, memoized,
  screen-sized init/query at fade start rather than a per-object
  restore step, but the decompiled internal signature (3 args) doesn't
  match the 6 words the caller pushes, so the exact contract isn't
  pinned down. Flagging as still open rather than guessing further.
- **Clip-flag helper `0x2f1e`** (called from `S_015`'s RLE path, args
  taken from the caller's own stack frame at `bp-0xe`/`bp-6`/`bp-4`):
  computes a 2-bit code — bit 1 set if `x != 0` (sprite starts left of
  the dest origin → needs left clip), bit 0 set if `x + width != header
  width` (sprite extends past the requested run → needs right clip). The
  decompiled return value is unused by the caller in the visible C, so the
  real effect is presumably via a register/flag not modeled by the
  decompiler (`in_ECX` is consumed immediately after the call) — this is
  the clipping signal TODO asked about, but its exact wiring into the RLE
  loop wasn't fully pinned down this session.

Net effect on the rewrite: two blit primitives are needed (RLE-decode and
raw-colorkey-copy, colorkey = palette index 0), both with a mirror-write
mode selected by a caller flag, plus a flat-fill primitive. `S_017`'s
`0xFF`-sentinel merge is real but its role is still open (see below);
pinning down exactly how `0x2f1e`'s clip code reaches the RLE copy loop
is also still open.

### `func_0x00003f62`: the dirty-rect erase/restore routine (2026-07-26)

Traced per TODO follow-up ("trace func_0x00003f62 to confirm/refute the
S_017 hypothesis above"). Full body decompiled cleanly (184 bytes, no
"unknown calling convention" ambiguity in the control flow, only in the
exact arg names):

1. `func_0x00006622(ctx+0x862)` — a "background active for this object"
   gate check; bails (returns 1 doing nothing) if false. `ctx` = the
   fixed global context pointer at absolute `0x44` used throughout
   JUNGS01 (same one holding the `+0x44C/+0x44E` remap table from the
   sprite-struct note above).
2. Computes a delta rect from four locals: `w = var_4h-var_8h`,
   `h = var_6h-var_ah`. Calls `func_0x00003d5e(w,h)` — **not a rect
   validator** (corrected below, see the dedicated note): it ensures
   the shared destination-buffer descriptor at `ctx+0x444/0x446` is
   large enough for a `w×h` image, growing it if not; `0x3f62` bails
   (returns 0) only if that (re)allocation fails.
3. Branches on `ctx+0x448 | ctx+0x44a` (the same flag pair `S_040`
   installs per-object, but read here off the *global* context):
   - **both zero** → `S_020(0x3958)` solid-fills the delta rect with
     flat color `ctx+0x880`, writing through the descriptor at
     `ctx+0x444/0x446`.
   - **either set** → `S_015(0x2740)` RLE-decodes the real background
     bitmap into the delta rect, positioned at
     `(var_8h+ctx+0x886, var_ah+ctx+0x884)`, flags `ctx+0x448/0x44a`,
     same destination descriptor.
4. Finishes with `func_0x00003ba6(&var_ah)` then
   `func_0x000040e4(ctx+0x444, ctx+0x446, var_8h, var_ah)` — passes the
   same destination-descriptor far pointer plus a position, matching
   `0x40e4`'s present-to-screen role from the note below.

**This directly answers the open question from the S_ blit-family note:
`func_0x00003f62` is the erase/restore step, and it repaints real
background pixels itself (flat color or the actual background bitmap) —
it never produces or relies on an `0xFF` sentinel, and it never calls
`S_017`.** The dirty-rect double-buffer pattern from the sprite-struct
note is now closed end-to-end — see the next section for the two tail
calls (`func_0x00003ba6`, `func_0x000040e4`), which turn out to be the
overlap-redraw and screen-present steps.

### `func_0x00003ba6` + `func_0x000040e4`: overlap-redraw and present (2026-07-26)

Traced `0x3f62`'s two tail calls to close the dirty-rect pipeline.

**`func_0x00003ba6` = redraw every object overlapping the just-erased
rect.** Loops the global object list (`ctx+4`, count `ctx+0x87c` — same
list/count `S_072` uses for show/hide-all). Per object: skip if status
byte `+0x4e == 0` (inactive, matches `S_063`), else call
`func_0x00006622(objRect, ...)` — **confirmed, not just hypothesized,
by reading its body: this is a plain 2-rect intersection test**
(`out.x0=max(a.x0,b.x0)`, `out.x1=min(a.x1,b.x1)`, same for y, returns 1
only if both spans are non-empty — textbook `IntersectRect`). Only when
the object's rect overlaps does it get redrawn: branches on global flag
`ctx+0x4c`/object flag between `S_019` (`0x3098`, the raw/colorkey
blitter from the note above) and a second sibling `func_0x000021a6`
(traced below — a masked blit variant, not a per-type dispatcher); a
third path (`func_0x00001498`) handles objects that fail the
`+0x4e`/intersection gate. **So the full erase
cycle is: shift current rect → shadow-rect cache, repaint the vacated
box (`0x3f62` → `S_020`/`S_015`), then redraw every object whose rect
overlaps that box (`0x3ba6` → `S_019`/`func_0x000021a6`).**

**`func_0x000040e4` = present the composited buffer to the screen via
GDI**, asm-verified via the two `lcall 0, 0xffff` (rz-ghidra's
unresolved-far-call placeholder) sites, resolved against the real period
`GDI.EXE` binary found in the toolchain tree
(`MS/vc10pro/MSVC10P/DEBUG/GDI.EXE`, queried with `rizin -qc iE` for
ground-truth ordinal→name, not guessed):
- caches the erased rect's width/height into `ctx+0x20/0x22` and
  `ctx+0x24/0x26` (32-bit, high word forced 0);
- if global flags `ctx+0xa81` and `ctx+0xa82` are **both zero** (normal
  1:1 display): calls **`GDI` ordinal 443 = `SetDIBitsToDevice`** — a
  direct, unscaled blit of the back-buffer DIB to the window's DC;
- **else** (scaled/stretched display mode): computes a scale factor from
  `ctx+0x876/0x878/0x87a` (`imul` against the rect dimensions) and calls
  **`GDI` ordinal 439 = `StretchDIBits`** with raster-op `0xCC0020` =
  `SRCCOPY` (the `mov ax,0x20 / mov dx,0xcc` pair immediately before the
  call is exactly the classic Win16 `SRCCOPY` DWORD literal).

So the display has two presentation modes — 1:1 window and a
scale-to-fit window — selected by two boolean flags in the global
context, and the engine renders entirely into an off-screen DIB that
only ever reaches the screen through this one present function. Useful
for the rewrite: the SDL equivalent is a single "blit backbuffer texture
to window, optionally scaled" call, gated the same way.

Open threads from this pass: `func_0x00001498` (the third `0x3ba6`
dispatch target), and `func_0x00003d5e` (the rect-validate call in
`0x3f62`, not yet opened).

### `func_0x000021a6`: masked sprite blit (2026-07-26)

Traced the `0x3ba6` dispatch sibling to `S_019`. Full 1433-byte body
read — it is **not** a per-type dispatcher (correcting the previous
note's guess). It's structurally a duplicate of `S_015`+`S_019`
combined into one function: identical 5-word signature, the same
`header+9 & 0x80` compressed-vs-raw branch, the same `arg_2h & 1`
mirror-flip logic, and the RLE arm even reuses the same clip helper
`0x2f1e`. Byte-for-byte the same four code paths (raw/RLE ×
forward/mirrored) as the two blit-family functions above.

**The one difference, present at every single pixel-write site across
all four paths:** the write is gated on the *destination* byte already
being non-zero, not just the source —
`if (*EDI != 0) *EDI = pixel;` — versus `S_019`'s plain
`if (src != 0) *EDI = src;`. So `func_0x000021a6` is a **masked overlay
blit**: it can only paint over pixels some earlier draw already touched
in the same buffer; wherever the destination is still raw background
(`0`), the source pixel — however opaque — is silently dropped.
**Correction from the caller-side trace below (`func_0x00001498`): the
S_019-vs-`0x21a6` choice is NOT a per-object mode flag** — both callers
run the identical test `ctx+0xa7e=='\0' || ctx+6==obj`. Reading
`ctx+6` as **"the primary/base object pointer"**: that one object always
draws unmasked (`S_019`, establishing real content in the buffer),
every other object draws masked (`func_0x000021a6`, only able to paint
where the primary object already left nonzero pixels) — unless
`ctx+0xa7e` is zero, which turns masking off globally. Plausible design:
overlay/decoration sprites are clipped to the primary sprite's
silhouette by construction, rather than needing per-object clip masks.

Net effect on the rewrite: three blit primitives, not two — RLE-decode,
raw-colorkey-copy, and a masked variant of each gated on
dest-already-nonzero — sharing one format and one mirror-flip
convention.

### `func_0x00001498`: composite (multi-part) object redraw (2026-07-26)

> **Correction (2026-12-02):** `0x1498` is *not* a function — it is the
> copy loop inside `0x1421`, an append helper that reallocs the 4-byte
> animation-frame array `obj+0x30` and appends sprite far-pointers (see
> `findings/sprite_object_struct.md`). The `obj+0x2E` 12-byte entries are a
> per-frame sprite cache `{far sprite ptr, obj rect}` (rect copied from
> `obj+0x4..+0xB`, identical for every frame), not a placed-region tiling
> list. The far pointer resolves from a type-1 sprite uid (table
> `[0x0044]+0x044C` for `uid<=0x159E`, else `uid+0x7531`), i.e. the same
> uid→type-1 resource resolution the engine already uses — so the type-15
> frame animation is already ported and there is no separate composite
> renderer to add. The text below is retained for history.

Traced `0x3ba6`'s third dispatch target — the `else` arm taken when
`obj+0x4c != 0`. **New sprite-object struct fields:** `obj+0x4c`, until
now assumed a boolean, is actually a **sub-part count**; `obj+0x2e` is a
**pointer to a sub-part array**, stride 6 words (12 bytes) per entry.
The function loops that array (`base = *(obj+0x2e)`,
`end = base + count*6`) and per entry:

1. Rect-intersect-tests the entry's own rect (`func_0x00006622`, the
   same `IntersectRect` helper as the outer per-object loop) against
   the erased region — skips the part if it doesn't overlap, exactly
   mirroring `0x3ba6`'s own outer gate one level down.
2. Runs the **identical `ctx+0xa7e`/`ctx+6==obj` test** from the note
   above to choose `S_019` vs `func_0x000021a6`.
3. Blits using the **composite object's own single bitmap handle**
   (`*(obj+0x3a)`, passed unchanged to every part) but a **per-part
   rect offset** (`part[2]/part[3]` substitute for the object's own
   `+0x6/+0x4`) and **per-part flag pair** (`part[0]/part[1]` substitute
   for the object's own `+0x28/+0x2a`).

So a composite object is one shared sprite-sheet bitmap plus a list of
{flagsA, flagsB, rectY1, rectY0} sub-regions, each independently
clip-tested and blitted to its own screen position — most plausibly
**tiling** (a background or panel built from repeated fixed regions of
one bitmap resource) rather than a multi-bitmap composite, since only
one handle is shared across all parts. `obj+0x4c == 0` (simple sprite,
direct blit) vs `!= 0` (composite, this loop) is therefore also the
answer to why `0x3ba6` branches the way it does — not a rendering-mode
flag but "is this object built from more than one placed region."

### `func_0x00003d5e`: destination-buffer descriptor allocator (2026-07-26)

Traced the last open call from `0x3f62`. **This is not a rect
validator** (correcting the guess in that note) — it's a grow-on-demand
allocator for the shared destination-buffer descriptor that every blit
primitive's trailing far-pointer argument actually points to. Called as
`func_0x3d5e(width, height)`:

1. Rounds `height`... actually rounds **width** up to a 4-byte boundary:
   `rowBytes = (width + 3) & 0xFFFC` — classic DWORD-aligned DIB row
   padding.
2. Computes required size: `rowBytes * height + 0x14` (0x14 = 20-byte
   header prepended to the pixel data, in the same allocation).
3. Compares against the **currently cached capacity**,
   `ctx+0x872`/`ctx+0x874` (width/height already allocated) — a
   grow-only cache: if the new size doesn't exceed what's already
   allocated, it's a no-op (return 1, reuse the existing buffer).
4. If bigger is needed: calls an unresolved far routine (another
   `lcall 0,0xffff` placeholder, not chased down this session — almost
   certainly a `KERNEL` `GlobalAlloc`/`GlobalReAlloc`-family call given
   the far-pointer return and Win16 segment idiom); bails (`return 0`)
   on failure.
5. On success, writes the new allocation's own header in place:
   `+2` = height, `+4` = rowBytes (the "stride" figure every blit
   primitive reads), `+6` = width, `+8` = 0 (a dirty/refresh flag,
   cleared), `+0x10/+0x12` = far pointer to `header_base+0x14` (i.e.
   the pixel data immediately follows the 20-byte header in the same
   block). Then updates the module globals: `ctx+0x444/0x446` = far
   pointer to this new header (the pointer every `S_0xx` blit call's
   trailing two words actually are), `ctx+0x872/0x874` = the new cached
   capacity.

**This retroactively corrects every earlier note in this file that
called `ctx+0x444/0x446` (or the equivalent trailing blit-call args) a
"stride pair" or "row stride"** — it is a **far pointer to this
descriptor struct**; the actual per-row stride is one field inside it
(`+4`), read by the blit primitives (confirmed directly in `S_020`'s
body: `*(ptr+4)` used as the fill loop's row stride, `*(ptr+0x10)` as
the pixel-data pointer — exact match to the fields this function
writes). Net effect on the rewrite: this is the back-buffer's
(re)allocation policy — one shared, lazily-grown, DWORD-row-aligned
pixel buffer with an embedded 20-byte header, reused across frames
unless a bigger image is requested. The unresolved allocator call is
still open if the exact Win16 API matters for behavioral fidelity, but
for an SDL rewrite this whole function is just "ensure backbuffer is at
least W×H, DWORD-row-aligned" — a `realloc`-shaped helper.

### Per-type dispatcher trio: `0x787C`/`0x7698`/`0x79D3` (2026-07-26)

Resolved the case→resource-type mapping for the object-system's three
per-type dispatchers (TODO: "Per-type dispatcher trio case bodies"),
JUNGLE.EXE, all addresses raw file offsets.

**Index arithmetic (asm-confirmed, identical in all three dispatchers):**
`ax = param2` (the caller-supplied *expected* type, e.g. tag 0x02's second
operand); `dec ax; cmp ax,0xf; ja default; shl ax,1; xchg bx,ax; jmp word
cs:[bx+TABLE]`. **So `case_index = resource_type_id − 1`** — a direct,
16-entry (types 1..16) jump table per dispatcher, no indirection beyond
that. `0x787C`'s table is at `0x670a`; `0x7698`'s (destroy) at `0x64d0`;
`0x79D3`'s (third, role below) at `0x67f8`. Verified by reading the table
bytes back and disassembling every target.

**Sanity-checked against two independently-known anchors** before trusting
the other 14 entries: type 9 (script records, known via the `0x784A`/
`0xE236` descriptor chain) → predicted case 8 → `0x787C` table entry 8 =
`0xead1`, matching the prior session's case-8 notes exactly. Type 15
(script objects, known via builtins 101/102) → predicted case 14 →
`0x787C` table entry 14 = `0x8bf4`, the "busiest" case body from the prior
pass. Both match — mapping confirmed.

**`0x787C` = create-object dispatcher.** Before indexing the table it
calls JUNGR01 `RESGETTYPE(handle)` and compares the result against the
caller's expected type (`[bp+4]`), erroring out (DOS-style message + `jmp`
to a shared error path) on mismatch — so the type used for dispatch is
the *caller-asserted* type, cross-checked against the resource's real
type, not read fresh from the object every time. Full 16-entry table
(type → target, `jump_table_787c.resource_type` in DB):

| type | target | note |
|---|---|---|
| 1 | `0x254` | **inside the DOS-stub/file-header region** (before segment 1 even starts) — not real code. See below. |
| 2 | `0x4689` | clean code |
| 3 | `0x89fa` | clean code; type never observed as a shipped resource |
| 4 | `0xfc56` | clean code |
| 5 | `0x8b26` | clean code; type never observed as a shipped resource |
| 6 | `0x444` | **data, not code** — overlaps the segment-size table; type never observed |
| 7 (audio) | `0x8b26` | **identical to type 5's handler** — shared create logic. **Doubtful (2026-07-28):** reading `0x8b26`'s body shows sprite-shaped work (resource-header byte `+9` kind test, `JUNGS01` ord 20 blit, rect intersection via `0x867e`/`0x63c8`), which does not fit audio. Either the `case_index = type − 1` mapping is off for this entry or type 7 is created elsewhere; re-verify before relying on it |
| 8 | `0x654` | data/garbage-looking; type observed only once (`JUNGLE.BIN`) |
| 9 (script records) | `0xead1` | clean code — **anchor** |
| 10 | `0xd8d1` | clean code; heavily used (up to 3149 instances in `JUNGHIPP.BIN`) |
| 11 | `0xd88b` | clean code; rare (2–26 instances) |
| 12 | `0xdb0b` | clean code; type never observed as a shipped resource |
| 13 | `0x5a74` | clean code; heavily used (up to 349 instances) |
| 14 | `0x7689` | **near-no-op** (immediate return-with-cleanup) despite being the single most common resource type in several `.BIN`s (up to 936 instances) |
| 15 (script objects) | `0x8bf4` | clean code, busiest body — **anchor** |
| 16 | `0x8bd0` | clean code; moderate use (26–58 instances) |

**Type 1 (sprite) has no real create case — confirmed, not a misread.**
Directly disassembled `0x254`: `push cs; pop ds; mov ah,9; int 0x21; mov
ax,0x4c01; int 0x21` — the classic MS-DOS "print string, then
`ExitProcess`" idiom, i.e. genuinely inside this NE file's leftover DOS
stub ("This program requires Microsoft Windows"), which sits before the
real code segments in the file layout. The dispatcher trio was written to
cover 16 resource type slots; this title's scripts never issue a tag-0x02
create for type 1, so that slot's table entry is uninitialized
leftover/dead data rather than a bug. **Confirmed 2026-12-03 and the
"binding" story retracted:** type-1 resources become objects only as
animation frames of a type-15 (`S_009` is called from exactly one place,
type-15 instantiate). Tag 0x3B/0x3C is INI profile I/O — see the retraction
above.

**`0x7698` = destroy-object dispatcher**, same index arithmetic and
16-entry table shape, table at `0x64d0`. Type 1's destroy entry (`0xff`)
is *also* inside the file-header region — dead for the same reason.
Notably, **type 11's destroy entry is an explicit `0x0000` NULL
sentinel** — no destroy handler exists for that type at all (consistent
with its low, sporadic instance counts). Full table in DB
`jump_table_7698` (target addresses only this pass; case bodies not yet
individually decompiled — see TODO follow-up below).

**`0x79D3` = "third" dispatcher, role now inferred (not fully proven):**
same index-arithmetic idiom, table at `0x67f8`. Read its full body at the
one entry point sampled (ends by setting `bx` to 0 or 1 across several
branches — e.g. `cmp word es:[si+4],1` / `cmp word es:[si],1` /
`cmp word es:[si+6],1` gating which branch sets `bx` — then `ax = bx` as
the return value): this reads as a **per-type boolean predicate**
("is this resource ready/valid?", testing type-specific flag/count
fields), not a create/destroy operation. Two of its 16 table entries are
explicit sentinels rather than real code: type 2 → `0xFFFF`, type 3 →
`0x0000`; **type 14 → `0x0000`** (no predicate at all for the single most
common on-disk resource type, echoing that type's near-no-op create
case). Full table in DB `jump_table_79d3`; individual case bodies not
yet decompiled to confirm the predicate hypothesis precisely — flagged
as a follow-up, not asserted as solved.

**Follow-up (not done this pass):** the create/destroy/third case bodies
beyond the two anchor types (9, 15) haven't been individually pulled
through `pdg`/read as C — the table above only reflects
disassembly-level triage (clean-code vs. data vs. duplicate vs. null).
Full per-type struct recovery (the "Resource types 10/13" TODO item)
should now read the *specific* case body for each type of interest using
this confirmed mapping, the same technique that recovered the S_ blit
primitives' arguments this session (read the caller/case body, the
struct fields fall out of what it reads from the raw resource bytes and
writes into the runtime object).

### JUNGR01 `RESCREATEWAVEEVENT`/`RESENUMRESOURCES` (2026-07-27)

Traced two small JUNGR01 exports, first pass into the audio side (TODO's
"A_ channel struct" item). **Address correction along the way:** a prior
join between the `entry_points` and `exports` DB tables had an off-by-one
— `RESCREATEWAVEEVENT` is ordinal 5 at `0x0b3e`, *not* `0x1fcc` as an
earlier note claimed; `0x1fcc` is actually ordinal 6, `RESENUMRESOURCES`.
Confirmed both via `rizin -qc iE JUNGLE/JUNGR01.DLL` directly rather than
trusting the join — worth doing that check before citing any address from
this table pairing again.

**`RESENUMRESOURCES` (`0x1fcc`) = generic enumerate-with-callback.** While
`*(obj+0x192) != 0` (event count), loop index `0..count-1`: fetch a
10-byte record via `func_0x000013d8(index, obj)` — a banked-array
indexer, bank size 6500 (`0x1964`) records, per-bank far-pointer array at
`obj+8` (`{offset@+8, segment@+10}` per bank slot, 4-byte stride) —
then invoke the caller-supplied callback (3rd arg, called through a
function pointer), stopping early the moment the callback returns 0.
Classic `EnumXxx`-shaped API; the "resource" in the name likely refers to
event/cue records within one audio channel's table, not 7L container
resources.

**`RESCREATEWAVEEVENT` (`0x0b3e`) = builds one hardcoded event
descriptor per channel — not a general constructor despite taking 3
args.** Clears channel field `+0x18e` (new field, adjacent to the
already-known `+0x192` event-count field — both sit inside the
previously-flagged `+0x179..+0x197` channel range, extending it).
Allocates/inits a 40-byte local buffer via `func_0x00001410(0x1c=28, 0,
&buf)`; if that and `func_0x000009a0(obj)` both succeed, pokes six fixed
words into the buffer's tail — `0x72, 0x205, 0x106, 0x20f, 0x5a, -1` —
and hands the whole buffer to an unresolved far call (`lcall`/`0xffff`
placeholder pattern, same as elsewhere this session; arg `0x1fb`, real
target not chased). The six constants don't match any Windows message or
MM API constant I can place with confidence — left as unresolved rather
than guessed.

**Neither export is C++-mangled or touches `TAGRESAUDIOINFO`** — that
struct is specific to the separately-mangled `AUDIO_READ`/`AUDIO_REWIND`/
`AUDIO_DONE` exports (ords 57/52/54), traced next.

### JUNGR01 `AUDIO_READ` (2026-07-27)

**Another address correction, same bug class as the previous note:**
`AUDIO_READ` is ordinal 57 at `0x0a02`, *not* `0x3158` — that address is
ordinal 58, `SWINMALLOC` (a thin `GlobalAlloc` wrapper: flags
`0x2002` = `GMEM_MOVEABLE|GMEM_ZEROINIT`, unresolved far call = the
alloc, then a second call on success that's almost certainly
`GlobalLock`). Confirmed both via `rizin iE` directly.

**`AUDIO_READ` = `long AUDIO_READ(TAGRESAUDIOINFO *info, int *buf, long
count)`** (matches the mangled signature exactly). Traced:

1. Dereferences `info` through the same var-param/shared-frame idiom seen
   in `func_0x00002f1e` earlier this session (the first arg is the
   *address of* the caller's pointer variable, not the pointer itself).
2. Saves and zeroes `info+4`/`info+6` for the duration of the call.
3. **Writes the caller's count/position argument into `info+0x18E`** —
   the exact same field `RESCREATEWAVEEVENT` clears at setup (previous
   note). Cross-confirms `+0x18E` as a **read position/cursor field**,
   shared between the event-cue system and the raw byte-stream read
   path — not two coincidentally-adjacent fields, the same one.
4. Delegates the actual I/O to `func_0x00001410` — **the same helper
   `RESCREATEWAVEEVENT` calls**, now confirmed (via two independent
   callers) as a shared low-level read primitive, plausibly a wrapper
   around `RESREADDATA`/`RESSEEKRESOURCE`. Not traced itself yet.
5. Writes `info+0x18E` back out to the caller after the call — so it's
   an in/out position parameter, advanced by the read.
6. Restores `info+4`/`info+6`.
7. A second unresolved far call (`0,1,0,0,info[0]`) produces the actual
   32-bit return value, unless step 4 failed, in which case the return
   is forced to 0.

Net: `AUDIO_READ` is a thin position-tracking wrapper, not where the
actual codec/decode work happens — that's inside `func_0x00001410` and
the still-unresolved far call at the end, both open follow-ups.

### `func_0x00001410`: audio reuses the sprite decompressor (2026-07-27)

Traced the shared reader both `RESCREATEWAVEEVENT` and `AUDIO_READ`
delegate to. **Major cross-confirmation: audio resource loading and the
already-solved sprite/container decompression machinery are the same
code**, not just structurally similar.

`func_0x00001410(info, ...)` dispatches on flag byte `info+0x116`
between two read strategies:

- **`func_0x00001314`** (flag set) — a **4 KB circular-buffer streaming
  reader**. Each iteration clamps the read to whatever space remains
  before offset `0xFFC` in the buffer, reads that chunk via
  `func_0x00000a13`, advances the **shared position cursor `info+0x18E`**
  (same field `AUDIO_READ`/`RESCREATEWAVEEVENT` touch), and on crossing
  the `0xFFB` boundary calls a refill pair (`func_0x000005ea`/
  `func_0x0000053a`) then resets the cursor to 0 — a real ring buffer,
  presumably for streamed (CD/disk, real-time) playback rather than
  fully-preloaded audio.
- **`func_0x00000caa`** (flag clear, the default/direct path) — tests
  **the exact same `*(header+9) & 0x80` compression flag** used by
  `S_015`/`S_019` in the JUNGS01 blit pipeline (this session's earlier
  work), on a header pointer with the identical shape to the already-
  solved 20-byte type-1 sprite header (`u16 0x0014, width, stride,
  count, flags=0x8000, ...`). Its decompiled pseudocode is corrupted by a
  function-boundary mis-detection (heavy `unaff_BP`/`unaff_SI`/`unaff_DI`
  noise, same issue class as `func_0x00002f1e`/`func_0x00002fe6`
  earlier this session, and it even spliced in a *separate* function
  starting at `0xD80`) — re-read directly from raw asm (`0xCAA`'s real
  body ends at `0xD7D`, `ret 0xa`):
  - **flag SET (compressed)**: calls **`0xBC0` directly — the already-
    solved sprite RLE decompressor from `RESEXPANDBITMAP`'s chain
    (2026-07-06 finding)** — then clears the top bit of that same flag
    byte (the documented "decompress once, cache" behavior), and jumps
    straight to the shared tail. No I/O, no notification — the data is
    already resident, only RLE expansion is needed.
  - **flag CLEAR (uncompressed)** — the more elaborate path: copies the
    20-byte header verbatim (`rep movsw`, 10 words), computes a 32-bit
    file position from the info struct's `+0x1b2` field, then calls a
    **real internal far function at segment `0x43f`, offset `0x218c`**
    (JUNGR01's own segment 2 — not yet named, the actual disk-read
    primitive) to fetch the bytes. Only if that succeeds does it call
    **`func_0x00000c54`** (traced previous session turn — a guarded
    `SendMessage`) with args `(info, 0x590)` — `0x590` is a literal
    message-ID constant, not yet identified — and then release a scratch
    buffer via **`WINFREE`** (JUNGU01 ordinal 11; the `lcall 0,0x49f`
    I'd initially tried to chase as an internal address was actually an
    *unresolved relocated import* — same placeholder pattern as the
    `SendMessage` call, resolved the same way via `relocations`;
    confirmed a `GlobalFree`-style deallocator, the counterpart to
    `SWINMALLOC` found earlier — clears the handle to 0 on success).

**Conclusion: `0xCAA`/`0xBC0` are not sprite-specific.** They're the
engine's generic "read this resource's bytes, decompressing via the RLE
codec if the header says so" primitive — shared verbatim by sprite
loading (`RESEXPANDBITMAP`) and audio loading (`AUDIO_READ` →
`func_0x00001410` → `func_0x00000caa`). This strongly supports (though
doesn't yet directly prove for type-7 specifically) the TODO's "confirm
13/15 compression codec (bit-15-flagged first words)" hypothesis being a
*general container convention* rather than something to verify
type-by-type — worth checking first when that item is picked up.

### Segment 2 `0x218c` (file offset `0x2b1c`): scatter-list reader (2026-07-27)

Traced the internal far call `0xCAA`'s uncompressed branch makes.
**`0x43f` was itself unrelocated placeholder bytes** — `relocations`
shows a `segment`-type fixup patching that word to point at segment 1
(the same segment this code lives in), so `0x218c` is a
**segment-relative offset**, not a raw file offset: real address =
`seg1.file_offset (2448) + 0x218c = 0x2B1C`. (General lesson, worth
repeating: any `lcall SEG, OFS` where `SEG` isn't a recognizable
placeholder like `0`/`0xffff` still needs a `relocations` check before
trusting it — it can be an *intra-module* segment fixup rather than a
literal value.) Not previously seeded in the DB; decompiled live
(`af`+`pdg`) for this trace.

**This is a scatter-list / chunked-descriptor reader, not audio-specific
— matches the pattern from `0xCAA`/`0xBC0`: what looks like an
audio-loading detail turns out to be shared resource-system
infrastructure.** Loop body, each iteration:

1. Dereferences a descriptor pointer (`*_arg_ch`, a far pointer argument
   that advances each iteration) and splits it: **top 3 bits (`&
   0xE000`) = a source-type tag, low 13 bits (`& 0x1FFF`) = a length**
   for this chunk.
2. Dispatches on the tag:
   - **`0xE000`** — terminator/sentinel: return 0 or 1 depending on
     whether the requested total length was fully consumed.
   - **`0x0000`** — plain in-memory chunk: calls **`COPYHUGEBYTES`**
     (JUNGU01 ordinal 2, resolved via `relocations` the same way as
     `SendMessage`/`WINFREE` — a segment-crossing/`>64K` memory copy
     helper) to copy it directly.
   - **`0x2000`** — calls **`func_0x00024774`** (internal, not traced).
   - **`0x4000`/`0x6000`/`0x8000`** — maps to a small type constant
     (`0x10`/`0xB`/`0xC` respectively), calls **`func_0x00024da8`** then
     **`func_0x00002fca`** (both internal, not traced) — a shared
     handler parameterized by which of the three tags fired.
   - anything else: return 0 (unsupported tag).
3. Advances the descriptor pointer past the consumed chunk, accumulates
   the destination position (32-bit, `arg_8h`/`arg_ah` pair) and
   decrements the remaining requested length (`arg_6h`/stack pair), then
   loops.

Reading: a resource's data isn't necessarily one contiguous block — it
can be described as a **list of chunks of different backing kinds**
(plain memory vs. at least three other device/source types, tag values
suggestive of a driver or disk/CD track selector), and this function is
the generic "walk the list, copy/fetch each chunk however its tag says
to" primitive.

### `func_0x00024774`: a new byte-run compression codec (2026-07-27)

Traced the `0x2000`-tag handler from the scatter-list reader above.
**Address resolution note, same pattern twice now:** the call site was
`lcall 0x220c, 0x26b4` — both halves unrelocated placeholders (the "name"
`func_0x00024774` that `pdg` prints is rz's real-mode linear encoding,
`segment*16+offset`, of that *unresolved* far pointer, not a usable
address by itself). `relocations` shows the segment word is another
`internal_ref` → segment 1 (this same segment), so the real address is
`seg1.file_offset(2448) + 0x26b4 = 0x3044`. Not previously seeded;
decompiled live (`af`+`pdg`).

**This is a distinct, previously-undocumented byte-run compression
codec** — structurally different from the sprite's row-based RLE
(`0xBC0`), though the same fill/literal-run *idea*. Signature:
`int32 decode(uint16 srcLen, dest_far, src_far)` (returns bytes
written). Grammar, read from the control flow directly:

- Read opcode byte `c` from the source stream.
- **`c == 0`**: end of the byte-opcode run of records — drop into a
  16-bit-value record instead: read a signed `int16 v` (and skip a
  3-byte record), then:
  - `v < 0`: **literal run** — copy `|v|` bytes verbatim from source to
    dest.
  - `v >= 0`: **fill run** — read the next source byte as a value, write
    it `v` times to dest.
- **`c` in `1..200`**: **fill run** of length `c` — read next byte as
  value, write it `c` times.
- **`c` in `201..255`**: remaps via `(c + 0x38) & 0xFF` to a small count
  `1..55`, then **literal run** — copy that many bytes verbatim.
- Repeat until a `0` opcode is consumed via the value-record path, or
  the destination pointer reaches the pre-computed end (`src_far +
  srcLen`, i.e. the *source* bound, not dest — bounds checked against
  the read cursor `puVar7`, worth double-checking on a from-scratch
  re-derivation before hard-coding into a decoder).

Net: this is a real, decodable RLE variant (fill-run + literal-run,
byte-oriented, no row/width awareness unlike the sprite codec) — a
strong candidate for the actual **type-7 audio compression codec**,
since it's reached specifically through the audio read path's
`0x2000`-tagged scatter chunks.

**Cross-check against real type-7 bytes (2026-07-27): partially
validated, not fully confirmed.** Extracted all 99 type-7 resources from
`JUNGMAIN.BIN` (`parse7l.py extract`; the 256-count in the tool's own
progress message is misleading — it prints `i+1` from the last loop
index, actual output was all 2595 resources including 99 of type 7) and
ran the derived grammar against 5 samples (7–11 KB each) as a standalone
Python re-implementation, starting at byte 0 of the raw extracted file:

- **The plain opcode paths (fill-run `1..200`, literal-run
  `201..255`) decode cleanly and arithmetically check out.** E.g.
  `res0850_t07.bin` starts `09 9c a8 19 23 17 …`: fill 9×`0x9c`, fill
  168×`0x19`, fill 35×`0x17` — running output length 212 bytes,
  exactly `9+168+35`, before anything goes wrong. One sample
  (`res1726_t07.bin`) decoded 1079 input bytes into a very plausible
  63860 output bytes (≈59× expansion) via this path alone before
  hitting the next issue — a strong signal these opcodes are real.
- **The `0x00`-triggered "extended 16-bit value" record consistently
  produces nonsensical lengths.** In `res0850_t07.bin`, byte 6 is
  `0x00`; the following two bytes (`33 ac`) read as a little-endian
  `int16` = `-21453`, which I'd derived as "negative → literal-copy
  `21453` bytes" — impossible from a 7194-byte file. **All 5 samples
  tested hit this exact failure class** (not random garbage, not
  varied failure points — the same specific branch every time),
  strongly suggesting a **specific mis-derivation in that one branch**
  of the grammar (wrong field width/sign/offset, or the record means
  something other than an extra-large literal/fill length — e.g. a
  skip/seek amount, an end-of-block marker with a differently-scaled
  field, or something read from a different pointer than I assumed)
  rather than the codec being wrong wholesale, given how cleanly the
  ordinary opcode paths check out first.

**Conclusion: keep the fill-run/literal-run grammar (opcodes `1..255`)
as reasonably confirmed; treat the `0x00`-opcode extended record as
still open** — needs a raw-asm re-derivation of exactly what `puVar6`/
`puVar7` point to at the moment of that branch (the `pdg` pseudocode's
`goto`-heavy control flow is easy to misread there, same class of risk
as the boundary mis-detection issues hit earlier this session, though
this looks like a genuine misreading on my part rather than a decompiler
bug). Standalone test script + method: extract via `tools/parse7l.py
extract`, decode candidate bytes with a from-scratch Python
re-implementation of the traced control flow, check for internal
consistency (do lengths/positions make sense against the actual file
size) rather than trusting the decompile's variable names at face
value — same rigor the original sprite RLE grammar got verified with
back on 2026-07-06.

### `func_0x00024da8`: second codec's state initializer — likely LZW (2026-07-27)

Traced the `0x4000`/`0x6000`/`0x8000`-tag handler's first call from the
scatter-list reader (`func_0x00002b1c`). Same address-resolution pattern
as `func_0x00024774`: the printed name is rz's `segment*16+offset`
encoding of an unresolved far call (`lcall 0x22af, 0x22b8`); `relocations`
resolves the segment word to segment 1 again (same relocation entry
class as the earlier two calls — every far call in this routine targets
this same segment), real address `2448 + 0x22b8 = 0x2C48`. Not seeded;
decompiled live (`af`+`pdg`) — this one came back clean, no boundary
artifacts.

**`func_0x00024da8(type, ctx)` initializes a decoder-state struct, and
the numbers point strongly at LZW (variable-width-code compression),
not the fill/literal RLE from `func_0x00003044`:**

- `type` is clamped to `9..12` (defaults to `11` outside that range) —
  and `1 << type` gives `512..4096`, **exactly the classic 9-to-12-bit
  code range LZW implementations use** (GIF/TIFF/Unix-`compress`-style:
  start at 9-bit codes, grow as the dictionary fills, cap at 12 bits).
- Per `type`, writes 8 words into `ctx+0x20..0x2E`, each `(2^n−1)<<8`
  for `n=7..0` (type 9: `0x7F00,0x3F00,0x1F00,0xF00,0x700,0x300,0x100,0`)
  — 8 entries, matching the 8 possible bit-alignments within a byte; a
  textbook precomputed mask table for extracting a `type`-bit code from
  a packed bitstream starting at any of the 8 bit offsets.
- `ctx+0xE = (1<<type)-1` (the full code-space mask), `ctx+0x10 =
  (1<<type)-2` (a near-neighbor, plausibly the "clear dictionary" or
  max-valid-code sentinel LZW implementations reserve one code for).
- `ctx+0x12 = type`; zeroes several other state fields (`ctx+0xC/0x16/
  0x18/0x1A/0x1C`, byte `ctx+0x30`) — consistent with resetting a fresh
  decode session (bit position, current code, dictionary-fill pointer,
  etc., not yet individually identified).

**Confirmed (2026-07-27): genuine LZW, not just a suggestive number
pattern.** Traced two more hops. `func_0x00002fca` itself turned out to
be a generic outer driver — walks a sequence of length-prefixed
sub-records via a far-pointer cursor (`FS:ESI` source, `ES:EDI` dest,
loaded once via `lfs`/`les` outside the loop), delegating the real work
per record to **`func_0x00002e00`**, which is the actual decoder and is
unambiguously textbook LZW (the classic Welch algorithm, same family as
GIF/TIFF):

- `ctx+0x1C = 0x100` at the top — **`next_code = 256`**, the standard
  LZW starting point (codes 0–255 reserved for literal bytes, new
  dictionary entries begin at 256).
- Reads a variable-width code using exactly the mask table
  `func_0x00024da8` built (`ctx+0x1E` rotates 0,2,4,…,0xE through the
  8-entry table, matching the 8 bit-alignments).
- Compares the code against `ctx+0xE` (the `(1<<type)-1` sentinel from
  init) and returns on match — **end-of-information code**.
- Known code (`< next_code`): **walks a prefix chain backward**
  (`prefix_table[code] → code`, emitting `char_table[code]` at each
  step, bounded by a per-code length table) to reconstruct the string —
  the standard LZW string-decode algorithm.
- Unknown code (`>= next_code`): falls back to the previous string plus
  its own first character — **the classic "KwKwK" special case**, a
  detail specific enough to rule out any other algorithm.
- Grows the dictionary every iteration: `char_table[next_code] =
  firstchar; prefix_table[next_code] = prevcode; next_code += 1`.

**`GetNextCode` bit-reader precisely nailed down and empirically verified
(2026-07-27).** `ctx+0x12` = code width in bits (`type`, 9–12) — written
once at init, never inside `func_0x00002e00`, so this is a **fixed-width**
LZW variant: codes stay `type` bits for the whole decode, no growth as
the dictionary fills (unlike classic GIF LZW). `ctx+0xC` = the leftover
bit count from the last extraction, used as the shift amount for the
next one. Per code: fetch `mask_table[ctx+0x1E/2]` (the 8-entry table
`func_0x00024da8` built) and mask it against `ctx+0x30` (last call's
carry byte) to keep only its still-valid bits; advance the rotating
index `ctx+0x1E` for next time; read one fresh byte (a second if
`ctx+0xC+8 < codewidth`, i.e. the code straddles a byte boundary);
`new_bitpos = (8 or 16) − codewidth`; shift the assembled accumulator
right by `new_bitpos` to land the code in the low bits; store the
last-fetched byte as the new carry and `new_bitpos` back into `ctx+0xC`.

Verified against real behavior, not just read off the asm: wrote a
literal Python transliteration of the exact instruction sequence
(`sim_bitreader.py`, job scratch dir) and fed it synthetic streams of
`range(20)` packed at each of the four real code widths, using the
actual per-type mask tables from `func_0x00024da8` — **exact match at
all four widths (9/10/11/12)**. Confirms **MSB-first bit-packing**
(each code's bits enter the stream MSB-first, bytes filled MSB-first).
Also explains why the 8-entry mask table looks irregular across types
rather than a uniform countdown: it's precomputed per-`type` for that
width's own natural byte-realignment cycle (type 9 realigns every 8
codes/9 bytes; type 10's table is periodic with period 4; etc.), not a
generic bit-alignment formula.

**Three parallel tables identified, all indexed by code:** `ctx+0` =
prefix-code array (`int16`, the chain pointer), `ctx+4` = char array
(`byte`, the code's own emitted character), `ctx+8` = length array
(`byte`, string length for that code — used as the backward-walk loop
bound). `ctx+0x16`/`0x18`/`0x1A` = previous-code / current-code /
previous-code's-first-char scratch, used by the KwKwK case.

So this engine has **three distinct compression schemes**: row-based
sprite RLE (`0xBC0`), byte-run fill/literal RLE (`0x3044`), and now
confirmed LZW (`0x2e00`, driven by `0x2fca`, initialized by `0x24da8`)
— selected per-chunk by the scatter-list reader's tag byte. Worth
checking, when the resource-types TODO item is picked up, whether
type-13 (the TODO's other "confirm compression codec" target) or other
types route through this LZW path instead of the `0x3044` codec — the
type-7 samples cross-checked earlier this session matched the `0x3044`
grammar on their opening bytes, so LZW is likely reserved for specific
chunk tags/resource types rather than being type-7's primary codec.

### `func_0x00000c54`: conditional `SendMessage` (2026-07-27)

Traced directly from raw asm (the decompile was correct this time — only
2 real params — the "9-arg call" seen from `func_0x00000caa`'s side was
that caller's own decompile corruption, not this callee's). Tiny
function: `si = param1; if (*(si+2) != 0) { push *(si+2); push param2;
push 0,0,0; lcall far_target; }` — 5 pushed words total.

Resolved the far call via `relocations`: `USER` ordinal 111. Confirmed
against the real period `USER.EXE`
(`MS/vc10pro/MSVC10P/DEBUG/USER.EXE`, `rizin -qc iE`, same technique used
for the GDI ordinals earlier this session) = **`SendMessage`**. The 5
pushed words match `SendMessage(HWND, UINT msg, WPARAM wParam, LPARAM
lParam)` exactly once the 32-bit `lParam` is counted as two words
(`hwnd, msg, wParam=0, lParam=0:0`).

So `func_0x00000c54` is a **guarded notification call**: if a window
handle is registered at `*(param1+2)`, send it `param2` as a message
with zeroed `wParam`/`lParam`. Given the call site (the successful-read
tail of `func_0x00000caa`'s uncompressed branch) and that
`RESCREATEWAVEEVENT` (earlier note) registers a hardcoded 40-byte
descriptor ending in six otherwise-unexplained constants, this is a
strong candidate for **where that descriptor's hwnd/message-id actually
get used** — i.e. a completion notification back to some window each
time a chunk of uncompressed audio data is read. Not proven (the exact
values reaching `func_0x00000c54`'s two params from `func_0x00000caa`'s
corrupted call site still need a raw-asm re-read to confirm which
locals map to hwnd vs. message), but a clear next step.

### JUNGA01 = PCM mixer/resampler, not a codec (2026-07-28)

Read JUNGA01's playback core end-to-end. **JUNGA01 never decompresses
anything** — it is a Win16 `waveOut` front end plus a PCM format
converter/mixer. Consequences for the rewrite: the audio library's
equivalent is a resampling mixer, and the codec question belongs
entirely to the resource side.

**Imports (ordinals resolved against the period
`MS/vc10pro/MSVC10P/DEBUG/MMSYSTEM.DLL`, same technique as the GDI/USER
work):** `waveOutOpen/Close/PrepareHeader/UnprepareHeader/Write/Pause/
Restart/Reset/GetVolume/SetVolume/GetID/GetDevCaps` (402–420),
`midiOut*` (202–215), `auxGet/SetVolume` (350–353),
`timeSetEvent/timeKillEvent/timeGetTime` (602/603/607, 11 sites — the
mixer tick), `mciSendCommand` (701, CD audio). **No ACM imports at
all**, so no Windows-side codec is in play either.

**Device format negotiation** (`0x3780`–`0x380b`, file offsets):
- A static **12-entry × 6-byte capability table at `DS:0x116`**:
  `{u16 WAVE_FORMAT_* flag, u16 sampleRate, u8 channels, u8 bits}`,
  covering 11025/22050/44100 × mono/stereo × 8/16 bit — exactly the
  MMSYSTEM `WAVE_FORMAT_1M08…4S16` bitmask set. An index returned by
  `0x35c6` (not traced; presumably matches `waveOutGetDevCaps`'
  `dwFormats` against this table) selects an entry via `si = idx*6`.
- The selected entry is copied into the device/channel struct: cap flag
  → `+0x44`, then **`+0x4A..+0x59` is a literal `WAVEFORMAT`** —
  `wFormatTag = 1` **hardcoded (`WAVE_FORMAT_PCM`)**, `nChannels`
  `+0x4C`, `nSamplesPerSec` `+0x4E` (dword, high word forced 0),
  `nAvgBytesPerSec` `+0x52` = rate × blockAlign, `nBlockAlign` `+0x56`
  = `(bits>>3) × channels`, `wBitsPerSample` `+0x58`.
- `waveOutOpen(&hwo@+0x10, WAVE_MAPPER(-1), lpFormat=DS:+0x4A, 0,0,
  fdwOpen)` at `0x38c9`. A companion routine compares a *requested*
  format (far ptr arg; defaults to a static struct at `DS:0x106` =
  **22050 Hz mono 16-bit**) field-by-field against the open one and
  reopens only on mismatch.
- `waveOutWrite` at `0x2977` submits 32-byte `WAVEHDR`s from a ring of
  10-byte entries (`chan+8` cursor, advanced by 0xA; `chan+0xC` =
  queued count).

**Format converter / mixer** (`0x25bf` builds the descriptor, kernels at
`0x2361`/`0x23ef` = decimate, `0x2446`/`0x2522` = interpolate, driver at
`0x270f`). Conversion descriptor (`bx`): `[0]` src-is-16-bit, `[1]`
dst-is-16-bit, `[2]` src-stereo, `[3]` dst-stereo, `[4]` src frames per
dst frame, `[6]` averaging right-shift. Globals: `[0xE6]` dst bytes
remaining, `[0xEA]` src bytes remaining, `[0xEE]`/`[0xF6]` L/R 32-bit
accumulators, `[0xFE]`/`[0x102]` interpolation increments. Source is
`FS:ESI`, dest `ES:EDI` (386 32-bit offsets throughout). **8-bit PCM is
unsigned with 0x80 bias** (`ah = byte; eax -= 0x8000`), 16-bit is signed
(`movsx`). When src and dst formats match it skips the kernels entirely
and calls `COPYHUGEBYTES` (JUNGU01 ord 2). **The kernels recognise
exactly two source widths, 8 and 16 — there is no 4-bit path.**

**Streaming interface — `A_011` is a constructor, not a stop/free**
(correcting the earlier `dll_export_notes` entry). `A_011(farptr data,
far desc, chan)` takes a **14-byte callback descriptor**: `+0` = far
pointer to a data-provider callback, `+8` = optional far open/init
callback (invoked with `+0xC`), `+0xC` = user data. JUNGLE.EXE builds
one at `0x8cd5` with `+0` = **seg2:`0x818e`** (relocation-confirmed
internal fixup; file offset `0x936e`) and `+0xC` = the sound object,
then stores the returned handle at `obj+0x24`.

The provider callback (`0x936e`) is `long provider(u32 count, far dest,
obj)`: returns 0 if `obj+0x20/0x22` (32-bit bytes remaining) is less
than `count`, otherwise **`COPYHUGEBYTES`s `count` bytes verbatim** from
the cursor `obj+0x10/0x12` into JUNGA01's buffer, decrements remaining
and advances the cursor. **No decode, no unpacking** — whatever those
bytes are, they are already what the mixer treats as PCM.

### Type-7 resources are 4-bit coded audio; earlier codec hypothesis disproven (2026-07-28)

**The prior session's working theory — that type-7 blobs are compressed
with the `0x3044` byte-run codec — is disproven by the data itself.**
Extracted all 99 type-7 resources from `JUNGMAIN.BIN` (4.14 MB of the
container's 7.1 MB; type 1 sprites are 2.93 MB, everything else is
noise-level) and measured them:

| statistic | value | reading |
|---|---|---|
| byte `0x00` | 5.53% | most common byte by 3× |
| byte `0x80` | 1.56% | rules out **unsigned** 8-bit PCM (silence would dominate) |
| byte `0xFF` / `0xFE` / `0x7F` | 0.125% / 0.019% / 0.010% | rules out **signed** 8-bit PCM (−1/−2 should mirror +1/+2) |

The nibble histogram is the decisive evidence — low nibble vs. high
nibble, over all 4.1 MB:

| nibble value | 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 |
|---|---|---|---|---|---|---|---|---|
| `0..7` | 15.13 | 11.17 | 9.21 | 7.31 | 4.38 | 2.42 | 1.24 | 1.48 |
| `8..F` | 11.08 | 11.04 | 9.03 | 7.06 | 4.28 | 2.36 | 1.23 | 1.58 |

Near-perfect mirror symmetry about bit 3 with a monotone-decaying
magnitude distribution = **4-bit sign-magnitude samples, 2 per byte**
(bit 3 = sign, bits 0–2 = magnitude). Compressed output (RLE or LZW)
would not be symmetric in that way, and the earlier "the fill/literal
opcodes decode cleanly for the first few records" observation is just
what small random bytes look like when fed to a run-length grammar —
which is also why all 5 samples then failed at the same branch.

Interpreting the nibbles **as the signal** (sign-magnitude, no
integration) gives speech-like spectra — centroid 1.0–2.0 kHz, energy
concentrated 300 Hz–3 kHz, <5% above 5 kHz, consistent with ~11 kHz
sampling. **Integrating them as deltas is wrong**: cumulative-sum
decoding puts essentially 100% of the energy below 1 kHz (pure
low-frequency wander), so this is not plain fixed-step DPCM at the
byte-stream level. The most likely reading is ADPCM-style
sign+magnitude excitation with a step that varies, but the exact step
law is **not yet derived** (see open question below).

**RESOLVED later the same day — see "Type-7 = IMA ADPCM" below.** The
4-bit reading was right; the two guesses in the rest of this paragraph
were not. There *is* a header (28 bytes), and the decoder lives in
JUNGA01 after all, in a far function the instruction scans below could
not see because it never touches a nibble mask.

**Open question, sharply narrowed:** no binary in the game contains a
4-bit unpack loop (`and *,0xF` / `shr *,4` in every encoding, plus the
IMA/OKI/MS-ADPCM step and coefficient tables, all scanned across all
five binaries — the only `and al,0xF` hits are MIDI channel masking in
JUNGA01 and FP-library status decoding in JUNGU01). Since the play path
copies bytes verbatim and JUNGA01 mixes only 8/16-bit PCM, **the
expansion must happen when the sound object is built** — i.e. whoever
fills `obj+0x10/0x12` (data cursor) and `obj+0x20/0x22` (byte count) for
audio objects is writing into an already-expanded buffer. Next session:
find that writer (start from the `A_011` call site at `0x8cf7` in
JUNGLE.EXE and walk back to where `obj+0x10` is initialised), and
consider that the decoder may be table-driven (a 256-entry word LUT
mapping a packed byte to two output samples needs no nibble
instructions, which would explain the negative opcode scan).

**Also note — WRONG, corrected below:** this session concluded type-7
blobs have no header, because the first words vary freely across the 99
resources. They vary because the *first field is the length*; every
other field is constant. There is a 28-byte header.

### Type-7 = IMA ADPCM; 28-byte wave header; decoder at JUNGA01 `0x4590` (2026-07-28)

Closes the last open piece of the audio track. Two independent
derivations met in the middle: the container side (parse the 628 type-7
resources' leading bytes) and the binary side (walk `A_011`'s data
argument into JUNGA01 and find who consumes it).

**Type-7 resource header — 28 bytes, then the coded payload.** Identical
in all **628** type-7 resources across all 13 `.BIN` containers:

| off | type | value | meaning |
|---|---|---|---|
| +0x00 | u32 | `size - 28` | payload byte count (only varying field besides +0x0A) |
| +0x04 | u16 | 0 / 1 / 0x100 / 0x101 | two flag bytes, see below |
| +0x06 | u16 | 1 | payload is coded |
| +0x08 | i16 | see below | **playback priority** (was wrongly recorded as always 0) |
| +0x0A | u16 | unique, monotone | serial/sound id (`0x8B67…` in JUNGMAIN) |
| +0x0C | u16 | 1 | `wFormatTag` = WAVE_FORMAT_PCM |
| +0x0E | u16 | 1 | `nChannels` |
| +0x10 | u32 | 22050 | `nSamplesPerSec` |
| +0x14 | u32 | 44100 | `nAvgBytesPerSec` |
| +0x18 | u16 | 2 | `nBlockAlign` |
| +0x1A | u16 | 16 | `wBitsPerSample` |

`+0x0C..+0x1B` is a literal 16-byte `PCMWAVEFORMAT` **describing the
decoded stream**, and it is copied verbatim (`rep movsw`, 8 words) into
the channel struct at `chan+0x4C` by JUNGA01 `fcn.00002d16` — which is
what pins the field offsets. The same function derives:
`chan+0x78 = (hdr+4 >= 1)`, `chan+0x7B = (hdr+5 >= 1)`,
`chan+0x72 = (hdr+5 == 0 ? hdr+8 : 0)`, and
**`chan+0x7F = (hdr+6 >= 1)` = "payload is coded"**; when that is set it
also sets **`chan+0x80` = 2 if `wBitsPerSample == 16` else 1**, the
left-shift that converts a *coded* byte count/position into a *decoded*
one. Shift 2 with 16-bit mono output = **4 bits per sample**, and the
same rule gives 4 bits/sample for an 8-bit device. Every other use of
`chan+0x80` in the DLL (0x2FEC, 0x3122, 0x32F8, 0x3E88, 0x40BA) is that
same coded→decoded rescale for seek/duration math.

**How the pointer gets there:** JUNGLE.EXE `fcn.00008C92` (the
media-object playback starter) calls `A_011(chan=[0xE1C], desc=ss:&d,
data=[obj+2]:[obj+0]+2)`. `obj+0/+2` is a far pointer to the in-memory
resource block; the `+2` skips a 2-byte block prefix, landing exactly on
the 28-byte header. `A_011` (`0x2F4C`, `retf 0xA`) allocates the channel
(`0x2C0C`), optionally fires the descriptor's init callback, then calls
`fcn.00002D16` with `(chan, descFar, dataFar)`.

**Decoder: far function at JUNGA01 file offset `0x4590`**, called from
`0x32EF` only when `chan+0x7F` is set, as
`decode(stereoFlag, u32 srcBytes, far src, far dst, &chan+0x5C)` — dst
is the device's mix buffer (`device+0x16/0x18`), and afterwards the
channel's source pointer is repointed at that buffer and its count set
to `srcBytes << chan+0x80`. It is **textbook 4-bit IMA/DVI ADPCM**, two
nibbles per byte, **low nibble first**:

```
delta  = DELTA[index + (n & 7)]          ; DS:0x1E0, zero-extended word
if n & 8: delta = -delta
pred  += delta ; clamp to [-32768, 32767]   (clamped BEFORE the index update)
index += ADJ[n & 0xF]                     ; DS:0x770
        ; clamp to [0, 0x2C0]
emit int16 pred
```

The two tables are the standard IMA constants, pre-expanded:

- **`DS:0x1E0`** = 89 × 8 = **712 words**, entry `(index + magnitude)`,
  holding the fully evaluated IMA reconstruction
  `step>>3 (+ step>>2 if m&1) (+ step>>1 if m&2) (+ step if m&4)` for the
  89-entry IMA step table. Regenerating it from those constants
  reproduces JUNGA01's 712 words **byte-for-byte** (verified). The last
  rows exceed `int16`; the decoder reads them zero-extended
  (`xor eax,eax; mov ax,[bx+0x1E0]`), so they are unsigned.
- **`DS:0x770`** = the 16-entry IMA index table `[-1,-1,-1,-1,2,4,6,8]`
  (duplicated for the sign bit) **pre-multiplied by 8**, because "index"
  here is a word offset into the big table, not a 0..88 step number.
  Hence the clamp `0x2C0` = 88 × 8 = the last step.

**State** = `chan+0x5C..0x67`: `i32 pred_L`, `i32 pred_R`, `u16 idx_L`,
`u16 idx_R`. It is zeroed (`rep stosb`, 12 bytes, at `0x30E5` and
`0x337A`) whenever the stream rewinds, so **a resource is one continuous
ADPCM stream with no per-block preamble** — nothing like the WAV
IMA-ADPCM block format. The stereo path (`0x46A9`) exists in the library
but is unused by this title (every shipped resource is mono).

**Verification:** `tools/audio7l.py` decodes **628/628** type-7
resources across all 13 containers (~37 minutes of audio), zero format
rejects. Output is well-behaved 16-bit speech/music: RMS ≈ −16 dBFS,
9 clipped samples out of 8.27 M in JUNGMAIN, per-resource DC offset
within ±400, zero-crossing rate 1.0–1.5 kHz.

**Why previous scans missed it:** the nibble masks live in *registers*,
not immediates. The decoder does `mov ebx,7` / `and bl,dl` (`66 BB 07 00
00 00`, `22 DA`) and `mov bx,0xF` / `and bl,dl`, plus `test dl,8`
(`F6 C2 08`) for the sign, then `shr dl,4` (`C0 EA 04`) to expose the
high nibble. A byte-pattern search for `and *,0xF` therefore finds
nothing anywhere in the file, which is exactly what the previous session
observed and (reasonably) read as "no 4-bit unpack loop exists".
The 256-entry-LUT theory was also wrong, and provably so: no separable
byte→two-samples table exists in any of the six binaries.

**Rewrite note:** the original expands ADPCM into a full decoded buffer
(4× the coded size — ~16 MB decoded for JUNGMAIN's 4.1 MB) or streams it
per mix block depending on `chan+0x78` and a free-memory test at
`0x2E12`. A modern port can decode on the fly; the state is 12 bytes.

### Resource-index offsets are absolute — `HEAP_BASE` bug fixed (2026-07-28)

> **Superseded in part on 2026-07-29** — see "The index has TWO address
> spaces" below. This section is correct for the *media* types (1/2/4/7/8),
> which is everything `render7l.py` and `audio7l.py` touch, so its evidence
> and its fix both stand. It is wrong for types 9/10/11/13/14/15/16, whose
> offsets are relative to slot 5. In particular the "resource 0 overlaps the
> container header" observation below has a mundane explanation: resource 0
> is the first 329 bytes of slot 5, not of the file.

Found while writing `audio7l.py`. The index record's `offset` field is an
**absolute file offset**, not relative to the 0x110 heap base:

- For all 13 shipped `.BIN`s, `max(offset + size)` equals the index
  table's own file offset **exactly** — the heap is `[0, index)`.
- Resource 0 is always type 14, 329 bytes, at offset 0, i.e. it overlaps
  the container header (the slot table at 0xBE ends at 0x106). So 0x110
  has no structural role at all.
- Type-7 headers and type-1 sprite headers parse cleanly at the raw
  offset and are garbage at `+0x110`.

`parse7l.py cmd_extract` and `render7l.py` were adding 0x110.
`render7l.py` still produced valid sprites because it rescans for the
`14 00 … 00 80` magic inside the shifted blob and finds the *next*
sprite — so its output was real but **misattributed and lossy**. Fixed;
the `HEAP_BASE` constant is gone. Evidence the fix is right:

| | before | after |
|---|---|---|
| sprite header found at chunk offset 0 | rarely | **122/123 (OPTS), 1859/1861 (MAIN)** |
| OPTS sprites rendered | 118 | **122** |
| MAIN sprites rendered | 1700 | **1858** |
| validation failures | 0 | 0 |

Pixel output for sprites that survived both versions is byte-identical;
only the resource index in the filename changed (e.g. OPTS `uid8b3d` was
labelled res0108, is really res0110). The remaining 2–3 type-1 chunks per
container that yield no sprite are **uncompressed** ones (flags `0x0000`,
800×600 backgrounds); `render7l.py`'s scan only accepts `0x8000`.

All 13 containers now batch-render clean: 11,475 sprites, 0 validation
failures.

### `0x3044` byte-run codec: signature correction (2026-07-28)

Re-read from raw asm (`retf 0xC`, three args). The earlier note had the
argument order and the terminator record wrong:

- Real signature: **`int32 decode(u32 srcLen, far src, far dest)`** —
  `src` is arg 2 (`lds si,[bp+0xA]`), `dest` is arg 3
  (`les di,[bp+0xE]`), and `srcLen` is a **dword** at `[bp+6]`, not a
  `u16`. The loop bound is `ebx = srcLen + src`, compared against the
  **source** cursor (`cmp ebx,esi; jg`), confirming the earlier
  suspicion that bounding is on the read side. Return value is
  `dest_end − dest_base`, i.e. bytes written.
- Opcode `c` in `1..200` = fill run of length `c`; `c` in `201..255` =
  literal run of length `c − 200` (equivalent to the earlier
  `(c+0x38)&0xFF`); `c == 0` reads a signed `int16 v`, negative → literal
  run of `|v|`, non-negative → fill run of `v`. **There is no "skip a
  3-byte record"** — that part of the earlier note was a misreading.
- Both runs are implemented word-at-a-time (`shr cx,1` + odd-byte
  `stosb`/`movsb` then `rep stosw`/`rep movsw`).

The grammar is therefore fully recovered; it is simply **not the type-7
codec**. It remains the handler for `0x2000`-tagged scatter-list chunks,
so it is still live for whatever resource types route through that tag.

### `AUDIO_READ`'s unresolved far calls = `mmioSeek` (2026-07-28)

Closing an open item from the previous session: both unresolved
`lcall`s in `AUDIO_READ` (`0xa3b` and `0xa70` in JUNGR01) resolve via
`relocations` to **MMSYSTEM ordinal 1214 = `mmioSeek`** (name confirmed
against the period MMSYSTEM.DLL). The pattern is
`mmioSeek(hmmio, pos, SEEK_SET)` before the read and
`mmioSeek(hmmio, 0, SEEK_CUR)` after it, whose result becomes the
function's 32-bit return value and is written back to the caller's
position field. So **JUNGR01's whole resource I/O layer is built on
Windows MMIO** (`mmioRead`/`mmioSeek`/`mmioOpen`), not on raw file
handles — worth remembering when reading the other RES\* exports.

### The index has TWO address spaces; slot 5 fully decoded (2026-07-29)

**The finding that unlocks resource types 9/10/11/13/14/15/16.** The index
record `{u16 type, u32 offset, u32 size}` does not use one address space —
the resource *type* selects which:

| space | types | `offset` is relative to | tiles |
|---|---|---|---|
| media | 1, 2, 4, 7, 8 | start of file (absolute) | `[286, slot0_offset)` |
| directory | 9, 10, 11, 13, 14, 15, 16 | **slot 5's file offset** | `[0, slot5_size)` |

Both spaces tile **exactly** — zero overlaps, zero gaps — in all 13
shipped containers, and each space's `max(offset+size)` equals its
boundary exactly (`slot0_offset` and `slot5_size` respectively). That
double coincidence across 13 files is the proof; the 286-byte leading gap
in the media space is the container header.

The previous session's "offsets are absolute" conclusion was right for the
media space (which is all `render7l.py`/`audio7l.py` touch, so both remain
correct) and wrong for everything else. It also explains the odd note that
"resource 0 is always type 14, 329 bytes, at offset 0, i.e. it overlaps the
container header": it never overlapped anything — it is the first 329 bytes
of slot 5.

**Consequence: slot 5 is not one flat command stream.** It is a second heap
of small typed records. That is why `parse7l.py dis`, which then walked the
whole blob, plateaued at 64–99% coverage: the bytes it could not frame
belong to resource types with different framing rules. (`dis` was reworked
per type-14 resource on 2026-07-31 and now reaches 100%.) Walking each
resource *individually*, from its own offset 0, frames the entire directory
space:

| type | resources | bytes | framed |
|---|---|---|---|
| 9 | 163 | 10,035 | 100% |
| 10 | 4,755 | 28,530 | 100% |
| 11 | 51 | 716 | 100% |
| 13 | 1,262 | 271,704 | 100% |
| 14 | 3,323 | 425,941 | 100% |
| 15 | 1,304 | 73,484 | 100% |
| 16 | 272 | 4,896 | 100% |
| **total** | **11,130** | **815,306** | **100%** |

Tool: `python3 tools/parse7l.py res FILE.BIN [--type N] [--max N]`.
DB: `resource_type_notes`, `type13_record_kinds` (both in `findings/`).

**Type 14 is the real command stream** — not type 9. 3,323 resources,
22,000+ records, dominated by `0x4C` (statement, 11,304), `0x4D`/`0x4F`
(if, 3,516), `0x25` (jmp, 1,548), `0x59` (expr, 465), `0x4E` (scene link,
317), `0x2C` (end, 194). Type 9 (163 resources, 10 KB) shares the same tag
space but carries **no control flow at all** — only `0x01`, `0x05`, `0x10`,
`0x08`, `0x2D`, `0x4C` — so the `0xE236` "verifies resource type 9" note
describes the descriptor/record-index path, not the script bodies.

Closing type 14 to 100% required three corrections to `RecordSize`, all
found by demanding an exact tile of each resource:

- **tag `0x71` = 6 bytes.** Previously filed under the 25
  "unassigned/data-only tags that never occur in shipped streams" — it
  occurs 90+ times, in clean stride-6 runs (`71 00 0d 00 0e 00 …`).
- **tag `0x26` (if-compare) total size = the `u16` at `+2`.** Was
  returning 0 (compound).
- **tag `0x2B` (switch) total size = the `u16` at `+6`.** The old
  `tbl + 2 + cnt*6` formula was wrong (off by 2 on the first case checked);
  the `u16` at `+4` is the guard-pool offset, and `+6` is the total. Both
  verified against every `0x2B` occurrence in the corpus.

`chain_step_size` still steps 10 for `0x26`/`0x2B` — that is the
fall-through distance used by branch-following, which is a different
quantity from the record's total size and remains correct.

**Type 13 has its own opcode space**, sharing nothing with the type-9/14
tags. 17 kinds, 22,819 records, `0x01`/`0x02` = 80% of them. Sizes are
fixed per kind except `0x14`, whose **second word is the record's total
size** (6/10/12 observed) — that single variable-length kind is why pure
size-inference over the corpus stalled. Method: several kinds appear as
*whole* one-record resources (a 2-byte `08 00`, a 4-byte `11 00 ff ff`, a
6-byte `0b 00 cf 8a 00 00`), which pins their size for free; the rest fell
out of constraint propagation, with kind `0x05` (= 30) closed last by
intersecting its feasible sizes across the 14 resources containing it.

The two dominant kinds are uid-trigger records:

- `0x01`, 10 bytes: `{kind, uid_a, uid_b, u16 0, uid_target}`
- `0x02`, 14 bytes: `{kind, uid[4] zero-padded, uid_target, u8 0, u8 n_used}`

Full size table in `tools/parse7l.py TYPE13_SIZES` and DB
`type13_record_kinds`.

**Fixed-layout directory types:**

- **type 10** — fixed 6 bytes, `{u16 uid, i16, i16}`. 4,755 instances,
  every uid in the 0x8A.. range. The two signed fields read as a
  coordinate/delta pair.
- **type 11** — a bare `u16 uid[size/2]`, values in consecutive runs: a
  **uid collection**. (Worth noting against the 2026-07-17 result that
  *tag* `0x4A` is not a uid collection — the collection lives here.)
- **type 15** (script object, builtins 101/102) — `size == 28 + 2*count`
  holds for **1,304 / 1,304** instances. Layout: `{u16 0, u16 count,
  u16 count, u8[6] 0, u16 kind, u8[6] 0, u16 uid[count], u8[8] 0}`. Word 0
  is always 0 and `count` is duplicated at `+2` and `+4`; `kind` takes a
  handful of values (`0xFFFF`, `0xFC17`, `0xFC57`, 0).
- **type 16** — fixed 18 bytes, 272 instances but only 74 distinct values.
  Words 2–3 are constant `0x806F`/`0x803E`, word 4 is a uid, word 7 steps
  by 24 across sibling records. Field roles only partially assigned.

Still opaque (all media-space, all rare): type 2 (2 instances, JUNGLE.BIN,
~527 KB each), type 4 (9 instances, ~37 KB avg), type 8 (1 instance,
12 bytes).

### Asset converters are now two-way and round-trip verified (2026-07-30)

Every converter in `tools/` was decode-only. A decoder that drops a field
looks perfectly healthy — the PNG still renders, the WAV still plays — so
the only way to catch it is to encode back and demand the shipped bytes.
Doing that immediately found one (see "priority" below).

**Tool: `tools/roundtrip7l.py FILE.BIN... [--only sprites|audio] [--via-png]`.**
It reports two separate claims per resource, which are not the same thing:

- **lossless** — decode, re-encode, decode again: identical payload *and*
  identical metadata. This is what the rewrite depends on. Gated: non-zero
  exit if it is ever below 100%.
- **byte-exact** — re-encoding reproduces the shipped bytes. This tests the
  *encoder*, i.e. whether we recovered 7th Level's own choices rather than
  merely a legal encoding.

| type | resources | lossless | byte-exact | size vs shipped |
|---|---|---|---|---|
| 1 (sprite RLE) | 11,478 | **100.00%** | 63.55% (99.13% per row) | +12,446 B |
| 7 (IMA ADPCM) | 628 | **100.00%** | **100.00%** | ±0 B |

Superseded 2026-07-31, when the flags-`0x0000` scatter/LZW objects joined
the scan: type 1 is now **11,506 / 11,506 lossless, 63.64% byte-exact**
(the 28 newcomers are all byte-exact), same +12,446 B; type 7 unchanged.

Type 7 is byte-exact because IMA ADPCM has a unique minimal-error nibble per
sample, so re-encoding a stream we decoded reproduces the original nibbles
exactly. `audio7l.encode_adpcm` runs the decoder's own state machine and
picks that nibble.

**Type-1 RLE encoder recovered** (`render7l.encode_row`). The run/literal
decision rule, read off 853,661 shipped rows rather than guessed:

- a maximal run of **>= 3** identical pixels is always a run op;
- a maximal run of **exactly 2** is a run op only when it directly follows
  another run op — otherwise it is folded into the literal;
- everything else accumulates into a literal;
- trailing transparency is emitted, never dropped.

That is byte-exact on 99.13% of rows. The residual 0.87% are 2-runs at a row
start that the original kept as runs; its tie-break there needs more than one
segment of lookahead. Not worth chasing: the original is **not**
minimal-length either (153 of 990 sampled rows are 1–5 bytes over the DP
optimum), so there is no principle to recover, only a heuristic. A sprite
counts byte-exact only if every row matches, which is why the whole-sprite
rate (63.55%) sits well under the per-row rate.

**Correction to the sprite format spec.** The two literal control forms are
not a short/long *count* encoding. Across all 853,661 rows the correlation is
exact with no counterexample:

| control | meaning |
|---|---|
| `0x80..0xFE` | literal, length `0xFF-c`, containing **no** pixel 0 |
| `0xFF NN` | literal, length `NN`, containing **at least one** pixel 0 |

So `0xFF` is a *"this literal carries transparency"* flag and the separate
count byte is incidental — which is why single-pixel literals appear in both
forms (2,983 short vs 1,153 long in JUNGOPTS alone).

**Bug the round-trip caught: type-7 header `+0x08` is playback priority.**
It was recorded as "always 0" and `parse_wave_header` discarded it. It is
**nonzero in 400 of the 628** shipped resources. Values are human-authored
round numbers — 1, 2, 4, 5, 10, 20, 30, 40, 50, 100, 125, 150, 200, 1000,
9000, 10000, 30000 — plus `0xFFFF` and `0xFFFB`, i.e. **-1 and -5 signed**.
The engine chain closes end to end:

- `fcn.00002D16` sets `chan+0x72 = (hdr+5 == 0 ? hdr+8 : 0)` (already
  recorded above, but its source field was mis-typed as padding);
- JUNGA01 file `0x426E` (**seg 0x3BEE**) sets `device+0x40 = chan+0x72` on a
  sound start, but only when `chan+0x7B == 0` (the `cmpb $0,0x7b(%si)` guard
  at file `0x4275`): a gate-override start leaves the device priority alone.
  So
  the device remembers the priority of what is playing;
- JUNGA01 `0x4032` starts a sound only if
  `chan+0x7B != 0 || device+0x0C == 0 || device+0x40 <= chan+0x72` — the
  override flag, or nothing queued, or **this sound outranks the playing
  one**. A negative priority therefore means "always yield".

**Archival format: `tools/assets7l.py export FILE.BIN OUTDIR`.** Writes
colour-type-3 (paletted) PNGs — the stored byte per pixel is the engine's
palette *index*, not RGB, because the remap table at `obj+0x44C` and the
palette-fade routine both operate on indices — with `tRNS` marking index 0
transparent, plus WAVs for type 7, plus one `manifest.json` per container
holding the palette once and every resource's uid / stride / hot spot /
priority. PNG rows keep the container's **DIB order** (bottom row first), like
the RLE/scatter payloads they came from; a reader flips them.

**The engine reads that export (2026-12-07).** `jungle/assets.h` opens the
manifest, `jungle/png.h` decodes the paletted PNGs (zlib, optional at build
time) and `jungle/scene.h` seams every type-1 sprite — objects, kind-2 parts,
the tag-0x06 backdrop and the pixel hit tests — plus the palette through it. The
frames are **byte-identical** to the container path: 1,861/1,861 JUNGMAIN
sprites decode to the same pixels and 26/26 frames across the 13 containers and
two ticks compare equal (`engine/tests/assets_gate.py`). The **type-7 audio**
rides the same set: the manifest's sound entries carry the uid, the high flag
byte (gate override) and the authored priority that a WAV cannot hold, and the
loader hands the mixer an *uncoded* source over the decoded PCM instead of the
container's ADPCM payload — so the encoding field differs while the samples do
not: `jg_dump_audio` compares equal on **628/628** shipped sounds, which the
same gate checks alongside the frames.

**The script layer is a pack (2026-12-07).** `tools/pack7l.py build FILE OUT`
writes a 7L container with the media stripped: every index entry survives (the
index space must not change -- script handles, table uids, the type audit and the
script-call convention all address resources by index), dir-type payloads are
re-concatenated into slot 5, slots 3/4/6 are copied verbatim, and a media record
becomes `{type, 0, 0}`. Media identity moves to the manifest (`jg_assets_find_uid`
answers what `jg_container_find_uid` used to read out of the sprite/sound
headers). A scene therefore runs off exactly two project-built files: the pack
and the asset export. `engine/tests/pack_gate.py` packs all 13 containers,
renders each from the pack + assets and from the original `.BIN`, and requires
**26/26 byte-identical frames and identical scene statistics**
(script calls, interpreter faults, no-ops, objects, painted pixels; 0 failures,
~19 s). What is *not* converted is the bytecode itself: the VM still interprets
the shipped command streams, so a reimplementation still needs the original
media pack to run a scene. Decompiling the streams to an IR is a separate
project, and this pack is the seam it would land in.

`roundtrip7l.py --via-png` pushes sprites through that format and back:
**11,506/11,506 lossless** (11,478 at the time of writing), identical to the
in-memory path, so the open-format leg provably loses nothing. `render7l.py`
keeps writing RGBA previews — those are for looking at, and cannot round-trip.

### The `flags 0x0000` sprites are LZW, and the palette is offset by 10 (2026-07-31)

**The last hole in the type-1 round-trip is closed, and the flag's meaning
was backwards.** 28 objects across the 13 containers — the 800×600 and
640×480 backgrounds, one to three per container — carry a normal 20-byte
sprite header with `flags = 0x0000`, and every tool skipped them as
"uncompressed sprites the scan does not accept". (Five of the 28 share the
same 37,028-byte size, but only two of those are byte-identical: JUNGBURP
res59 and JUNGSHOT res59.)

They are not uncompressed. `RESEXPANDBITMAP`'s driver, JUNGR01
`fcn.00000c78`, allocates `hdr[0] + dest_stride * count` bytes and then
branches on `test byte es:[bx+9], 0x80` — the *high byte of the flags word*:

- **bit set** → `call 0xbc0`, the row-RLE sprite decoder, then `and byte
  es:[bx+9], 0x7f` to mark the object expanded in place.
- **bit clear** → copy the 20-byte header, then `lcall` the **scatter-list
  reader at seg1 `0x2B1C`** with `(ctx = res_file+0x1B2, src = obj+0x14,
  dst = new+0x14, count = dest_stride * count)`.

So `0x8000` does not mean "compressed" — **both branches are compressed, and
the flag picks which codec**. The `+0x1B2` argument is the decoder context
allocated once per open file (stored at `0x1cbd`, freed at `0x1481`), which
is what `func_0x00024da8` initializes: the LZW state struct.

That makes the already-mapped pieces fit together — the scatter-list reader,
the `0x3044` byte-run codec and the LZW at `0x2e00` were all traced on
2026-07-27/28 from the *audio* side, and this is the first shipped resource
proven to route through them.

**Payload grammar** (implemented in `tools/scatter7l.py`):

```
u16 descriptor    tag = word & 0xE000    len = word & 0x1FFF
  0x0000  plain bytes (COPYHUGEBYTES)
  0x2000  byte-run codec 0x3044
  0x4000/0x6000/0x8000  LZW, type 0x10/0x0B/0x0C -> width 11/11/12
  0xE000  terminator, ends the list
len bytes         for an LZW tag: {u16 n}{n bytes}, n == len-2 (the
                  length-prefixed sub-record func_0x00002fca walks)
```

Every shipped background uses tag `0x6000` throughout — **fixed-width 11-bit
MSB-first LZW**, dictionary from 256, frozen at the `0x7FF` EOI sentinel,
KwKwK case included. All 28 decode to exactly `dest_stride * count` bytes
with the terminator landing on the resource's last byte, zero slack.

**Also note `count` means something different per codec:** the RLE form
stores the row count as its offset-table entry count (one entry per row start),
the scatter form stores
the row count itself.

**The encoder is byte-exact, 28/28.** Record layout: the bitmap is cut into
16,000-byte blocks, each block emitted as records of at most 8,191 raw bytes
— hence the 8191, 7809, 8191, 7809 … pattern, with a short final record. The
one non-obvious detail is the final flush: the original writes
`ceil((total_bits + 4) / 8)` bytes, i.e. it behaves as though 4 bits are
always still pending, so a byte-aligned stream still gets a trailing `0x00`
and one with 5–7 leftover bits gets two bytes. Without that rule 31 of 60
records come out one byte short; with it, all 1,470 shipped records match.
The reader has already stopped at EOI, so those bytes are pure padding —
matching them is what separates "a legal encoding" from "their encoder".

**Second finding, and it invalidates every preview rendered before today:
pixel values are palette indices offset by 10.** That is the Windows
identity-palette convention — the system reserves indices 0–9 and 246–255,
leaving 236 usable — so **palette entry = pixel − 10**.

The evidence is stronger than a single container would give, because the
palette length *varies* across the 13 containers (139, 228, 229, 231, 232,
233 and 236 entries) while the index range tracks it exactly:

| | |
|---|---|
| minimum non-zero pixel value | **10 in all 13 containers**, without exception |
| maximum pixel value | `len(palette) + 9` in 12 of 13 (JUNGHIPP peaks 2 short) |
| never observed | any value above `len(palette) + 9`, or 1..9 |

So the palette occupies indices `10 .. len+9` and the model predicts the
observed maximum per container rather than being fitted to it. The seven
containers with 236 entries are using the full Windows free range 10..245,
which independently confirms the 20-reserved-colour reading.
`render7l.write_png`
was indexing `pal[p]` directly, which shifted every colour by ten entries;
the backgrounds are what made it obvious, since a shifted jungle scene reads
as green-and-red confetti while a shifted sprite merely looks wrong. Fixed
via `render7l.PALETTE_BASE`; `assets7l.png_indexed` now emits a PLTE shifted
by the same amount, so the stored byte stays the engine's own index.

### `dis` reworked per type-14 resource — 100% accounted, and two real bugs (2026-07-31)

**The command stream is now framed completely.** `dis` used to take slot 5
as one 815,318-byte buffer, start at offset 0, and resync forward whenever
the walk stalled; it plateaued at 74–92% and needed the `is_graze`
heuristic to reject bogus restart points. It now disassembles **each
type-14 resource separately**, each of which is a self-contained script
with a single entry point at offset 0.

| | old (slot 5 as one blob) | new (per type-14 resource) |
|---|---|---|
| bytes walked | 815,318 (all directory types) | 425,941 (type 14 only) |
| coverage | 74–92% | **100.00% accounted, all 13 containers** |
| walk stops | 4–52 per container | **0** |
| resync needed | yes (`find_resync` + `is_graze`) | none |

The two figures are not comparable and the new scope is the correct one:
slot 5 also holds types 9/10/11/13/15/16, which have their own record
grammars (type 13's is a separate 17-kind opcode space), so the old walk was
disassembling non-script data as script records and counting it as covered.
Those types are framed by `parse7l.py res`; together the two commands
account for all of slot 5. Type 14 is 52.2% of the directory space.

Scoping to one resource immediately exposed **two bugs that the big-buffer
model had been hiding**:

**1. Branch distances are signed int16.** Read unsigned, a backward branch
of −27 becomes +65,509 — which, inside an 815 KB buffer, still lands on
real bytes, so the disassembler silently followed garbage instead of closing
a loop. Per resource it overshoots the end and becomes obvious. Proof:
across all 3,323 type-14 resources, **every** overshooting target (365 of
them) lands exactly on a known record start once reinterpreted as signed,
distances −1,511..−23, all negative. This is very likely part of what the
resync/graze machinery existed to clean up after — the disassembler's own
wrong jumps, not genuine data.

**2. The `0x2B` switch bound check was off by four.** The match table at
`rec+tbl` is `cnt` **6-byte tag-`0x71` records** `{u16 0x71, u16 match
value, u16 distance}`, so the k-th distance is at `tbl+6k+4` and the table
occupies exactly `6*cnt` bytes. The check required `tbl+4+6*cnt` bytes to
exist, which rejected every switch whose table tiles flush to the end of its
resource — that was all 21 remaining walk stops, none of them real. Verified
after the fix: **379/379 match-table entries across all containers carry tag
`0x71`**, no exceptions.

A target equal to the resource length is one-past-the-end, i.e. "end of
script"; 1,278 branches do that and the listing now prints `goto end` for
them rather than a dangling label.

**Result: 3,323 resources, 24,446 records, 425,941 bytes — 98.77%
disassembled as code, the remaining 5,250 bytes all `0x71` match tables
(labelled as data), 100.00% accounted, 0 stops.** Seven of the 13 containers
are 100% code with no leftover tables at all. `find_resync`/`is_graze` are
deleted — nothing needs them now. New flags: `--res N` for a single
resource, `--quiet` for totals only.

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

### NE parser (`microsoft_ne.ksy`, 2026-12-09)

This is now the upstream-shaped Kaitai spec (PR-ready for
`kaitai-io/kaitai_struct_formats`, see `upstream/PR.md`), and it supersedes
the old project-local `win_ne.ksy`. Beyond the 6 shipped binaries it was
validated against 244 NE files extracted from the Windows 3.1 retail
floppies (linker versions 5.1–5.60; EXE/DLL/DRV/FON/3G/MO/CP/TS), i.e. 250
files total — 209 with resources, 174 with imports, 173 with relocations —
all parsing, with table extents cross-checked against the header's own
lengths and offsets.

Three things the naive NE reading gets wrong, fixed in the spec:

- **The imported-names table is not sequentially walkable.** It is neither
reliably terminated by a zero-length string nor safe to walk from its start:
174 of 250 files begin it with a `0x00` byte (an empty string at offset 0),
and it is often followed immediately by the entry table. The module-reference
table stores byte offsets into it (`1, 9, 17, …`), and those offsets are
authoritative — resolve names through them, as Windows does. Names may also
be shared or separated by gaps.
- **`NumResTableEntries` (NE header `0x34`) is unreliable** — it is `0` in
JUNGLE.EXE despite 29 resources. Walk the table until `type_id == 0`, as
Windows does.
- **Resources can be named.** Bit 15 clear in `type_id`/`resource_id` means
the value is an offset (from the resource-table start) to a counted string.
JUNGLE.EXE has `ICON1`–`ICON5`; UNINSTAL.EXE has a custom type `PROG32`.
Entry size is 12 bytes, not 8.

Also modelled: per-segment **relocation tables** (28 405 records across the
corpus; the table sits at `segment.file_offset + segment.file_size`, and a
target of `0xff` means a movable segment with an entry-table index in
`target_offset`), `segment_entry.file_offset`/`file_size`/`alloc_size` (a
stored `0` length or min-alloc means 64 KiB; `sector_base == 0` means no file
image), and the entry table is absent rather than empty when
`len_entry_table == 0`. Chain expansion is still Python-side: each record's
fixup sites form a linked list threaded through the segment's own code bytes
(`5_relocs_to_db.py`).

Two corpus quirks worth knowing: the entry table ends with either one
`0x00` terminator byte (161 files) or two (83 files) — the spec models the
1-byte form and leaves the spare unread — and the DOS MZ stub's page counts
describe only the stub (JUNGLE.EXE claims 4 pages / 1763 bytes against a
116 480-byte file with its NE header at `0x400`), so they must not be used to
bound the image.

### Static-analysis database: `ne_analysis.duckdb`

DuckDB database with prior NE analysis of all 5 binaries. Two families of
tables, both declared in `schema.py`:

**Pipeline** (machine-derived, rebuildable by re-running stages 1–5):
`files`, `segments`, `resources`, `exports` (incl. 252 named exports from
nonresident name tables), `entry_points`, `functions`, `pseudocode`
(1,542+ rows), `relocations` (NE fixup sites = inter-DLL call graph,
2026-07-16).

**Findings** (hand-derived; *no script regenerates these* — they are the
actual product of the analysis sessions): `stream_tag_ops`,
`stream_tag_sizes`, `stream_expr_tokens`, `stream_builtins`,
`dll_export_notes`, `jump_table_787c`/`_7698`/`_79d3`, `branch_map_12e3b`,
`function_name_candidates`, `false_positive_functions`. The `.duckdb` file
is gitignored, so these are committed as CSV in `findings/` — snapshot with
`3_review.py --export-findings findings/` after any session that adds rows,
restore into a fresh DB with `--import-findings findings/`.

Highlights: JUNGR01's real
API names (RESOPENFILE, RESLOADRESOURCE, RESEXPANDBITMAP, RESLOADPALETTE,
RESLOADNAMETABLE, RESCREATEWAVEEVENT, …) map directly onto the 7L sections;
JUNGS01/JUNGA01/JUNGU01 export by ordinal only (S_/A_/U_ prefixes).
Use this as the starting point for Phase 1 instead of re-deriving.

### The DOSBox-X debugger instrument: guest memory by selector (2026-12-08)

`salva/dosbox-y` (DOSBox-X fork) drives this guest with a scriptable built-in
debugger over a line protocol; the host side is `tools/dbxy_debug.py`, the
recipe and measured status are in `findings/debugger.md`. Three things it
settled today that matter beyond the immediate question:

* **`EXEC LDT` / `EXEC GDT` / `EXEC SELINFO sel`** give every selector with its
  base, limit, type and dpl. On the menu the LDT holds 1536 descriptors
  (445 RW data, 165+18+3 code, the rest null) -- a Win16 guest, so every
  segment the DLLs use is visible and addressable.
* **`MEMDUMP`/`MEMDUMPBIN` take a selector, not a paragraph**, and a *null*
  descriptor (type `00`) silently dumps the same wrong window instead of
  failing. The GDT's flat code selector **`28:`** (base 0, limit `0xFFFFFFFF`)
  makes `MEMDUMP 28:<linear> <len>` a general linear-memory read: sixteen
  1 MB dumps read all 16 MB (no REST wedge, no 1 MB Lua limit).
* **The Sprite library context is a 17,088-byte (`0x42C0`) data segment**, not a
  64 KB block: selector **`1434`** (base `0x073440`, limit `0x42BF`, type 13),
  with `ctx` at **`+0x4A`** (linear `0x07348A`). Block `+0x4AC` = `ctx+0x462`
  holds a full 256-entry DAC image -- the 232 container palette entries of
  JUNGMAIN byte-exact, `v=0..9` the EGA defaults, `v=242..255` the DAC
  leftovers -- and `ctx+0x87C` (block `+0x8C6`) read **51** objects at the menu.
  The same 0x42C0 bytes are also visible at linear `0x68C48A` (a linear alias,
  no selector covers it), which is why the search has to validate the header
  (`count`, `end == base + 2*count`) and not just the palette. Decisively, the
  block holds the three callback far pointers JUNGLE's sprite-system init
  installs: `ctx+0x0C` `c59e:14cf`, `ctx+0x10` `807c:14cf`, `ctx+0x14`
  `69e4:14cf` (`S_035`/`S_050`/`S_059`; `0x14CF` = JUNGLE Code2 `14CC` at RPL 7).

Consequence for the rewrite's verification path: "does this object exist on the
device right now?" no longer needs the oracle's Lua sandbox (nor its 1 MB
ceiling) -- it is two `EXEC` commands against the emulator's own memory, or one
`tools/dbxy_ctx.py --container FILE.BIN --check-hooks --ldt` run (like the other
`tools/`, it is outside ctest). Measured that way: menu **51** objects, the Bug Drop
player-*logo* chooser **22** -- and on that screen the guest keeps ticking
(walk cursor 2278 -> 2268, 36 bytes of animation state over 6 s), which retires
the old "the pre-roll freezes" reading: the screen waits for a player choice.

### Dead ends / red herrings

- `borland_cpp_4_5/` is Disk 1 only (installer, no compiler) — and irrelevant anyway,
  since the game is MSVC-built. Its `.PAK` files use Borland's `DS\0Z` install
  compression (no Linux extractor known).

## Roadmap to a modern C + SDL rewrite

> Historical planning document. The live, maintained checklist is `TODO.md`;
> the detail behind each item is in the findings sections above.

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
- [x] Decode image/sprite format (type 1) — solved & verified (all 13
      containers batch-render clean, 11,475 sprites, 0 failures;
      `tools/render7l.py`); Kaitai spec in `tools/7l.ksy`.
      Remaining niggles: meaning of header field B; uncompressed sprites
      (flags 0x0000) are skipped by the scan. "Objects start mid-chunk"
      was an artifact of the HEAP_BASE offset bug — headers are at
      offset 0
- [~] Decode the directory/command stream — **framing + sub-stream
      architecture + opcode semantics + expression VM done 2026-07-16**
      (`stream_tag_ops` + `stream_expr_tokens` in DB; executor/interpreter/
      EvalExpression mapped; `parse7l.py dir` disassembles script records);
      remaining: builtin-function library (114 fns @ 0x1E32), 0x4A/UID-array
      blocks, S_/A_ ordinal semantics, descriptor-table construction
- [~] Identify types 9/10/13/15 (small-alphabet streams) and 4/7/11/16 —
      type 9 = script record sub-streams (confirmed via 0xE236)
- [x] Decode audio format(s) — **type 7 solved 2026-07-28**: 28-byte
      header (ending in a `PCMWAVEFORMAT`) + 4-bit IMA/DVI ADPCM, one
      continuous stream, 22050 Hz mono → 16-bit. `tools/audio7l.py`
      decodes 628/628 resources across all 13 containers. MIDI exists in
      JUNGA01 (`midiOut*`, note-on handling at `0x2212`); which resource
      type, if any, carries MIDI is still unknown
- [ ] Decode animation/scene/script data driving each minigame
- [ ] Converters: assets → open formats (PNG/WAV/JSON) for the rewrite, with
      byte-exact round-trip tests against originals

### Phase 3 — Rewrite scaffold

**v1 scaffold landed 2026-08-02** (branch `engine-scaffold-v1`, 11-task TDD plan,
merged to `dev` at 516779f). C11 + SDL3, engine library is SDL-free (only the
player links SDL3, auto-skipped when absent). 8 synthetic unit tests + one opt-in
corpus test; real `JUNGMAIN.BIN` decodes 2 scatter backgrounds through the full
container→sprite→LZW/scatter→palette pipeline, clean under ASan+UBSan.

- [x] Choose SDL version (**SDL3**) and C standard (**C11**)
- [x] Repo layout: `engine/{include,src,tests}` established (`src/res/`, `src/platform/`)
- [x] CMake cross-platform build; CI 3-OS matrix (gcc/clang/msvc) + ASan/UBSan job
- [x] Core loop: event handling + palettized ARGB8888 present path, dirty-rect
      erase/redraw compositor (`jg_blit` + `jg_scene`), sprite blit and RLE/scatter
      decode all landed; timing/pacing still TODO
- [x] Reimplement the four libraries: **Resource** (.BIN loading, two address spaces,
      uid map) ✓; **Sprite** (RLE `0x8000` + scatter `0x0000` decode, LZW, palette
      LUT, blit primitives) ✓; **Utils** partial (error/blob/platform seam);
      **Audio** (type-7 IMA ADPCM decode, byte-exact vs `audio7l.py`) ✓ decode +
      single-channel SDL playback — the multi-channel mixer is still TODO
- [~] Runtime Player equivalent: scene/script interpreter. Structural walk proven
      byte-for-byte against `dis --trace` across all 13 containers, and the live
      interpreter now runs: record executor, 40-opcode RPN VM with live values,
      uid tables, locals frames, DS globals, timers, event-table population, key
      state, object table (bind/create/destroy), movement tags, sprite box from
      JUNGS01 `1000:61DE` (anchor + hot spot, centred) and **95/114 builtins**
      (32 ported + 63 verified return-0 stubs; fixed-point 121/122/123 and the
      `+0x3E` object-field pair 131/132 closed 2026-12-03, 108/109 corrected to
      hide-flag and pause). 12/13 scenes boot their main script. Still open:
      19 builtins (**10 of them never called by shipped scripts** — see the
      call-site census in `findings/builtin_port_status.md`), the pixel
      hit/collision pair 134/138, the type-13 behaviour bodies behind tag 0x05,
      composite sub-parts (runtime-only, from behaviour type 2), the
      event-table reader (`0x4ADB`), and the audio mixer. **Object creation was
      re-ported 2026-12-03** (tags 0x02/0x05, handle = resource index,
      type-15 frame objects; 0x3B/0x3C demoted to profile I/O), which took
      JUNGMAIN from 0 to 31,460 painted pixels and JUNGHIPP/JUNGSHOT from 515
      to ~57k/83k. The 2026-12-03
      sprite pass also fixed two data bugs: RLE sprites store `count` rows
      (not `count-1`) and the engine's old `x - hot` placement. **The world is
      centred** (`findings/scene_viewport.md`): world (0,0) draws at screen
      `((w-1)/2, (h-1)/2)`, applied by `jg_scene_set_viewport`; every
      container's tag-0x06 playfield backdrop is decoded and composited, and
      type-15 creation is gated on the payload's initial-sprite uid (which is
      why the PAUSE board never exists — a *proxy*: the field is really the
      object's group id, see below). The captured JUNGMAIN menu is now
      reproduced at 93.0% pixel-exact, 94.2% after one second of animation
      ticks; the residual is animation phase. See
      `findings/scene_viewport.md`, `TODO.md` and
      `findings/descriptor_bank.md`.

      **Object visibility was decoded 2026-12-08**
      (`findings/object_visibility.md`): the draw gate is `obj+0x4E`
      (`FUN_1000_36a2` `1000:36a2` bails out while it is 0), set by `S_043`
      (`1000:3a9e`) from the per-frame behaviour dispatcher — so "carries a
      behaviour and has frames" is what makes an object drawable. Creation
      (`1008:5e9a` -> `S_009` `1000:15b0` -> zeroed `LOCALALLOC`) leaves the
      byte 0, but the shipped content disagrees with making that the port's
      default (`JUNGOPTIONS res69` guards its item bindings on builtin 68 =
      the same byte), so the engine still sets `visible` at creation as a
      proxy. This is the whole Bug Drop pre-roll gap: the card is created at
      load with no behaviour (hence never painted by the original's rule) and
      hiding it takes the port from 59 % to 93-94 % against the device's
      frames. Also corrected there: type-15 `+0x0C` is the object's **group
      id** (`obj+0x38`), and the real creation failure is the frame-array
      build (`1008:5fdc` -> `S_003` -> `1000:1278`).

      **Two engine fixes came out of decoding the Bug Drop card page
      (2026-12-08, `findings/bugdrop_intro_timeline.md` §10):** builtin 109's
      pause (`1008:e04a`) only suspends the two script-timer tables -- its
      `DS:0x5A5E` flag has no other readers, so the per-object behaviour tick
      must keep running while paused (`test_pause_does_not_stop_objects`); and
      `jg_dump_frame` grew `--script N` (run one script function after
      main+focus) plus `JG_TRACE_BUILTINS=1`, which is how the card page's
      `108(0,1)` hide-all / `101(109)` create / four `91(109,…)` behaviour
      records were read out.

      **The creation gate has no "availability" to model (2026-12-08,
      `findings/create_gate.md`).** `1000:606e` -- the lazy expander
      `1000:1278` calls for the first frame's sprite -- is a per-object
      20-entry LRU frame cache (`obj+0x2C`/`obj+0x42`, 6-byte `{ofs, seg, uid}`)
      backed by the app's load hook: a far pointer at `ctx+0x14`, installed
      once by `S_059` (`1000:60cc`) from the sprite init `FUN_1000_028c`, and
      that hook is `FUN_1008_69e4` -- a refcounted load/release around
      `RESLOADRESOURCE` (JUNGR01 `1000:10e6`). Its only failure modes are I/O
      and heap (index out of range, `MMIOSEEK`, `WINMALLOC`, decoder, the
      type-1 expander), so "the sprite is not loaded yet" is not a state the
      engine consults: sprites load on demand, synchronously. The port
      therefore cannot derive a gate from the content, and a faithful port of
      this seam is a no-op; what is left is the *cause* of the card's
      load-time absence (failed create vs created-then-destroyed), which needs
      a marker patch in the guest, not a breakpoint -- the oracle's API has
      none. **Measured the same day: that one object is the whole gap** -- with
      script 93's create word patched to an unused variable the port goes from
      59.0/58.6 % to **93.0/92.6 %** on the intro's pre-roll and from 67.3 % to
      **94.8 %** against the device's settled card, so the reveal chain, the
      slide and the card's text/buttons are already right
      (`findings/bugdrop_intro_timeline.md` §12).

      **Stage 1 of the arena model landed (2026-12-08,
      `findings/residency.md`):** `jungle/residency.h` counts what the game
      holds the way `FUN_1008_666a`/`FUN_1008_69e4` do (per-resource refcount,
      the container bytes plus the expanded bitmap), the object's 20-entry MRU
      frame cache (`1000:5f14/5ea2/6054`) is the only path from an object to a
      sprite, the create resolves its first frame (`1000:1278`), and the
      tag-0x06 backdrop is in the ledger. With an unlimited arena it is a
      measured no-op (identical device scores, 22/22 ctest) and reports the
      peaks: Bug Drop pre-roll 495,812 px, its card page 552,904, the menu
      526,928, JUNGHIPP 596,664. It also shows why the budget cannot be
      calibrated yet, and `5fdc`'s walk sharpened both halves: a non-strict
      payload loads **every** sprite word of its frame list at create (the
      shipped default; strict payloads defer all but the first), frame lists mix
      resource types (a type-13 behaviour word ahead of the sprites), and a word
      below `0x159F` resolves through the script variables to a handle. With
      that modelled, Bug Drop's pre-roll holds 1,053,164 px (183 loads, 23 LRU
      evictions), the menu 1,342,684 and JUNGHIPP 1,820,712 -- with no pixel
      moved. The card is still the load chain's first create with the arena
      empty, so the remaining question is the **scene switch**: the port starts
      the new scene's ledger at zero while the original loads the new scene with
      the old one's 1.34 MB still resident. Carry the ledger across
      `jg_scene_follow_link` and re-measure; if the interval stays empty the
      heap story is dead and the card takes the documented divergence.

### Phase 4 — Game correctness

- [x] Boot to main menu with original converted assets — 2026-12-07: media
      (sprites, palette, audio) from the asset manifest and the script/object
      layer from `tools/pack7l.py`, frames byte-identical to the container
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
