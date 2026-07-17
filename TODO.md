# TODO

Working checklist for the Jungle Games reverse-engineering effort.
Companion to PROJECT.md (which holds the detailed findings); this file is
the quick status board. Dates are completion dates.

> **Note for Claude / future sessions:** this is a roadmap, not an
> execution plan. Pick ONE item, read the relevant PROJECT.md section and
> DB tables it names, and produce a per-item plan (steps + verification)
> before coding. Do not attempt multiple sections in one session.

## Done

### Provenance & tooling
- [x] Toolchain identified: MS VC++ 1.0 Pro, LINK 5.50, medium/large model;
      period build environment working under DOSBox (2026-07-06)
- [x] NE analysis pipeline → `ne_analysis.duckdb`: segments, entry points,
      exports, functions, 1,500+ decompiled bodies for all 5 binaries
- [x] NE relocation parser (`5_relocs_to_db.py`) — 1,875 fixup sites =
      inter-DLL call graph; explains rizin's mega-blob mis-analysis (2026-07-16)
- [x] Worklist decompiler for blob-swallowed functions (`4_reseed_exe.py`)

### 7L container format
- [x] Container outer structure: header, slot table, resource heap, index,
      name table, palette (2026-07-06)
- [x] Type-1 sprite RLE — solved, verified against engine decoder;
      `tools/render7l.py` (2026-07-06)
- [x] Slot 3 = `{uid, initial value}` pairs (key-config/variable inits)

### Command stream / script system (all 2026-07-16)
- [x] Record framing via engine's own RecordSize (JUNGLE.EXE 0xD478);
      per-tag size table in `tools/7l.ksy` + `parse7l.py`
- [x] Interpreter architecture: per-UID sub-streams, descriptor banks,
      RunStreamForUid (0xD5F8), ExecuteStreamRecord (0xD904)
- [x] Opcode map: 94 tags classified in DB `stream_tag_ops` (executor stubs
      + import fingerprints); fades (0x0A/0x0B), timer (0x13), debug (0x21),
      event binding (0x0C), scene linkage (0x4E), sprite/audio/math groups
- [x] Expression VM (0x2DD2): full RPN token set in DB `stream_expr_tokens`;
      `parse7l.py decode_expr()`
- [x] Control flow: consumed-size = branch mechanism; 0x25 jmp, 0x4D/0x4F if,
      0x2B switch (guard pool + distance table), 0x2C end
- [x] Call system: 114 engine builtins (0x1E32, DB `stream_builtins`),
      script functions with locals frames (uids 0x13FE–0x159E) and return
      via 0x40AE (tag 0x59); external-DLL bridge confirmed UNUSED in title
- [x] uid→handle binding: 0x3B/0x3C records = object-variable definitions
      (writer quartet 0xB9FA/0xBA7A/0xBAF2/0xBB7A)
- [x] Branch-following disassembler: `parse7l.py dis` — 64–99% coverage,
      labeled listings with inline expression source
- [x] S_/A_ export semantics, first pass: 44 exports in DB
      `dll_export_notes` (sprite object system + audio channels);
      hot builtins mapped end-to-end (108 = show/hide, 112 = play, …)

### Script layer — loose ends (all 2026-07-17)
- [x] All 114 builtin ids covered in `stream_builtins` (63 = return-only
      stubs): 99/100 = indexOf, 116/117 = get/setchar, 57/58 = str(i)cmp,
      47 = iskeydown, 101/102 = create/destroy type-15 object, 104 =
      print-to-printer, 121/122/123 = x10000 fixed-point add/mul/div,
      137 = input-device select (joystick/key), 139 = CD-drive getter
- [x] Disassembler: graze filter (`is_graze`) + scan-stall fix; stops
      412 -> 374, HIPP 86 -> 53; JUNGSCOR IndexError fixed (now 82.0%);
      MAIN's old 74% shown to be ~15pt zero-padding fake coverage
- [x] Tag 0x4A: uid-collection hypothesis DISPROVED — 0x4A is one of 25
      unassigned/data-only tags (executor stop stub 0xDA28); all 119 tags
      now have `stream_tag_ops` rows. Bonus: tag 0x26 = IF-compare on two
      uid vars (handler 0xA45C), now followed by `dis`

## Next steps

### Engine libraries (feeds the rewrite directly)
- [ ] Sprite object struct: settle pos-vs-velocity word pairs
      (+0x08/+0x0C/+0x10/+0x14/+0x44C; uid stored at +0xC) — needs targeted
      disasm of JUNGS01 tick/update code
- [ ] S_ blit pipeline internals (0x2740/0x2964/0x3098/0x3958): dirty
      rects, transparency, clipping
- [ ] A_ channel struct (+0x179..+0x197) and type-7 audio blob format
      (cross-check RESCREATEWAVEEVENT + AUDIO_READ/REWIND/DONE exports)
- [ ] Resource types 10/13: format; confirm 13/15 compression codec
      (bit-15-flagged first words); type-15 object-stream layout
- [ ] Per-type dispatcher trio case bodies (0x787C create / 0x7698 destroy /
      0x79D3 third) — the object system's vtable semantics per resource type

### Content pipeline
- [ ] Asset converters → open formats (PNG/WAV/JSON) with byte-exact
      round-trip tests
- [ ] Batch-render all 12 containers; resolve sprite header field B

### Rewrite (Phase 3 — unblocked)
- [ ] Scaffold: SDL3 + C11/C17, CMake, CI; layout `engine/` `tools/` `assets/`
- [ ] Interpreter core: record executor + expression VM + 114 builtins
      (skip external bridge — unused), uid tables, locals frames,
      descriptor banks
- [ ] Library equivalents: Resource (.BIN loading), Sprite (RLE done;
      blit/palette/dirty-rect pending), Audio (mixer), Utils (math is 1:1)
- [ ] Milestone: boot JUNGMAIN.BIN to main menu with converted assets
- [ ] Then: five minigames playable; intro/credits/options/score screens;
      side-by-side verification vs original

### Decisions / housekeeping
- [x] Matching-decomp depth: **behavioral reference** (decided 2026-07-17;
      script-VM discovery favors it — game logic is data-driven script, so
      correctness = VM/builtin behavior + side-by-side verification, not
      instruction-level matching)
- [x] Medium vs large memory model: moot under behavioral decision; period
      toolchain kept only for verification experiments
