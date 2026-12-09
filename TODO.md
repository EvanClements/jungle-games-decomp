# TODO

Working checklist for the Jungle Games reverse-engineering effort.
Companion to PROJECT.md (which holds the detailed findings); this file is
the quick status board. Dates are completion dates.

**Reconciled 2026-12-04 against the behaviour-layer round on `dev`
(working tree clean, CI green).** Build + all 17 tests pass locally with
`JUNGLE_DATA` set (13/13 containers match the `dis --trace` goldens; the
`oracle_menu` gate passes against a fresh live capture).

| Area | State |
|---|---|
| 7L container/sprite/audio formats | solved; converters round-trip |
| Script VM (records + RPN + uid store + timers/events) | running; **0 interpreter faults in all 13 containers** (asserted); tag 0x01 (record-form script call, 206 records) implemented |
| Builtin library | **103/114 accounted** (40 ported + 63 verified return-0 stubs); **11 open**, 10 of them never called by shipped scripts (**120** is the only used one left, decoded and deliberately stubbed) |
| Engine rewrite | container/sprite/blit/scatter/LZW/palette/audio-decode/script VM/scene render done |
| Effects (audio mixer, composite sprites, mouse buttons/joystick dispatch) | open; mouse-motion/mouse-over path done (111) |
| Side-by-side verification vs original | harness + viewport + backdrop + **creation gate fixed (frog)** + cluster report + gated corpus test + best-phase sweep. Fresh-boot capture (2026-12-04): **95.3%** at load, 96.0% at tick 22, **97.3%** at the best phase (tick 120). Remaining: warthog 2.1k px (phase/binding), waterfall 1.2k px |

> **Note for Claude / future sessions:** this is a roadmap, not an
> execution plan. Pick ONE item, read the relevant PROJECT.md section and
> DB tables it names, and produce a per-item plan (steps + verification)
> before coding. Do not attempt multiple sections in one session.

## Done — analysis (formats, script system, builtins)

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
- [x] ~~uid→handle binding: 0x3B/0x3C records = object-variable definitions~~
      (writer quartet 0xB9FA/0xBA7A/0xBAF2/0xBB7A)
- [x] Branch-following disassembler: `parse7l.py dis` — labeled listings
      with inline expression source (64–99% then; 100% since the
      2026-07-31 per-resource rework)
- [x] S_/A_ export semantics, first pass: 44 exports in DB
      `dll_export_notes` (sprite object system + audio channels);
      hot builtins mapped end-to-end (108 = show/hide, 112 = play, …)

### Builtin library (2026-12-02 → 12-03)
- [x] Calling convention decoded (`findings/builtin_port_status.md`): value
      stack `DS:0x070E`, index `DS:0x40AC`; args popped right-to-left so
      `args[0]` is the *leftmost*; result in `AX` (sign-extended) written to
      the freed slot; type-15 object refs are handles (`uid + 0x7531`).
- [x] 27/114 builtins ported and 63 confirmed return-only stubs = **90/114
      accounted** — then 121/122/123 closed on 12-03: **30 ported, 93/114
      accounted**. Ported: 46, 47, 49, 65, 66, 68, 90, 91, 95, 98, 101, 102,
      105, 108, 109, 110, 112, 121, 122, 123, 126, 127, 128, 129, 130, 133,
      135, 136, 139, 140. 21 open — see `## Next steps`.
- [x] Fixed-point 121/122/123 decoded and ported (2026-12-03): they operate
      on a base-10000 number `Q = *pi*10000 + *pf` reached through two
      pointer args, adding/multiplying/dividing by `A = a*10000 + b` and
      re-splitting with 32-bit `/` and `%` by 10000. Shared split tail at
      `1008:1600`; helpers `1018:05e6/054c/0618` truncate toward zero.
      Argument order proven from the push sequence (the earlier note here
      had 123's dividend and divisor swapped).
- [x] Sprite subsystem corrected (2026-12-03) from a JUNGS01/JUNGLE headless
      pass: **every RLE sprite stores `count` rows, not `count-1`** (the last
      row has no offset-table entry; verified 11,478/11,478); placement is
      `x ± hot − (dim−1)/2` centred on the object anchor, not `x − hot`; and
      builtin 108's operand is a **hide** flag (`+0x5C`), not show. All three
      are fixed in the engine and in `tools/render7l.py`; see
      `findings/sprite_object_struct.md` §4-§5.
- [x] Descriptor bank decoded (2026-12-03): it is the per-resource **8-byte
      entry array** (payload far pointer, type-15 object offset/refcount,
      flags) indexed by handle, `FUN_1008_666a`/`6782`; tag 0x3B/0x3C is
      **INI profile load/save**, not a bank writer. 131/132 ported (object
      scratch word `+0x3E`); 114 proven dead (0 call sites). See
      `findings/descriptor_bank.md`.
- [x] **Call-site census of all 114 builtins (2026-12-03)** over the 13
      containers by emulating the RPN operand stack: 1411 call sites, 35
      distinct ids, 0 unresolved. Hottest: 90 (403), 91 (140), 46 (111),
      68 (66), 102/107 (60). **Never called** (10 of the 21 open): 27, 58,
      99, 100, 104, 114, 116, 117, 118, 125 — the string cluster is dead
      code except 57 (22 sites), so the runtime string table is needed only
      for `strcmp`. Table in `findings/builtin_port_status.md`.
- [x] Math/trig cluster closed: angles are **degrees × 10** (circle = 3600),
      cos/sin return **fixed-point × 10000**; JUNGU01 ordinals named
      (COSINE=20, GETANGLE=21, GETQUADRANT=22, SINE=24, COLLIDE=36,
      DISTANCE=37, REFLECTANGLE=38, SQUAREROOT=39; x87 FSQRT/FPATAN + cosine
      table at seg1 `0x7C10`). libm is linked for the geometry builtins.
- [x] String handle resolver decoded (JUNGLE.EXE seg2 `0xe9c0`): 0 = null,
      bit 15 = resource string, else `index = (handle & 0x7fff) - 1` into
      128-byte slots of a 24-byte-entry descriptor block at
      `[0x10A0]:[0x10A2]`. Port still needs a runtime string table plus its
      populator.
- [x] 124 (COLLIDE) decoded and **ported 2026-12-04** — a two-body collision
      response over the scripts' own speed/angle/x/y variables (the DS
      "pointers" are plain `&v` addresses, not object fields; the `0x1726`
      multiply is a JUNGU01 trig helper, not a data dependency). See
      `findings/collide.md` and the P0 entry.
- [x] Toolchain/repo hygiene: GPL-3.0-or-later, linux/amd64 devcontainer,
      MSVC `/W4 /WX` cleanups, libm link, build docs.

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

## Done — engine libraries, content pipeline, rewrite

Detailed history below. Open work is in the `## Next steps` section at the
end of this file.

### Engine libraries (feeds the rewrite directly)
- [x] Sprite object struct: settled +0x08/+0x0C/+0x10/+0x14/+0x44C
      (2026-07-26) — NOT pos-vs-velocity. +0x04..+0xA = current rect,
      +0xC..+0x12 = previous-rect erase cache, +0x14/+0x1C and +0x18/+0x20
      = two independent 32-bit timer/interval pairs, +0x44C/+0x44E = a
      global remap-table pointer (not per-object). See PROJECT.md.
- [x] S_ blit pipeline + dirty-rect pipeline, CLOSED end-to-end
      (2026-07-26). Blit primitives: 0x2740/S_015 = RLE decode+blit,
      0x3098/S_019 = raw blit w/ colorkey-0 transparency (both with
      mirror-flip built in), 0x3958/S_020 = solid rect fill,
      0x000021a6 = masked variant of S_015+S_019 (writes gated on
      dest-already-nonzero, for overlay layers). Pipeline:
      `func_0x00003f62` (erase: repaints vacated rect via S_020/S_015,
      does NOT call S_017 — disproves earlier hypothesis) →
      `func_0x00003ba6` (redraws every object whose rect overlaps the
      erased box, via body-confirmed `IntersectRect` helper 0x6622;
      picks S_019 vs 0x21a6 via `ctx+0xa7e`/`ctx+6==obj`, i.e. "is this
      the primary object"; for composite objects — `obj+0x4c` = sub-part
      count, `obj+0x2e` = sub-part array — delegates per-part to
      `func_0x00001498`, traced) → `func_0x000040e4` (presents to
      screen via real GDI calls SetDIBitsToDevice/StretchDIBits,
      ordinals confirmed against the period GDI.EXE in MS/vc10pro —
      1:1 vs scale-to-fit display modes). Every blit primitive's
      trailing far-pointer arg (previously mislabeled "stride
      ctx+0x444/0x446") is actually a pointer to a shared, grow-on-
      demand destination-buffer descriptor — `func_0x00003d5e` traced:
      NOT a rect validator, it's the allocator/resizer for that
      descriptor (DWORD-row-aligned, `realloc`-shaped). Open: `S_017`'s
      actual role (2964, real caller = palette-fade routine 0x4ba4,
      contract unclear); how clip helper 0x2f1e's flags reach the RLE
      loop; the unresolved allocator call inside 0x3d5e (low priority —
      only matters for exact Win16 API fidelity). See PROJECT.md.
- [x] A_ channel struct and type-7 audio blob format — **CLOSED
      2026-07-28.** Type-7 = **28-byte header + 4-bit IMA/DVI ADPCM**,
      one continuous stream, decoding to 22050 Hz mono 16-bit. Header
      +0x0C..+0x1B is a literal `PCMWAVEFORMAT` (copied into the channel
      at `chan+0x4C` by JUNGA01 `fcn.00002D16`); +0x06 = coded flag →
      `chan+0x7F`, which selects `chan+0x80` = coded→decoded shift (2 for
      16-bit = 4 bits/sample). Decoder = JUNGA01 far function `0x4590`,
      called from `0x32EF`; tables at `DS:0x1E0` (89x8 = 712 pre-expanded
      IMA deltas, regenerates byte-for-byte from the standard constants)
      and `DS:0x770` (IMA index table x8); state `chan+0x5C` = 12 bytes
      {i32 pred L/R, u16 index L/R}, zeroed on rewind. Missed by earlier
      scans because the nibble masks are register-held. Tool:
      `tools/audio7l.py FILE.BIN OUTDIR` — 628/628 resources, ~37 min of
      audio, 0 rejects. See PROJECT.md.
      Earlier notes from the same day, still valid: JUNGA01 is a PCM
      mixer/resampler with no codec: device/channel struct solved
      (+0x08 WAVEHDR ring, +0x0C queued count, +0x10 hWaveOut, +0x14
      open flag, +0x44 cap flag, +0x4A..+0x59 WAVEFORMAT with
      wFormatTag hardcoded 1 = PCM, +0x5B path selector), plus the
      static tables (DS:0x116 = 12x6-byte device-capability table,
      DS:0x106 = default 22050/mono/16). Mixer kernels handle exactly
      two source widths, 8 and 16 bit. `A_011` re-identified as a
      **constructor** taking a 14-byte callback descriptor (was wrongly
      noted as stop/free); its provider callback (JUNGLE.EXE seg2
      0x818e) copies bytes verbatim via COPYHUGEBYTES. `AUDIO_READ`'s
      two unresolved far calls = MMSYSTEM.1214 `mmioSeek` (closed). The
      nibble-histogram analysis that established 4 bits/sample holds; its
      "no header" and "sign-magnitude, expansion happens outside JUNGA01"
      conclusions do not (superseded above). The older "type-7 = 0x3044
      byte-run codec" theory stays **disproven** (and 0x3044's own
      signature/grammar corrected in PROJECT.md).
- [x] Per-type dispatcher trio case→type mapping SOLVED (2026-07-26):
      `case_index = resource_type_id - 1` (asm-confirmed index arithmetic,
      identical in all three dispatchers; cross-checked against the two
      independently-known anchors, type 9 and type 15). Tables: 0x787C
      create @ 0x670a, 0x7698 destroy @ 0x64d0, 0x79D3 third @ 0x67f8 (all
      JUNGLE.EXE). Surprise finding: **type 1 (sprite) has no real
      create/destroy case** — both table entries point into the file's
      leftover DOS stub, dead code. (The 2026-07-26 reading "sprites are
      created via tag 0x3B/0x3C binding instead" was RETRACTED 2026-12-03:
      0x3B/0x3C is INI profile I/O and objects come from tags 0x02/0x05.)
      Type 14 (largest
      on-disk category in several .BINs) has a near-no-op create case and
      no 0x79D3 predicate at all. 0x79D3 inferred (not proven) to be a
      per-type "is this resource ready/valid" boolean predicate. DB:
      `jump_table_787c` (+resource_type column), new `jump_table_7698`,
      `jump_table_79d3`. Open follow-up: individual case bodies beyond the
      2 anchor types haven't been pdg-decompiled yet — do that next when
      picking up "Resource types 10/13" below, using this mapping.
      See PROJECT.md.
- [x] Resource types 10/13/14 — **CLOSED 2026-07-29.** Root cause of the
      whole open item: the index has **two address spaces**. Types
      1/2/4/7/8 use absolute file offsets; types 9/10/11/13/14/15/16 use
      offsets **relative to slot 5**. Both tile exactly (0 gaps, 0
      overlaps) in all 13 containers. So slot 5 is not one command stream
      — it's a second heap of small typed records, which is why `dis`
      never got past 64–99%. Walking each resource from its own offset 0
      frames **100% of the directory space: 11,130 resources, 815,306
      bytes.** Results: **type 14 is the real command stream** (not type
      9) — 3,323 resources, 22k+ records; **type 13** has its own
      17-kind opcode space, 100% framed (kind 0x14 is the one
      variable-length kind: size = u16 at +2); **type 10** = fixed 6-byte
      `{uid, i16, i16}`; **type 11** = bare `u16 uid[]` (the uid
      collection); **type 15** = `28 + 2*count`, verified 1304/1304;
      **type 16** = fixed 18 bytes (fields partial). Three `RecordSize`
      corrections fell out: tag `0x71` = 6 (was filed "never occurs"),
      `0x26` = u16@+2, `0x2B` = u16@+6 (old `tbl+2+cnt*6` was wrong).
      No compression codec is involved in 13/15 — that hypothesis is
      dead. Tool: `parse7l.py res FILE.BIN [--type N]`. DB:
      `resource_type_notes`, `type13_record_kinds`. See PROJECT.md.
      Follow-up **done 2026-07-31** (see the `dis` item below): reworked
      per type-14 resource, 100% accounted. Also still open: media types
      2/4/8 (rare, unread), and semantics (not just framing) of the 17
      type-13 kinds.

### Content pipeline
- [x] Asset converters → open formats (PNG/WAV/JSON) with byte-exact
      round-trip tests — **CLOSED 2026-07-30.** Every converter was
      decode-only; a dropped field is invisible to a decoder, so the fix
      was to write the encoders and demand the shipped bytes back.
      Tool: `tools/roundtrip7l.py FILE.BIN... [--only sprites|audio]
      [--via-png]`, which separates two claims — **lossless**
      (decode→encode→decode is identical in payload *and* metadata;
      gated, non-zero exit below 100%) and **byte-exact** (reproduces
      shipped bytes, i.e. tests whether we recovered 7th Level's own
      encoder). Results (2026-07-31, both codecs): type 1 **11,506/11,506
      lossless**, 63.64% byte-exact per sprite (99.13% per row); type 7
      **628/628 lossless and 628/628 byte-exact, ±0 bytes**.
      Type-1 RLE encoder recovered (`render7l.encode_row`): run of ≥3
      always a run op; run of exactly 2 only when it directly follows
      another run op, else folded into the literal. The residual 0.87%
      of rows is a tie-break needing >1 segment of lookahead — not worth
      chasing, since the original encoder is not minimal-length either
      (153/990 sampled rows are 1–5 B over the DP optimum).
      **Spec correction:** the two literal control forms are not a
      short/long *count* encoding — `0xFF NN` flags a literal containing
      a transparent pixel, `0x80..0xFE` one that is fully opaque. Exact
      correlation, 853,661 rows, no counterexample.
      **Bug the round-trip caught:** type-7 header `+0x08`, recorded as
      "always 0" and discarded by `parse_wave_header`, is **playback
      priority** and is nonzero in 400/628 resources. Chain proven:
      `hdr+8` → `chan+0x72` (`fcn.00002D16`) → `device+0x40` on start
      (JUNGA01 `0x3BEE`/file `0x426E`, only when `chan+0x7B == 0`) → gate
      `device+0x40 <= chan+0x72` (`0x4032`).
      Negative values (−1, −5) mean "always yield".
      **Archival format:** `tools/assets7l.py export FILE.BIN OUTDIR` →
      paletted (colour-type-3) PNGs preserving the palette *index* per
      pixel (the remap table at `obj+0x44C` and the fade routine both
      work on indices), `tRNS` for index 0, WAVs for type 7, and one
      `manifest.json` per container carrying palette + uid/stride/hot
      spot/priority. `--via-png` verifies that leg: 11,506/11,506
      lossless, identical to the in-memory path. `render7l.py` still
      writes RGBA previews, which cannot round-trip by design.
      See PROJECT.md. Open: media types 2/4/8 have no converter to test.
- [x] Type-1 `flags 0x0000` objects — **CLOSED 2026-07-31.** They were
      never "uncompressed": `RESEXPANDBITMAP`'s driver (JUNGR01
      `fcn.00000c78`) tests `hdr+9 & 0x80` and sends the clear case to the
      scatter-list reader at seg1 `0x2B1C`, so the flag picks a *codec*.
      Payload = `{u16 tag|len}` descriptors, tag `0x6000` = fixed-width
      11-bit MSB-first LZW, `0xE000` terminates. New `tools/scatter7l.py`
      decodes and encodes; 28/28 objects (the 800x600 / 640x480
      backgrounds) are **byte-exact and lossless**, including the
      original's odd final flush of `ceil((bits+4)/8)` bytes. Note `count`
      is the row count here, not rows+1.
- [x] Palette base offset — **found 2026-07-31 while closing the above.**
      Pixel values are palette index + 10 (Windows reserves system colours
      0-9 and 246-255; the container palette has 232 entries). Every
      preview PNG rendered before this was colour-shifted by ten entries.
      `render7l.PALETTE_BASE`, and `assets7l` shifts its PLTE to match.
- [x] Resource-offset bug in `parse7l.py cmd_extract` and `render7l.py`
      **fixed (2026-07-28)**: index offsets are **absolute file offsets**,
      not heap-relative; `HEAP_BASE` is gone. After the fix the sprite
      header lands at chunk offset 0 for 122/123 (OPTS) and 1859/1861
      (MAIN) type-1 chunks — it previously landed at arbitrary offsets.
      OPTS 118→122 sprites, MAIN 1700→1858, 0 validation failures, and
      pixel output for sprites present in both versions is identical
      (only the resource index in the filename changed). See PROJECT.md
- [x] Batch-render all containers — **done 2026-07-28**: all 13 render
      clean, 0 validation failures. The flags-`0x0000` backgrounds were
      folded in 2026-07-31 (see above), so every type-1 chunk is now
      accounted for. Still open: sprite header field B

### Rewrite (Phase 3 — unblocked)
- [x] Rework `dis` per type-14 resource — **CLOSED 2026-07-31.** Each
      type-14 resource is a self-contained script with one entry at
      offset 0, so the resync heuristics are gone entirely.
      **100.00% accounted in all 13 containers, 0 stops** (was 74-92%
      with 4-52 stops): 3,323 resources, 24,446 records, 425,941 bytes,
      98.77% disassembled as code, remainder all `0x71` match tables.
      Scoping to one resource exposed two bugs the big-buffer walk hid:
      **branch distances are signed** (365/365 overshooting targets land
      on a known record start when read signed, all negative — unsigned
      reads silently followed garbage inside the big buffer), and the
      `0x2B` table bound check was off by 4 (the table is `cnt` 6-byte
      tag-`0x71` records = exactly `6*cnt` bytes; 379/379 entries carry
      tag `0x71`). New flags `--res N`, `--quiet`. Note the byte counts
      are not comparable to the old ones: slot 5 also holds types
      9/10/11/13/15/16, which `res` frames, and the old walk was
      disassembling those as script records.
- [x] Scaffold: SDL3 + C11/C17, CMake, CI; layout `engine/` `tools/` `assets/`
- [~] Interpreter core: record executor + expression VM + 114 builtins
      (skip external bridge — unused), uid tables, locals frames,
      descriptor banks — record executor (jg_script_exec) + full RPN VM +
      live runtime (uid tables, locals frames, DS globals, pure builtins)
      landed; script-call token 0x0D pushes a locals frame, copies args
      into uids 0x13FE+k and returns via DS:0x40AE.
      **fn-handle -> callee resource mapping SOLVED:** the fn handle on the
      expr stack is the 0-based resource index in the container's index
      table; type-14 resources are the script sub-streams. Verified in
      engine: JUNGMAIN's main script now executes its call tree (26 calls;
      resource 62 sets v0001=63). 12/13 scenes boot their main script
      end-to-end; JUNGBURP enters its game loop and spins (expected — the
      event/timer handlers are still no-ops. (Object creation later moved off
      0x3B/0x3C — see the 2026-12-03 entries.) Object binding (0x3B/0x3C) and
      create/destroy (0x02/0x03) now maintain a v1 object table (uid ->
      res1/res2/liveness; handle = res1 for now); JUNGMAIN builds 6 objects
      across its call tree. Hot effect builtins 108/109 (show/hide, S_072)
      and 68 (status, S_063) now operate on the object table; 112 (A_025
      play) is a no-op until the audio mixer lands. Sprite blit v1 landed:
      jg_scene_render composites visible type-1 objects (hot-spot at 0,0 for
      now) over the scatter backdrop; JUNGMAIN renders its backdrop + 1
      sprite object (4,891 px) and the player (SDL3, dummy video) runs the
      present loop headlessly. Timer (0x13) and event-binding (0x0C) records
      now maintain the engine's timer/event tables (deadlines, 4-slot
      entries); JUNGBUGD/HIPP populate the event table. Timer polling landed:
      jg_runtime_poll_timers fires one-shot/periodic timers and
      jg_scene_tick runs the bound script fns (timer.val = type-14 index,
      matching the engine's 0xDF36 dispatch). Keyboard state + builtin 47
      (iskeydown) landed: jg_runtime_set_key feeds a 256-entry key table the
      scripts read via iskeydown. **Key-code scheme pinned: standard Windows
      VK** (slot-3 defaults are 0x25/0x26/0x27/0x28 arrows, 0x58 X, 0x5A Z,
      0x43 C, 0x31/0x32 1/2, 0xBC/0xBE ,/., 0xBF /, plus mouse 1/2/4 and
      joystick codes). SDL key events are now mapped to VK and fed into the
      runtime, and the player main loop polls input + ticks timers + renders
      each frame. Sprite positions are wired since: tag 0x24/0x3F move
      (relative vs absolute) and blits are now hot-spot aligned, plus tag
      0x19 mirror. Still open: the 24 builtins above, the event-table (0x4ADB)
      reader (mouse/joystick slots are populated but never dispatched),
      descriptor banks / composite sub-part blits, and the audio mixer
      (single-resource playback only). Type-7 IMA/DVI ADPCM
      decoder landed in engine/src/res/audio.c (byte-exact vs audio7l.py;
      verified on JUNGBUGD res 203, 136,960 B PCM). SDL audio playback device
      landed (plat_audio_init/play/quit via SDL_OpenAudioDeviceStream; smoke
      test decodes + plays + drains cleanly). The audio seam is now the
      8-voice pull mixer (P1): tag 0x08 (A_029) selects+starts the channel,
      builtin 112 (A_025) pauses/resumes it, and the player pulls PCM via
      `jg_scene_audio_mix` paced by `plat_audio_queued`.
- [x] Library equivalents: Resource (.BIN loading), Sprite (RLE/scatter,
      blit, palette, dirty-rect), Utils (math 1:1) all landed; Audio decode
      landed, the mixer is P1.
- [x] [B4] Boot JUNGMAIN.BIN to the main menu with converted assets and real hot
      spots — **2026-12-07**: the manifest + paletted-PNG leg renders the menu
      byte-identically to the container leg (26/26 frames, `assets_gate`), and
      the oracle comparison against the live capture is 95.5% exact index
      match. Then the rest of the split landed the same day: type-7 audio from
      the manifest (`jg_assets_sound`, 628/628 sounds identical) and the
      script/object layer from a **script pack** (`tools/pack7l.py`, 26/26
      frames plus identical scene statistics, ctest `pack_gate`), so a scene
      runs off two project-built files. */
- [x] **Converted runtime data is the only runtime input (2026-12-07).** Media
      through `jungle/assets.[ch]` (manifest + paletted PNG + WAV) and
      everything else through the script pack; `jg_assets_find_uid` carries the
      media identity the pack no longer has headers for. The bytecode itself is
      still the shipped streams -- an IR would replace the pack's slot 5, which
      is the seam this shape was chosen for.
- [ ] [L7] **Port `S_044` (the group key `obj+0x38`) — measured 2026-12-08.** The
      device sorts its object array by this key (create path `1000:1122-1162`),
      so it *is* the draw order; the device's Bug Drop pre-roll reads
      `0, 30, 31, 40 x6, 1000, 19000, 28000 x8, 29000, 30000` and the card state
      drops 1000/19000 for the card's six. **The port never writes it** (every
      object prints `grp 0`, `jg_dump_frame --objects` now has the column), so
      its z-order is creation order. Porting it needs the key's source: the
      tag-0x05/tag-0x02 create records' word (the notes credit `S_044`), plus a
      test that the array comes out group-sorted. **Mechanism measured
      2026-12-08:** the key is the *create call's parameter* (`1000:110f5
      mov cx,[bp+4]` -> `[di+0x38]=cx`, before the sorted insert), not a
      builtin-44 call -- BUGD's scripts contain none -- and the port's
      create primitive has no such parameter. Until it is threaded through, the
      object *sets* cannot be compared by key. **Also:** the device's pre-roll
      key set is state-dependent (a logo-state boot carries keys 1000/19000
      where a pre-roll boot carries 0/10/29000), so the 22-vs-20 count gap must
      be re-measured only after both sides are in the *same* state. The
      descriptor-bank route is **DONE (2026-12-08)**: the map works, and the
      obstacle was the address space, not the bank -- `MEMDUMPBIN sel:off` is
      paged, `0000:<phys>` is raw physical, and the heap block's selector base is
      not identity-mapped. The bank pointer lives in **JUNGLE.EXE's** DGROUP
      (`DS:0x10A4/0x10A6`; at a breakpoint in `FUN_1008_666a` DS=0x143F =
      `dgroup_segid 5` with RPL 1, reading `08CF:0014`), not JUNGS01's.
      `tools/dbx_bank.py` joins all 22 pre-roll objects: the paper is **handle
      109** (as the port's `res109 -> 29000` predicted), the eight 28000 objects
      are **not registered in the bank at all** (the scan's 2805-2812 hits are
      past the 2595-resource index, so coincidences; the four resources whose own
      `+0x0C` reads 28000 -- 466/469/471/474 -- have all-zero entries and chunk 1
      is empty), i.e. they come from the raw create path; and 2221/2227/2242/2248
      have **all-zero entries**
      (never attempted, so the port's four extra 0xFFEC objects are a port gate
      to fix). Table in `findings/debugger.md` 3j.
      object's first frame) -- `5e9a` pushes it as `S_009`'s third argument
      (`1008:5f13` -> `5f4a` -> `1000:115c3 push [bp+0xa]` -> `1000:110f5
      mov cx,[bp+4]` -> `[di+0x38]=cx`), and the uid rule makes res109's
      `0xFC17` read **29000**, res2777 -> 29001, res1047 -> 10, res1172 -> 0 --
      matching the device's key families exactly. Ported as
      `jg_runtime_object_create_keyed` (sets `obj+0x38`, inserts in key order
      like `1000:1122-1162`) from both type-15 create paths; test
      `test_group_key_from_payload`. The card frame against
      `refs/JUNGBUGD_f1_card.png` goes **95.8 % -> 96.4 %**, ctest 22/22.
      **Remaining (set, not key):** the port instantiates the four `0xFFEC`
      resources (2221/2227/2242/2248; payload `+0x0C = 0x8ABB`, below the type-1
      uid base, wrapping to handle 0xFFEC) and the device does not -- and the
      device lists **8** objects at key 28000 where only **4** resources carry
      that key, so some are second instantiations or come via the re-create path
      (`1000:1152b`, which preserves the key). Two gates were tried and measured
      (RESGETTYPE, the frame-list build): neither drops the 0xFFEC four, so the
      device loses them elsewhere -- `56C2` fires 24 times during the scene load
      (`findings/debugger.md` 3i), which is the shape of those creates being torn
      down. **Lead 2026-12-08:** all four have a **type-13 behaviour block** where
      their first sprite frame belongs (`0x937D -> 0x08AE` etc.), and
      `FUN_1008_5fdc` sends every frame word through `FUN_1008_669c(type, word)`.
      **Decompiled 669c:** it dispatches 1/4/7/8/9/0xB/0xC/0xD/0xE/0xF/0x10 and
      returns 0 for anything else -- and type 13 *is* 0xD, a case that loads, so
      the type-13 frame is **not** the cause. The loader's contract is now
      modeled in `object_acquire_frames` (fail only outside that type set), which
      passes all 22 gates including `test_scene`/`oracle_menu` (the earlier
      blanket and first-word-only variants broke them).
      **Both mismatches traced to scripts (2026-12-08):** the four `0xFFEC`
      objects are created by `res2753`'s tag-0x05 sprite records and destroyed by
      `res2745`'s four `DESTROY-obj` records -- a show/hide pair, and the port
      runs the create but never the destroy. The `28000` family is **per player**:
      4 resources x 2 players = the device's 8 slots, created in `res455`'s
      two-player loop (`sprite` on a variable uid + `callscript 456`), destroyed
      by `res453`/`res454` (direct `DESTROY-obj` plus a `102` loop). The port
      collapses them because `object_find_or_create_behavior` returns the existing
      object for a known handle while the device's tag-0x05 path reaches the raw
      create routine (`1000:110c8`, re-add at `1000:11514`).
      **Ordinal resolved 2026-12-09: `1000:11514` is `S_007`, and nothing
      imports it.** The hand parse had read the fixed-entry offset field
      big-endian; the table is 82 records (`249 = 2 + 82*3 + 1`) with 1-based
      ordinals shared with the name tables, so `S_00k = ordinal k+1` and all
      three anchors reproduce. New `tools/ne_entry.py` does the lookup both
      ways; `--imports` shows JUNGLE.EXE imports 69 of the 82 ordinals and
      `S_007` is one of the 11 it never touches (no near/far call to `0x1514`
      in the DLL either, and the literal `14 15` occurs only in the entry-table
      record), so the clone is published but dead.
      **That redirects (a):** the raw create `1000:110C8` has only two callers,
      `S_007` (dead) and `S_009`, so `S_009` is the only live create and it
      always appends. The duplicate guard is the *app's*: `FUN_1008_5e9a`
      returns early when the handle's **descriptor-bank word `es:[bx+4]`** is
      non-zero (`5ee2`) and writes the new object back there after the create
      (`5fbe`) -- so the device finds-or-creates on the bank slot, not on the
      object table. The four key-28000 uids are exactly the ones whose bank
      entries read all-zero, so their guard never latches and the 2-player loop
      creates 8.
      **Measured 2026-12-09: the first gate is `v0723`, not the guard.** The four
      creates in `res452`/`res455` sit under `v0723 & {16,1,4,2}` (16 -> res466,
      1 -> res469, 4 -> res0754/471, 2 -> res474), and the same word gates
      `res453`/`res454`'s destroy loops. The port reads 0 at load, 0 on entry to
      `res452` and **1** by the time `res455` runs -- written at run time inside
      `res452` by a computed-uid store (nothing writes the literal uid in any of
      the 13 containers and it is not in JUNGBUGD's slot 3) -- while the device's
      eight slots need `0x17`. Also measured: the port issues **no** tag-0x05
      create for 466/469/471/474 at all; its two 28000 objects (0x1D5/0x1DA =
      res469/474) come from the builtin path, which is where find-or-create
      bites. Port order: (1) settle `v0723`, (2) then the per-uid guard, (3) then
      the show/hide pairs. `jg_dump_frame --objects` gives the count; the
      device's 8-at-28000 is the target once both sides are in one state.
      **Next (b):** run the show/hide pairs -- `res2745` destroys the four
      `0xFFEC` objects and is reached via `res2747`'s `L_007c`, and `res2747` is
      bound by `callfn 91 2793 21 2747` (builtin 91 appends a kind-21 record),
      which the port never dispatches. Details and record addresses in
      `findings/sprite_object_struct.md` "Both set mismatches traced to scripts",
      "The clone is `S_007` -- and nothing imports it" and "Measured 2026-12-09".
      Also: the create compare is *signed* (`1000:11124 jle`), which the port
      must keep so negative keys sort first.
- [ ] [L7] Five minigames playable; intro/credits/options/score screens — see P5.
- [ ] [L4] **Adopt the DOSBox-X debugger as the "why" instrument (2026-12-08).**
      The calibrated oracle has no breakpoints and cannot read above 1 MB, so
      every "why did this fail" question went to static analysis. `salva/dosbox-y`
      (DOSBox-X fork, `5c3d2a0`) builds in 4 min with `--enable-debug=heavy
      --enable-debug-lua`, boots this project's own Win 3.1 image to the menu, and
      exposes its debugger over a line protocol on `[dosbox] mcp_server` -- the
      engine is the TCP *client*, so `tools/dbxy_debug.py` listens. Measured:
      `PING`/`BREAK`/`EXEC CPU`/`EXEC BPLIST`/`EXEC RUN` all work. Two traps:
      SDL2_net must be linked (else the control server is a silent stub) and the
      emulator must run under a pty (the debugger refuses a redirected stdout).
      **Breakpoints work on the guest's 16-bit protected-mode code** (measured:
      `BP 14CC:56c2` fires, the pty log shows `(Running)` then the stop address;
      `14CC` is JUNGLE's Code2 selector, confirmed byte-for-byte against Ghidra
      and stable across boots). Two lessons are recorded there: a hit stops the
      guest and nothing resumes it (so "the title never advances" is always a
      breakpoint, not cycles), and `EXEC CPU` returns only the system summary --
      the general registers live in the ncurses screen, which is what the fork's
      `agent/parser` + Python client are for. Remaining: (a) a guest framebuffer
      capture for pixel compatibility (palette already matches to +-1, only the
      X11 geometry is wrong); (b) the card experiment itself, now one run: `BP`
      on the *return address* `14CC:5fb6` fires exactly on `5e9a`'s
      create-failure path, so no stack parsing is needed. `BP 14CC:56c2` alone
      is too broad (it also fires from `64b8`'s release path early in boot).
      **Keyboard bindings exist but do not navigate.** JUNGMAIN binds single letters
      on the event table's slot 2 -- `B`/`D`/`H`/`P`/`S` call `res32(index)` with
      index 1..5, so `D` is Bug Drop at the same seam a click uses
      (`findings/input_path.md` 1.2a). No arrow, TAB or ENTER binding exists in any
      of the 13 containers (arrows are player-control chords only). Pressing `d` on
      the device changes nothing beyond idle animation, so either slot 2 is not the
      keyboard's source or the game needs its own activation state.
      **Input overall: the keyboard works at the Windows layer, the mouse not at
      all.** `alt+F4` via XTest closed
      the running game (4,400 of 4,800 sampled pixels changed), so X11 -> SDL ->
      guest keyboard delivery is sound. Five mouse configurations all produced a
      **0** sign-region delta: locked/autolock off, integration/autolock on,
      locked/autolock on with blind relative aiming at five scales, integration +
      `usesystemcursor`, and capture toggled by keyboard `ctrl+F10`. The guest
      driver is alive (`INT 15h mouse ... device ID 0x00`), so the break is
      host->guest forwarding.
      **Patched entry works: the pre-roll is reached with no input.** Replacing
      the menu stream's last 8-byte tag-0x05 record (offset 0xC40) with the
      `op1-var` record `01 00 EF 8A 00 01 D1 8A` makes the menu call `res32(2)`
      at startup; the device then boots, plays its cinematic, and lands in Bug
      Drop's pre-roll with no click (`findings/debugger.md` 3d; the oracle image
      was restored afterwards).
      **New blocker:** the pre-roll freezes on its first frame -- time and
      synthetic keys do not move it -- most likely because `res32` is the *last*
      step of the click chain (`res551` -> step machine -> `res32`), so calling
      it directly skips the setup. **CORRECTED 2026-12-08:** it does not freeze,
      and that screen is not the pre-roll's first frame -- it is the player-*logo*
      chooser (`PLAYER CHOOSE YOUR LOG`), one step past the rules card, and it
      waits for a player choice while the guest keeps ticking (walk cursor
      2278 -> 2268 and 36 bytes of animation state over 6 s; ~800-1100 of
      307,200 pixels change per capture). The card is skipped because `res32` is
      the *last* step of the click chain (`res551` -> step machine -> `res32`),
      so calling it directly skips the setup -- `F1` on that screen builds
      nothing either. So the open item is input, not timing.
      Next: enter via the click chain
      (`res551`/`res575` with the BUG DROP object); then separate the two
      create-failure modes (`14CC:56C2` entry versus `S_009`'s allocation --
      `BP 14CC:5FB6` did not fire, which is not yet conclusive because an `S_009`
      failure never reaches it). **Measured:** arming `56C2` as well is useless
      across the boot -- it catches `FUN_1008_64b8`'s release path during the
      *cinematic* -- and after a stop+resume the guest reports "running" while
      the cinematic freezes, so any stop/resume session is untrustworthy for
      timing-dependent behaviour. The clean datum stands: with only `5FB6` armed,
      the pre-roll is reached and it never fires. **Next, in order:** (a) read the
      guest object count (`ctx+0x87C`, inside 1 MB, reachable with `MEMDUMP`) at
      the pre-roll -- 22 vs 23 settles "does the card exist" without any
      breakpoint. **Measured:** `MEMDUMP`/`MEMDUMPBIN` take a **selector**, not a
      paragraph -- sixteen paragraph dumps of the first MB came back
      byte-identical (same md5), while `14CC:5e9a` read correctly because `14CC`
      is a real LDT entry. **DONE 2026-12-08:** there is no 64 KB block to find --
      JUNGS01's context is a 17,088-byte data segment, selector **`1434`**
      (base `0x073440`, limit `0x42BF`, type 13/dpl 3) with `ctx` at **`+0x4A`**
      (linear `0x07348A`); its palette (`+0x4AC` = `ctx+0x462`) matches all 232
      JUNGMAIN entries byte-exactly and the count `1434:8C6` read **51** at the
      menu. Identity is not just the palette: `ctx+0x0C/0x10/0x14` hold the
      three hooks JUNGLE's sprite-init installs (`c59e:14cf`, `807c:14cf`,
      `69e4:14cf` -- `S_035`/`S_050`/`S_059`, `0x14CF` = Code2 `14CC` at RPL 7).
      The reusable route is the GDT flat code selector **`28:`** --
      `MEMDUMP 28:<linear>` reads any address, so sixteen 1 MB dumps scan all of
      RAM; `tools/dbxy_ctx.py --container FILE.BIN --check-hooks --ldt` does
      exactly that in one command (it also proves the block by the three hook
      far pointers). Measured with it: menu 51/52, the logo chooser 22, and with
      `--watch` a whole boot trace (see `findings/bugdrop_intro_timeline.md` 13).
      **Input, measured 2026-12-08:** the *keyboard* works on this engine --
      `F1` during the pre-roll builds the RULES/KEYBOARD card -- so only the
      mouse is blocked. Two cross-checks the same day: on the *oracle*, `KBD_d`
      via `/input/sequence` does nothing (slot-2 letters are not keyboard-driven;
      `KBD_f1` on slot 0 works), and entering the click chain by patching the
      stream to call `res551(<uid>)` fails -- the uid-to-sign mapping and the
      step machine's state are both missing. So `F1` is the mouse-free route to
      the card. **The card build, measured by object set (2026-12-08):** the
      device creates **6** objects (paper, banner, 3 buttons, banner strip;
      offsets and rects in `findings/bugdrop_intro_timeline.md` 13) while the
      port's `113 -> 95 -> 114` created **5** -- one short, the paper. The two
      objects that looked like a teardown are **not** part of the build (the
      chain has no create/destroy record and no builtin 102, the group keys
      differ, and the port's 113 run removes nothing while matching the device
      frame); they were intro progression between two boots. Decoding the set
      needed `S_001`'s walk re-read (`findings/sprite_object_struct.md` "the ctx
      walk"): the list entries are DGROUP offsets, not ctx-relative, and the old
      "degenerate list" was an off-by-0x4A read in both tools.
      `tools/dbxy_ctx.py --objects --diff` prints and diffs those sets.
      **FIXED 2026-12-08:** `jg_runtime_refuse_create_once` models the device's
      one lost load (`findings/create_gate.md` 7), so `--refuse-create 109
      --script 113` draws all six with the paper at rest `(93,0,547,393)`;
      against `refs/JUNGBUGD_f1_card.png` the frame goes **67.5 % -> 95.8 %**
      exact with coverage unchanged. Off by default, unit-tested
      (`test_refuse_create_once`).
      **(b) done 2026-12-08, negative:** `14CC:5fb6` (the frame-load-failure
      return inside `5e9a`) **never fires** -- 57 x `5e9a`, 24 x `56c2`, 0 x
      `5fb6` in one instrumented boot, and `56c2`'s hits are `64b8`'s *release*
      path, so 56C2 is not a create-failure indicator. That rules out the
      frame-load-failure branch and, with the 22-object pre-roll, the
      created-then-removed one; the create is simply never reached. Also firm:
      **any BP armed during boot hangs/crashes win386** (three occurrences), so
      boot-time BP experiments are not available on this fork --
      `findings/debugger.md` 3i, `create_gate.md` 8.
      Detail: `findings/debugger.md` 3c-3h.

### Decisions / housekeeping
- [x] Matching-decomp depth: **behavioral reference** (decided 2026-07-17;
      script-VM discovery favors it — game logic is data-driven script, so
      correctness = VM/builtin behavior + side-by-side verification, not
      instruction-level matching)
- [x] Medium vs large memory model: moot under behavioral decision; period
      toolchain kept only for verification experiments
- [x] Findings durability (2026-07-27): the 11 hand-derived DB tables (560
      rows) were reachable only through the gitignored `ne_analysis.duckdb`
      and creatable by no script. Now declared in `schema.py`
      (`create_findings_schema`) and snapshotted to `findings/*.csv`.
      **Re-run `3_review.py --export-findings findings/` at the end of any
      session that adds rows to those tables**, or the new work stays
      trapped in the untracked DB again.

## Next steps

Open work, priority order. Each item names the evidence it needs and how to
verify it; nothing here has started unless it says so.

### P0 — Finish the builtin library (114 entries; 0 live open)
Per-id status: `findings/builtin_port_status.md`; call-site counts there too.
Do the ones shipped content actually calls first.

- [x] **Fixed-point 121/122/123** — done 2026-12-03 (`test_builtin_fixed_point`).
- [x] **57 (strcmp), 22 call sites — ported 2026-12-04.** Runtime pool
      (`jg_runtime_string_set/get/resolve`, 32 x 128 slots, handle 0 = null,
      bit-15 = the scene's resource-string hook, else 1-based slot) + `case
      57` (args[0] leftmost, raw signed LSTRCMP difference), per
      `findings/string_builtin.md` §5/§9. Tests: `test_builtin_strcmp`
      (verbatim shipped RPN from res0133/0418/0424), `test_strcmp_pool_bounds`,
      and a corpus gate re-finding all 22 sites. **Open data gap:** nothing in
      the shipped containers writes the 128-byte pool (the loader
      `1008:bb7e` allocates it; the filler is a JUNGR01 export), so every slot
      is `""` today — a documented divergence with the slot-4 names hypothesis
      behind an off switch. 58/99/100/116/117/118 have **zero** call sites —
      leave them stubs with the divergence documented.
      Review follow-ups (2026-12-04): `jg_container_name` now skips empty
      fields like `parse_names` (BUGD's raw table has one after "Hyena";
      without the fix the hypothetical populator would stop at slot 4 while
      the shipped handles need 7-10); the resource-string hook and the
      "0x803E is type 14 in all five group-B files" claim are now tested
      (`test_strcmp_scene`, `check_strcmp_resource_ns`); the raw LSTRCMP
      magnitude is pinned (-99 / 32); hook-decline/NULL, handle boundaries
      (0x7FFF, 0x8000), `argc < 2` and a NULL runtime are covered; the
      resolver takes `const jg_runtime *` and tolerates NULL. The scene's
      resource branch is still a placeholder mapping (bit-15 handles are a
      separate string space in the original), documented at the code.
- [x] **124 COLLIDE, 8 sites — ported 2026-12-04.** The four "pointers" are
      plain script variables (`v0766` speed, `v0769` angle deg*10, `v076C` x,
      `v076F` y, stride 2 uid words), so `case 124` reads/writes them through
      the uid store exactly like 121/122/123. Faithful details: early-out is
      `*m1 == 0 && *m2 == 0` (the old `||` note was wrong), the `y1 == 30000`
      sentinel takes the base angle from `x1` unnormalised, the angle fields
      are decremented in place before the read (aliasing subtracts twice), and
      the FPU helpers truncate (901-entry table, `PI = 3.1415`, atan2/sqrt
      truncation), not `llround`. `test_builtin_collide` replays the ten §8
      vectors plus early-out-with-nonzero-base, magnitude aliasing, angle
      aliasing, negative wrap, scalar word truncation and `argc < 8`.
      Documented divergence: the original's early return hands back its DS
      selector `0x107B`; the port returns 0 (all 8 sites discard the result).
      Review follow-ups (2026-12-04): the `base + atan2` rewrite now wraps in
      16 bits like the original's `add` (spec §3.8 corrected); the stale
      "32-bit cosine table at seg1 0x7C10" comment is fixed; tests added for
      the negative/wrapping sqrt sum, 16-bit wrapping deltas, the sentinel
      overflow, `&m1 == &a1` aliasing, and three vectors that pin the
      four-digit `PI = 3.1415` (table entry 106 -> magnitude 2093; angle 57
      -> heading 448; atan2 pair (-200,-182) -> magnitudes 9999).
- [x] **131/132** — the object scratch word `+0x3E` (S_078/S_079) — done
      2026-12-03 (`test_object_attr`).
- [x] **134 (27 sites) and 138 (8 sites).** Both are pixel tests: 134 is
      `S_048` (group + visibility + rect intersect + "both sprites non-zero
      at the same pixel", composite-aware), 138 is `S_080` (rect test then a
      per-pixel transparency test, or `+0x5E` rect-only). Done 2026-12-03
      (`e6a3ace`):
      `scene_hit_builtin` in the scene override (needs the container), tested
      by `test_hit_tests` over every composite object in the corpus, and
      compared there against an independent in-test ground truth over the whole
      object box plus five offsets between object pairs (7,514
      transparent-inside points, 45 hit / 725 miss pairs). Both rect-only
      mutations were verified to fail the suite. The one-sided-mirror pixel
      mapping of `1000:2306` is still **unverified** (unreachable in shipped
      content) — see `findings/builtin_port_status.md`.
- [x] **111 (34 sites) — the mouse-over handler.** Not a cursor sprite: type
      14 is a command stream and nothing is drawn. `FUN_1008_3604` stores the
      handler (`DS:0x1518`), returns the previous one, gates on type 14 and
      ignores other handles; mouse motion (`30ae` -> `23c8`, hit test `S_029`)
      posts enter/leave events (`ea92`, drained by `35de` once per iteration)
      and the handler runs with `(object handle, enter flag)` in uid
      0x13FE/0x13FF. Ported 2026-12-03 (`7be582a`): `jg_runtime_set_mouse` +
      `jg_runtime_cursor_dispatch` + `jg_runtime_ops.hit_test` (the scene walks
      the object table top-down with the S_080 body), `JG_EVENT_MOUSE` in the
      platform layer. Tests `test_builtin_cursor` (state machine, records) and
      `test_cursor_hover` (JUNGMAIN's shipped handler 64 + its 8 menu items).
      Divergences and the decode: `findings/builtin_port_status.md`.
- [x] **Script arguments land in uid 0x13FE+k, frame_size is a local
      allocation only.** `1008:1b5e` (expr token 0x0D) lowers `DS:0x10AC` by
      `frame_size` and parks all `argc` arguments at the new base, so a callee
      reads parameter k at uid 0x13FE+k -- corpus-wide 4255 reads of v13FE and
      zero of v159E. The engine had this inverted (uid 0x159E, args dropped
      when `frame_size == 0`), which broke every shipped script-to-script call
      chain. Fixed with `fp` = the index of uid 0x13FE; nested-call and
      frame-width regressions in `test_script_call`/`test_script_call_nested`.
- [x] **The locals window descends (2026-12-04).** The argument fix above had
      the *direction* wrong: the original's local address is
      `[DS:0x10AC] + 0x27FC - 2*uid` (`FUN_1008_2020` spells it out), so uid
      0x13FE+k is the k-th word **below** the frame base, and a callee's slot k
      aliases the caller's slot `(frame_size + k)`. With the ascending copy a
      `frame=1, argc=2` call put the callee's slot 1 on the caller's slot 0:
      JUNGHIPP res2432's loop counter was reset every iteration and the scene
      ran **200,127 script calls** into the 1,000,000-step cap. Fixed;
      JUNGHIPP 133 calls / 9 objects, JUNGOPTS 195 -> 33. Decode, numbers and
      the token-0x25/0x26 correction: `findings/script_frames.md`. Tests:
      `test_script_call_nested` (pins the overlap) and
      `test_script_call_frame_overlap` (replays the shipped shape).
- [x] **Tokens 0x25/0x26 are peeks with an opcode-relative distance
      (2026-12-04).** `FUN_1008_1bf2` cases `'%'`/`'&'`: the top of stack is
      peeked (never popped), the short-circuit constant is pushed on top of it
      (net +1), and the jump target is `opcode + 1 + skip` -- the distance
      includes the token's own 2-byte operand and normally lands on the
      `&&`/`||` that recombines the pair. The engine popped and skipped 2 bytes
      short, which underflowed the expression stack 6x per corpus run
      (JUNGHIPP res0463 `... 16 26 09 00 ...`). `test_expr` now uses the
      shipped encoding plus a verbatim res0463 shape.
- [x] **Tag 0x01: the record form of a script call -- implemented 2026-12-04.**
      `FUN_1008_c63e` takes `{tag, u16 uid, u8 frame, u8 argc, u16 args[]}`
      (size `(argc+3)*2`), resolves the uid, parks argument k on uid 0x13FE+k
      exactly like token 0x0D (descending from the new frame base), lowers
      `DS:0x10AC`, runs the callee through `FUN_1008_cfe2` and pops. 206 such
      records in shipped content (argc 0..2); the engine dropped them all via
      the side-effect path. `jg_script_exec` now routes them through the same
      frame machinery as token 0x0D. It reconnects JUNGMAIN's animation half
      (`res15 -> res2 "01 00 07 8b 00 00" -> res56 -> res534 -> 536..542`) and
      moves the pinned corpus counts: JUNGMAIN 36 -> 37, JUNGBUGD 77 -> 80,
      INT1 11 -> 12, INT2 8 -> 9. Pixel score unchanged (93.0 / 94.2): the
      state variables still stop at the first step, see the fidelity item
      below.
- [x] **Script nesting guard.** `FUN_1008_cfe2` refuses to run a type-14
      stream more than 0x1E deep (`DS:0x1514`, fatal error 0x6A); the scene
      stops descending instead. Needed because the argument fix exposed deep
      recursion in shipped content.
- [x] **Interpreter faults are counted (2026-12-04).** `scene_call_script`
      dropped `jg_script_exec`'s status, so the JUNGHIPP step-cap loop and the
      JUNGOPTS recursion were invisible to every test. Now:
      `jg_scene_script_errors` (bad record, underflow, step cap, nesting cap,
      locals exhaustion -- **0 in all 13 containers, asserted**) and
      `jg_scene_script_noops` (a call through a word that is not a type-14
      handle, which the original also no-ops: JUNGHIPP 2, e.g. fn 0xA63E =
      uid of res 7023).
- [x] **JUNGOPTS's option menu recursed through handle 0 -- CLOSED by the
      frame-direction fix (195 -> 33 calls, 0 faults).** The runaway was the
      clobbered recursion counter, not the static-id table. The
      `v0667[v13fe]` static-slot read (uid < 0x13FE = resource-id table) is
      still not modelled -- the engine fills that region only from slot 3, so
      such an entry reads 0 -- but no shipped scene loops on it any more.
      Keep it as a documented divergence to revisit when a scene misbehaves
      (the original fills `DS:0x151E` from the resource manager).
- [x] **Per-container object/script counts are pinned (2026-12-04).**
      `test_all_scenes` now asserts scripts/objects/noops for all 13 containers
      instead of printing them: JUNGLE 6/3, JUNGMAIN 36/43, JUNGBUGD 77/13,
      JUNGBURP 86/32, JUNGHIPP 133/9 (2 no-ops), JUNGPINB 71/1, JUNGSHOT 42/4,
      JUNGINT1 11/10, JUNGINT2 8/9, JUNGCRED 7/1, JUNGOPTS 33/4, JUNGPRTY
      28/6, JUNGSCOR 20/17. Change them deliberately, with a reason.
- [x] **107 (60 sites) — ported 2026-12-04.** `case 107` writes one of the
      six VK words of an action chord (runtime `chord[2][6]`, DS:0x3C mirror)
      with the verified field map 3/5/7/6/1/2 -> word 0..5; unknown fields
      and slots > 1 are ignored. `test_builtin_107`. The consumer is decoded
      (see 137/the input dossier): `FUN_1008_4fde(handler, action)` clears
      the matching `DS:0x40BA` entries, expands the chord into
      `{action, handler, chord_byte}` and calls `FUN_1008_4e6e` for down
      keys; that poller and the binding pass remain unported (P3).
- [x] **115 (3 sites) — ported 2026-12-04.** S_075 -> FUN_1000_1754 computes
      one path step per axis (the engine's `jg_sprite_path_step`; the curve is
      the engine's existing non-Bezier formula) and writes x/y through the two
      pointer args. Script order, proven from the wrapper at `1008:138c` and
      FUN_1754's register split (AX = params 2/4/6 -> `outX`, DX = params
      1/3/5 -> `outY`): `(outX, outY, y2, x2, y1, x1, y0, x0, max, frame)` --
      the coordinates are interleaved (y,x). Returns x (the shared exit pushes
      AX). `test_builtin_path_builtin` pins t=0/t=max and the midpoint.
- [ ] [note] **114** — dead code (0 call sites). Leave the stub, note the divergence.
- [x] **137 (input-device attach), 5 sites — ported 2026-12-04.** Script
      order `(player, mode)`; helper `FUN_1008_488e(mode, player)`. The
      runtime keeps the two device slots as `{type, status}`, mode != 0
      attaches (keyboard stub kind -- the original derives the kind from the
      WIN.INI `InputMethod%d` profile path, still open), 0 releases.
      `test_builtin_137`. The per-kind binder dispatch
      (`3d06/4fde/73fe`) and the joySetCapture/GetKeyState backend are the
      remaining input-path work.
- [x] **120 (S_076 window), 5 sites — ported 2026-12-07 as a documented
      no-op.** `S_076` (JUNGS01 seg1 0x6df8 / file 0x7648, `lret 6`) is a
      whole-window scroll: store the sprite object in the module global,
      GETCLIENTRECT, derive the exposed strips from the object's
      `+0x862..+0x868` fields, COPYRECT, SCROLLDC x3, VALIDATERECT, redraw the
      borders via S_028. The wrapper (flat `0x273a`) pushes the module hwnd
      plus the two script words and returns the callee's AX, which S_076 never
      sets -- all five sites are statement position. The engine has no window
      or DC and re-composites whole frames, so the scroll is unobservable; it
      is now an explicit case with a 0 return, not the default stub, and
      `test_builtin_120` pins that it posts, arms and creates nothing.
      Correction: builtin 120 is **not** the input-device open path (that is
      the WIN.INI `InputMethod1/2` profile, unported); the 137 comment and
      this file said so before. Detail: `findings/input_path.md` §6.
- [ ] [note] **Zero-call-site ids: 27, 58, 99, 100, 104, 114, 116, 117, 118, 125.**
      Stub with a documented divergence (or port opportunistically when
      their dependency already exists). 125's decode (a destructive overlap
      blit between two bitmap resources via `S_077`/`S_019`/`1000:2848`) is
      recorded in `builtin_port_status.md`; it is **dead code** in shipped
      content and needs the sprite-descriptor model, so it stays a stub.

Verify per id with a unit test in `engine/tests/test_runtime.c` using
hand-computed values, and update `findings/builtin_port_status.md` in the
same commit (it is committed, unlike the DB).

### P1 — Audio mixer
The mixer landed 2026-12-03 (`engine/src/res/mixer.c`, 8 voices); decode side
was already byte-exact. The player now pulls PCM (`jg_scene_audio_mix`) and
paces it by the sink backlog (`plat_audio_queued`); the SDL backend only
plays bytes.

- [x] `jg_audio` mixer: 8 voices summed into one 22050 Hz/mono/16-bit stream
      with saturation; 16-bit signed and 8-bit unsigned (0x80 bias) sources;
      4-bit IMA streams share `jg_ima_state` with `jg_audio_decode`, so a
      rewind is exactly the `chan+0x5C` reset (`test_audio`).
- [x] Priority gating: `chan+0x7B || device+0x0C == 0 ||
      device+0x40 <= chan+0x72` (signed, so the shipped -1/-5 priorities
      always yield); only a non-override start updates `device+0x40`.
- [x] Wiring, with two decode corrections verified from JUNGA01's NE entry
      table + code: **A_025 (builtin 112) is pause/resume**, not play —
      `cmp [bp+6],1 / sbb / inc` then waveOutRestart(1)/waveOutPause(0) at
      seg1 `0x0EDE`; **tag 0x08 (A_029, seg1 `0x3E2C`/file 0x44AC) selects the
      channel and takes the `0x4032` start path**. A_037/A_039/A_008
      (tags 0x0E/0x0F/0x12) stop. A_011 (seg1 `0x28CC`) is the streaming-voice
      constructor.
- [x] **Formal review follow-ups (2026-12-04).** Reviewer verdict "accept with
      follow-ups"; applied: switching resources now stops the previous voice
      (a paused orphan could otherwise pin a slot and the device priority
      forever); re-selecting an already-queued channel re-activates it, so the
      paused-reselect path no longer resets to byte 0 and stays silent; the
      8-bit *coded* path is rejected in `jg_audio_source` instead of inventing
      a re-quantisation law; `jg_mixer_open` only recycles finished/stopped
      voices (never silently re-points an opened-but-unstarted one) and
      `jg_mixer_stop` clears the scene's `active_audio` too. Tests added:
      slot lifecycle/exhaustion, start-resumes-without-rewind, two-voice
      mixed pause, coded-8 rejection, a 628/628 type-7 source sweep, and the
      scene's reselect/pause/switch/stop-tag/leak-loop paths.
      Also verified from JUNGA01: the `device+0x40` write at seg `0x3BEE` is
      guarded by `chan+0x7B == 0`, so the repo note that said "unconditional"
      was wrong and is corrected in PROJECT.md / resource_type_notes.csv.
- [ ] [L6] Documented divergences (kept deliberately):
      A_011's 14-byte callback descriptor (data provider + optional open
      callback) is collapsed into a direct `jg_audio_src`;
      `device_refresh` clears `device+0x40` when the last voice ends, whereas
      A_040 is an explicit clear (only observable after a forced start);
      tags 0x0E/0x0F/0x12 stop the active voice unconditionally and ignore the
      0x12 filename payload (A_037/A_039 are per-object/conditional in the
      original); the reselect rewind is inferred from A_029's construct-then-
      start path, not directly observed; voice end is detected at mix time, up
      to the caller's ~100 ms lookahead before the device finishes; every
      voice is played as 22050 Hz mono 16-bit (rate/align validated only by
      the corpus sweep); `jg_mixer_set_volume`'s `(s*v)/255` law is a stand-in
      (A_026 is not wired); 8 voices is a design cap, not the original's ring
      depth.
- [ ] [L2] Verify against DOSBox audio captures (the capture hooks exist in this
      environment) rather than by decode + unit tests alone; all 628 shipped
      streams are 16-bit, so the 8-bit source path has no corpus witness.
      **UNBLOCKED 2026-12-08: the oracle has audio.** The silence was a guest
      configuration, not the game: `SYSTEM.INI` had `sound.drv=mmsound.drv` and
      no wave device, so `waveOut*` (JUNGA01.DLL) never initialised. The Windows
      3.1 media carries the stock driver as `C:\W31\SNDBLST.DR_` (`SETUP.INF`
      1113, "Wave,MIDI") -- but as a **14-byte** SZDD header, hence
      `tools/mssexpand.py`. `tools/oracle.sh snd` expands it into
      `SYSTEM/SNDBLST.DRV`, sets `[drivers] wave/midi/aux=sndblst.drv` and
      `[sndblst.drv] port=220 int=7 dmachannel=1`, and verifies both lines.
      Measured: menu-only capture **max -16.7 dBFS / mean -39.7** (was -91 = all
      zeros), whole run **max -6.0 / mean -26.2**, with a -30 dBFS swell at
      9.5-11.5 s -- structured content. So the environment is ready: capture,
      decode, and diff against the port's mixer. (Revert path:
      `SYSTEM.INI.nosnd`.)

### P2 — Sprite object model + composite objects
- [x] Descriptor bank / object field model decoded (2026-12-03) —
      `findings/descriptor_bank.md`. The bank itself is only needed for exact
      handle semantics; the object *fields* are what the builtins use.
- [x] **Anchor init: RESOLVED 2026-12-03 — it does not exist.** The object
      allocator is `LocalAlloc(LMEM_ZEROINIT, 0x5F)` (`1000:10c8`), so the
      anchor (`obj+0x00/+0x02`) starts at 0; the only movers are
      `FUN_1000_37ca` (`1000:3815`) via tags 0x24/0x3F and the re-bind state
      copy `S_045`. `S_009` receives `(0,0)` at the only call site. JUNGMAIN
      has zero move records, so its menu object's box really is
      `(-130,-105)-(-29,54)` — negative placements are normal here.
      **Corollary (see `findings/scene_viewport.md`):** the world is centred,
      so those world coordinates are drawn through a screen origin of
      `((w-1)/2, (h-1)/2)`. The engine applies it via
      `jg_scene_set_viewport`; with it, JUNGMAIN's sign sprites match the
      original pixel-for-pixel.
- [x] **Object-creation model ported (2026-12-03).** Tags 0x02/0x05 create
      objects (`jg_runtime_object_create`, handle = resource index), 0x3B/0x3C
      are now profile no-ops that keep the slot, moves force-instantiate, and
      objects are type-15 frame animations rather than raw type-1 sprites.
      `test_create_and_bind` / `test_profile_ops` (runtime) and
      `test_created_objects` (corpus, pins JUNGMAIN's `05 00 16 8B …` record)
      cover it. Effect on real content: JUNGMAIN 6→50 objects and 0→31,460
      rendered pixels, JUNGHIPP 515→56,909, JUNGSHOT 515→82,750.
- [x] **Behaviour binding (tag 0x05's type-13 block) — ported 2026-12-03
      (`81a6a95`).**
      `S_039` copies the payload into bounded runtime-owned storage and
      `jg_runtime_behaviour_tick` runs the `FUN_1000_45b2` enter / `4b16` tick
      dispatchers from `jg_scene_animate`. Kinds 1/3/5/6/7/8/9/10/11/12/14/15/16
      are ported (13 stores its latch but nothing consumes it yet; 17 is a
      frame setter that every shipped record makes a no-op via uid 0xFFFF);
      the movers 5/7/9/10/12 write the anchor through the
      `FUN_1000_37ca` equivalent, and 5/9 reuse the builtin-90/91 timer and
      interpolation machinery. Kind 2 (trigger), 19/20/21 (host script
      callback) and 22 (host set-sprite) stay inert and are counted by
      `jg_runtime_behaviour_inert`; see `findings/descriptor_bank.md` §8.
      Tests: `test_behaviour_delay_then_move`, `test_behaviour_timed_curve`,
      `test_behaviour_unknown_inert`, `test_type13_movers`. Note: shipped main
      scripts bind only resource 44 (kind 1) and kind-2 trigger tables, so the
      natural moved-object counts are unchanged (JUNGMAIN 0/50, JUNGHIPP
      1/17, JUNGBUGD 1/22, JUNGSHOT 1/37); the corpus test binds the scenes'
      own mover payloads through tag 0x05 and measures 1→2, 0→1, 1→2, 1→2.
- [x] **Kind 2 reversed and ported (2026-12-03, `c81dbe0`) — it is not a
      trigger.**
      `1000:0d3c` is the dynamic-composite updater: on its interval it resolves
      up to 4 frame indices (from the record's uid list, `0xFFFF` skipped)
      through the object's own type-15 frame bank, replaces the part set, and
      advances when evaluated. Ported as `JG_MAX_PARTS`/`part_sprite`/
      `part_count` plus a composite render path (each part boxed at the object
      anchor, object rect = union). Full instruction-level spec in
      `findings/descriptor_bank.md` §9. Tests: `test_behaviour_kind2_parts`,
      `test_composite_parts` (real content: JUNGSHOT 1 composite / 2 parts,
      JUNGMAIN 2 / 3 parts).
- [x] **Kinds 18–22 host dispatch — decoded 2026-12-07; nothing shipped is
      left to wire.** 19/20/21 share the JUNGS01 staging `FUN_1000_43be`
      (`ctx+0x0C` callback, two latches, staged record at `ctx+0xA84`, called
      with `(staged, obj+0x3C)`); JUNGLE's `FUN_1008_c59e` then switches on the
      staged word: 0x12 → an import op, 0x13 → an unidentified 5-arg import
      call, 0x14 → the command stream (ported as the inline run), 0x15 → the
      script callback (wired as kind 21). Kind 22 does **not** use `ctx+0x0C`:
      `FUN_1000_4d86` binds a *preloaded sprite* far pointer from the record,
      gated by byte `+0x0A`, and returns 0 (stay) either way. **Corpus
      census: kinds 18/19/21 = 0 records, 20 = 2339, 22 = 1** — and that one
      (JUNGLE.BIN res87) is gated off, so it is a verified no-op. Ported: the
      kind-22 gate (stay, no inert count) + a `beh_enter` stop, kind 19 inert
      with the census recorded, kind 21 unchanged. Tests:
      `test_behaviour_kind22`. Detail: `findings/descriptor_bank.md` §8.
- [x] **Type-10 is a hot-spot override** (`{uid,dx,dy}` → the referenced
      type-1 drawn with `+0x0A/+0x0C` replaced), not a placement table. Ported
      with the animation work: the scene indexes the 68 type-10 resources at
      open, frames that name one resolve to the sprite with the override hot,
      and render/rect/hit tests all use it (`test_type10_frame`).
- [x] **Composite objects** (runtime-only, behaviour type 2): part list from
      the script's uid arguments, max 4 parts, built at `1000:0d3c`, drawn by
      `1000:0c48`; ported with the kind-2 work above (`test_composite_parts`,
      `test_hit_tests` — the part arrays feed 134/138).
- [ ] [L7] **The creation gate — the live object table settles the card
      question (2026-12-08).** The Bug Drop card's load order is *not* a
      script-order difference: the device runs `res988 -> 559 -> 62 -> 93`
      at load (988's call is unconditional), but its object table holds **22**
      objects for the whole pre-roll and **28** after the reveal (+6 = card +
      4 buttons + text), then 22 again on Esc; no transient object appears at
      120 ms resolution, and no shipped record can destroy it (§10's scan:
      the uid appears in no operand, only 93 writes `v0688`). So the
      original's **load-time creation fails** and the reveal's succeeds --
      the same `S_009` -> frame-array build (`S_003` -> `FUN_1000_1278`)
      failure the draw-gate item describes. The port's create gate is too
      permissive (it only checks the type-15 uid and the `+0x0C` sentinel),
      which is why its card exists at load and its 113 adds only five
      objects. Measurement and tooling: `findings/bugdrop_intro_timeline.md`
      §11, `tools/oracle_objects.py`.
      **Mechanism (11.1):** the create chain is `1008:5e9a` -> `S_009` ->
      `FUN_1008_5fdc` -> `S_003` -> `FUN_1000_1278`, and its only reachable
      failure is the first frame's *sprite far pointer* not resolving
      (`FUN_1000_606e`); res109's payload is one frame (res110) with initial
      sprite uid 0xFC17 -> handle 0x7148, which the live list shows at the
      card page (`+0x02 = 29000`).
      **Probed and reverted (§11.2):** gating creation on the renderer's
      `frame_sprite(handle, 0)` drops far too many objects (JUNGBUGD 22 -> 8,
      JUNGPRTY 26 -> 1) because `5fdc` accepts frame types 1/0x10/10 after
      resolving through the variable store, while the renderer only accepts
      media uids. Even a faithful classification would **not** fail the card
      (its frame is the literal uid 0x8B3D = res110 and resolves either way),
      so the device's failure is the first frame's *sprite far pointer* not
      resolving (`FUN_1000_606e`).
      **Settled 2026-12-08 (`findings/create_gate.md`): there is no
      availability state to model.** `1000:606e` is "the object's own 20-entry
      frame cache, else the app's load hook", and the hook is
      `FUN_1008_69e4` (`ctx+0x14`, installed once by `S_059` from the sprite
      init `FUN_1000_028c`), a refcounted loader whose only failure is
      `RESLOADRESOURCE` returning 0 -- index out of range, `MMIOSEEK`,
      `WINMALLOC`, or a decoder failure. Sprites are loaded on demand and
      synchronously; nothing consults a per-scene "loaded" set, and a
      scene-init phase rule is ruled out too (the same load chain creates the
      port's 20 pre-roll objects). So the gate cannot be derived from the
      content and a faithful port of it is a no-op. What is still needed is
      the *cause* (failed create vs created-then-destroyed), which the
      oracle's API cannot breakpoint: mark the teardown `FUN_1008_56c2` (only
      reached from `5e9a`'s failure path) with a byte via the Lua sandbox,
      cold-boot, click the sign, read the byte after the pre-roll. Meanwhile
      the port's pre-roll is **20** objects (not 21) against the device's
      counter 22, and the card is object 0.
      **Measured 2026-12-08 (`findings/bugdrop_intro_timeline.md` §12):
      that one create is the entire gap.** Pointing script 93's create word at
      an unused variable (`0x0688` -> `0x0000`, a 2-byte patch to a copy of the
      container) makes the load-time create fail the way the device's does and
      moves the port from **59.0 / 58.6 %** (`t00` / `t04`) to **93.0 /
      92.6 %** for the pre-roll, and from **67.3 %** to **94.8 %** against the
      device's settled card (`t11b`). So the reveal chain, the slide and the
      card's text/buttons are all correct; nothing else needs fixing. **Open
      decision (2026-12-08): a **16-bit arena model**, because the real
      mechanism is a failed `RESLOADRESOURCE` and only a model can be
      faithful. **Stage 1 landed** (`findings/residency.md`,
      `engine/src/res/residency.c`, `test_residency`): the ledger counts every
      resident resource the way `FUN_1008_666a`/`FUN_1008_69e4` do -- `raw`
      (the container bytes) plus `px` (the expanded bitmap) -- with the
      object's 20-entry MRU frame cache and the tag-0x06 backdrop, and an
      unlimited arena, so it is a measured no-op (device scores unchanged,
      22/22 ctest). **Stage 1.5 landed (2026-12-08): the `5fdc` walk, i.e. what a create
      really loads.** Non-strict payloads (`+0x10 == 0`, the shipped default)
      load *every* sprite word of the frame list, not just the first; strict
      ones defer all but the first. Frame lists also mix resource types
      (`res537` = a type-13 behaviour followed by 20 sprites), and a word below
      `0x159F` resolves through the script variables to the handle it holds.
      With that in, Bug Drop's pre-roll holds **1,053,164 px** (183 loads, 23
      evictions), the menu 1,342,684, JUNGHIPP 1,820,712 -- and no pixel moved
      (59.0/58.6, 67.3/94.8, menu gate identical).
      **The arena is still not decidable:** the card remains the *first* create
      of the load chain (`live=0 -> 179,208`), so a budget that refuses it is
      smaller than what the scene itself needs. The one gap that can still
      rescue the hypothesis is the **scene switch**: the port builds a new scene
      and starts its ledger at zero, while the original loads the new scene with
      the old one's 1.34 MB still resident and frees it afterwards (which would
      also explain the reveal succeeding 11 s later). **Next:** carry the ledger
      across `jg_scene_follow_link` and re-measure the interval at the card's
      create; if it stays empty, the heap story is dead and the card takes the
      documented divergence. Gate either outcome on 93.0 % / 94.8 %.
- [ ] [L7] **The draw gate `obj+0x4E` and the creation default (found 2026-12-08).**
      `FUN_1000_36a2` (`1000:36a2`) paints nothing while `+0x4E` is 0; the
      byte is set by `S_043` (`1000:3a9e`, `= 1 - (frame count == 0)`) which
      the per-frame dispatcher `FUN_1000_4b16` calls for every object with a
      behaviour, plus the kind-2 composite and the behaviour-type-1 tick.
      Creation (`1008:5e9a` -> `S_009` `1000:15b0` -> zeroed `LOCALALLOC`)
      leaves it 0. Two porting directions were measured and reverted (they
      break `JUNGOPTIONS res69`'s `if (68(obj))` guard, which expects a fresh
      object to report non-zero), so the engine still sets `visible` at
      creation as a proxy. Detail, numbers and the remaining probe:
      `findings/object_visibility.md`. Related correction in the same note:
      type-15 `+0x0C` is the group id (`obj+0x38`), and the real creation
      failure is the frame-array build (`1008:5fdc` -> `S_003` ->
      `1000:1278`), not `S_009`. Replacing the `+0x0C` gate with that
      condition is the follow-up.
- [x] **Builtin 90/91 builds behaviour RECORDS (done 2026-12-08).**
      `FUN_1000_5d80`/`5da8` (S_069/S_067) -> `FUN_1000_57d6` -> per-type
      builders calling `FUN_1000_52c6(kind, obj)` / `FUN_1000_5d06`, so an
      object holds several records at once and `FUN_1000_45b2`/`4b16` walk
      them in order. Ported for kinds **1, 9, 16 and 21** (the four the card
      page uses) with the exact constructor layouts, the append/replace split
      (builtin 90 calls `FUN_1000_5324` first, so it REPLACES; builtin 91
      appends), `FUN_1000_44e8` (speed -> step count) and kind 9's
      `FUN_1000_3ee2`/`3e82` absolute interpolate. Two timing corrections came
      with it: 45b2 case 0x10 calls **S_041 (timer B)** and only S_036 (timer A)
      for the second word -- the port had them swapped -- and kind 9/kind 5
      tick on **timer B** (+0x14/+0x1C), not timer A. The record frame-size
      table was also incomplete (kinds 3/4/18/19/20/21 were 0; 21 is 14 and is
      load-bearing now). `test_bugdrop_card_records` reproduces script 113's
      four calls: the paper travels y = -437 -> -43 in ceil(394/32) = 13 steps
      at the kind-16 interval and then sits on the kind-21 callback. Detail:
      `findings/behaviour_records.md` §9. The card still does not *paint* --
      that is the load-order item (§10.3), not this one.
- [ ] [note] Then: 125 (composite overlap blit, dead in shipped content), 107 (P3
      input).

### P3 — Event-table reader and the rest of the input path
Model corrected 2026-12-04 by `findings/input_path_p3.md` (instruction-level):
**there is no key poller.** `FUN_1008_0000` is a PeekMessage/Translate/Dispatch
pump; input is event-fed through the WndProc. `DS:0x40BA` is a 256-entry,
stride-4 `{action, latch, state}` table keyed by VK, derived from the
builtin-107 chord record (`DS:0x3C + slot*12`, six `{vk,state}` pairs), with
`4fde` = bind + level seed (GetKeyState), `4e6e` = consume on press,
`1008:4efc` = re-arm on release (+ 200-unit settle callback), mask
`DS:0x48D1[action]` → code `DS:0x54[mask]` (`0x88` suppresses) →
`FUN_1008_3fe4(action+1, code)`. Action id = `slot[+0x1FF] - 1`, which is what
ties 107 and 137 together. The older §2/§13 model in `input_path.md` (4-slot
`0x4ADB` table with a 4×256 poller, joystick buttons 1..4) is contradicted and
must not be built on.
- [x] **Key-action layer ported 2026-12-04.** `jg_runtime_input_bind/
      key_down/key_up/input_tick` + the per-player `3fe4` machine; the shipped
      chord state bytes (`DS:0x3C`) and the 16-byte mask decoder (`DS:0x54`)
      are image data, now constants in `runtime.c`; `dda6` and the
      GetKeyState seed are ops hooks. Auto-repeat is not modelled (history
      nibble only); VK 0x100 rejected (original overruns into the device
      block); chord VK 0 = unbound. Test: `test_input_action_layer`.
      Detail: `findings/input_path_p3.md` §7.
- [x] **Builtin 137 — real `488e` semantics, ported 2026-12-07.** The owner
      map write (`DS:0x48CB[base]`, both modes), the mode-0 "release only"
      (it skips the *other* player's unbind but still runs the own dispatch
      tail), the other-player guard (`owner[obase] == other`), and the kind
      dispatch (1/2/5 → `3d06`/`4fde`/`73fe`; only the keyboard binder is
      modelled). Corrected the kind numbering: **keyboard is kind 2**
      (`4fde`), not 1 (the engine's stub had 1 = the joystick binder).
      Dispatch uses the kind the slot had on entry, because the engine's attach
      stands in for the missing device-open path (builtin 120's `S_076`).
      Tests: `test_builtin_137` + `test_builtin_137_semantics`; corpus counts
      unchanged (shipped sites still have `+0x1FF == 0`, so they bind action
      0xFF, which names no chord). Detail: `findings/input_path_p3.md` §1.7.
- [x] **Q1 answered 2026-12-04.** The window proc `FUN_1008_f1c8` sends
      WM_KEYDOWN/UP to `2f72`/`304e`, which call `4e6e`/`4efc` when
      `DS:0x5A53` is set and then read the tag-0x0C script table at
      `DS:0x4ADB + vk*11` (down/shift/ctrl/up/disabled). Mouse buttons go to
      `2b04`/`2d2a` instead -- SetCapture, hit-test, and a click **event**
      (`FUN_1008_ea92(0, object_uid, click_script)`) to the hit object's own
      click script. Middle button is not handled. Detail in
      `findings/input_path_p3.md` §6; the "mouse-button slots" item above is
      a phantom and should not be ported.
- [x] **Mouse click events — ported 2026-12-07.** `jg_runtime_mouse_button`
      posts the hit object's click script with the object uid as argument 0
      (`ea92(script, uid, 0)`), and tag 0x04 is now executed, so the shipped
      menu's scripts are live: res533 gives the eight menu items
      `0x8D05..0x8D0E` (handles 104..126) and ten click rectangles register
      from res129/1743/2429/852/936. Decoding corrected two earlier notes: the
      object's script is payload word **+0** (written by tag 0x04), not `+6`
      (+0x11/+6 is the never-set alternate path), and `DS:0x55D9` is the
      record's **region table**, not a collision tuple — see
      `findings/input_path_p3.md` §6.1. Buttons keep feeding GetKeyState keys
      1/2/4 (`main.c` sets the key and posts the click). Tests:
      `test_tag4_click` (runtime, all four branches) and `test_click_regions`
      (corpus: the ten rects, the eight menu scripts, a centre click that
      lands in the big region). Divergences: drag tail and the payload+0x11
      path unmodelled; tables capped (32 regions / 128 handles).
- [x] [B5] **Live-oracle blocker:** a warm Windows restart falls back to SVGA
      800x600x16 and the game refuses to start. `tools/oracle.sh run` now cold
      boots and polls `bios_mode_number == 257` for exactly this, and
      `oracle.sh verify` refuses to print numbers otherwise. **The driver
      arrived and the mode gate is solved (2026-12-07).** The `S3 Trio 64V+
      Win31 Win95 Drivers.img` OEM disk is sufficient: its Win 3.1 side
      (`::/WIN31`) has `OEMSETUP.INF` profile `D0608` = 640x480 256 colours,
      and `oracle.sh driver` installs it deterministically (file copy + 15
      `SYSTEM.INI` keys, no keystrokes; the shipped VDD must stay `*vddvga`).
      Result: **VESA 0x101 (640x480x256) reproduced, `oracle.sh run` alone**.
      Two traps are encoded in the script now: the S3 driver writes
      `[386Enh] display=*vdds3764` on its first boot but that VxD's *internal*
      name is `VDDVGA`, so `fix_vdd` rewrites it offline before each cold boot;
      and editing `SYSTEM.INI` with the guest alive once dropped the whole
      `[386Enh] device=` block, so `driver` stops the instance and
      `tools/ini_set.py` writes atomically. New blocker: the frame is still all
      zeros — carried forward as `B6` below (diagnosed 2026-12-07: the Trio64
      blitter, not the palette). Toggle list and evidence: `findings/oracle.md`
      section "The S3 256-colour driver".
- [x] [B6] **The oracle draws: CLOSED 2026-12-07.** `tools/oracle.sh svga`
      installs WfW 3.11's generic `SVGA256.DRV` and pins
      `machine = svga_et4000`; the menu comes up at BIOS mode **0x2E**
      (640x480x256), **100.00% of its 307,200 pixels** are palette-exact, and
      `oracle.sh verify` measures the engine at **95.5%** exact index match
      (287,529 px, 0 weak 80px tiles). Three corrections to the note below:
      `SVGA256.DRV` is not a VBE driver (its chip table has no S3 and sets a
      legacy vendor mode, so under `svga_s3` it fails with "An error occured
      while trying to initialize the video adapter"); the VDD must be named by
      **file** (`display=vddsvga.386`, not `*vddsvga`) because its LE module
      name is VDDVGA; and the game shows a *title* screen for ~65 s first, so
      `tools/menu_gate.py` gates on the palette (title 10.3% explained, menu
      100%). The file set comes from the WfW 3.11 disk images KWAJ-compressed
      and is expanded with `tools/kwaj_expand.c` (libmspack); bytes stay in
      `~/.cache`, never the repo. `oracle_menu` no longer skips on this
      machine: `oracle.sh capture` leaves frames in
      `~/.cache/jungle-oracle/refs/`, `oracle_gate.py` looks there, and with
      the 2026-12-07 capture it **passes** (17/17 ctest) at 95.53% /
      95.73% / 96.60% (tick 0 / 22 / best phase 95). Full decode: `findings/oracle.md`,
      "B6 closed".
      (The superseded narrowing follows.) **The Trio64 blitter is the
      blocker, not the palette.** The black frame is now attributed with
      measurements (`findings/oracle.md`, the 2026-12-07 "later" section):
      `tools/oracle.sh smoke` paints VESA 0x101 from the DOS prompt in 12 s
      (65,280 non-black pixels, rows 0..102, 64 DAC colours), so the engine,
      the DAC and the capture route are healthy; the S3 driver's entire I/O
      trace is 24k writes to `0xBEE9` (the Trio64 BitBLT base) that the
      engine's 8514/XGA-compatible handler drops as unhandled, the window it
      leaves behind is untouched `0xFF`, and the visible bytes are a uniform
      index 0 (proven by painting DAC entries 0 and 255 from outside). Every
      `[display]`/`[boot]` toggle is refuted, including `vesa_nolfb`. So this
      driver has no software fallback and no key will fix it. Next route (a
      fetch, not a code change): **WfW 3.11's generic `SVGA256.DRV`**, a
      software VESA 640x480x256 driver; fallbacks are an S3 driver from the
      `0x9AE8` generation or an engine with a Trio64 BitBLT (DOSBox-X, which
      loses the REST automation). Win 3.1's `8514.DRV` is *not* one — the
      engine maps the 8514 register set at the S3 base only. The
      2026-12-04 reference frames are gone (they were in `/tmp`), so
      `oracle_menu` no longer skips (2026-12-07, see B6).

### P4 — Side-by-side verification harness (STARTED 2026-12-03)
- [x] **The original now runs headless.** `dosbox-automation` 0.85.1 + Win 3.1
      (`setup /H:SETUPVGA.SHH /S:` from merged floppy files) + the S3 256-colour
      driver (retail SVGA is 16-colour and the game refuses), game files copied
      from our byte-identical corpus. Recipe and gotchas in
      `findings/oracle.md`.
- [x] **Palette model proven by observation:** 100.00% of a captured menu frame
      is explained by `round((palette[i] >> 2) * 255 / 63)`, i.e. the container
      palette through a 6-bit DAC — `PALETTE_BASE = 10` confirmed, and the
      reference frame recovers to palette indices for a like-for-like diff.
- [x] **First measured gap:** the engine reproduces **10.7%** of the main menu
      (32,864 of 300,569 non-black pixels; 36 of 48 tiles under 10%), with 95%
      of its palette entries also used by the original — so palette/sprites are
      right and *layout* is what's missing. Counting on-screen black as
      unpainted (3,911 engine pixels use the black-aliased entry 194) gives
      9.6% coverage; both describe the same frame.
- [x] **In-repo harness:** `engine/tools/dump_frame.c` →
      `jg_dump_frame` (headless, SDL-free, `--ticks/--tick-ms/--mouse`) and
      `tools/compare_frames.py` (raw/PNG reference → recovered palette indices
      → coverage, exact positional match, entry overlap, missing/extra
      indices, per-tile worst-first report, `--diff-png`, `--json`,
      `--min-coverage/--min-match` for gating). Reproduces the first-diff
      numbers exactly. One convention is pinned: reserved DAC black and the
      container's black entry are indistinguishable in a capture, so screen
      black is normalised to index 0 on both sides (`--keep-black-indices` to
      compare raw indices). Recipe and reconciliation: `findings/oracle.md`.
- [x] **Centred world / viewport (2026-12-03).** World (0,0) maps to screen
      `((w-1)/2, (h-1)/2)`: every sign object in the captured menu agrees on
      exactly (+319,+239) for a 640x480 frame (95-100% per-object index
      matches; sharp 1 px peak), and a 640x480 hot-(0,0) backdrop at world 0,0
      lands on screen 0,0 under the same origin. Implemented as
      `jg_scene_set_viewport` (player + `jg_dump_frame` call it), pinned by
      `test_viewport`. Menu effect: coverage 9.6% -> 25.4%, positional matches
      272 -> 10,412, entry overlap 121/127 -> 128/128, weak tiles 36 -> 24.
      Details: `findings/scene_viewport.md`.
- [x] **Tag 0x06 backdrop rendered.** `jg_scene_render` picks the variant that
      matches the frame size (800x600 vs 640x480), decodes with the engine
      decoder (which applies the DIB row flip) and caches it, then blits it at
      world (0,0) through the same box formula as sprites — a 640x480
      hot-(0,0) page lands on screen (0,0). `test_backdrop` pins both
      resolutions. Handler chain: `1008:c724` case 6 -> `05a6` -> `032c` ->
      `0416` (load uid into `DAT_1020_0e2c/0e2e`); all 13 containers bind one.
- [x] **DIB-flip trap documented, pool theory retracted.** `render7l`'s
      `decode_sprite` returns storage (bottom-up) order while the engine and
      the screen are top-down; the earlier "2.59% backdrop match" and the
      cross-container art "matches" were upside-down/sparse-sampling artefacts.
      `/proc/<dosbox>/fd` confirms only `JUNGMAIN.BIN` is open at the menu.
      JUNGMAIN's own 640x480 page flipped matches 87.85% of the frame — no
      resource pool is needed. See `findings/scene_viewport.md` §3.
- [x] **Type-15 `+0x0C` initial-sprite gate — the PAUSE sign.** `FUN_1008_5e9a`
      resolves `payload+0x0C` to the initial-sprite handle and passes it to
      `S_009`; an out-of-range handle (0xFFFF, the unset uid-table entries)
      makes creation fail, so the object never exists. JUNGMAIN object `0x8B02`
      (res51) is exactly that case; gating on it removes the PAUSE board and
      lifts menu agreement 74.4% -> 93.0%. Pinned by
      `test_initial_sprite_gate`. Rejecting *all* non-type-1 initial uids
      scored worse (92.6%): the gate is out-of-range only.
- [x] **Type-10 hot-spot frame entries + tag 0x18 rebind (2026-12-03).**
      A type-15 frame may name a type-10 resource (`{sprite_uid, i16 dx, i16
      dy}`) whose referenced type-1 is drawn with the override hot spot; the
      render/rect/hit paths and the corpus ground truth all resolve it now
      (`test_type10_frame`). Tag 0x18 (`1008:e7a6`) re-binds an object to
      another type-15, binds a behaviour and runs an optional script
      (`test_rebind_record`). Both are primitives of the animation timeline;
      the timeline itself still does not run (next item).
- [x] **Menu animation timeline trigger — found and wired 2026-12-04.**
      The registration is tag 0x1D -> `DS:0x14E6`, operand stored **raw**
      (`FUN_1008_c724` case 0x1d). res0 registers res16 as the **scene script
      uid 0x8ADF**: the base is 0x8ACF (the mouse-over bridge's base), not
      0x7531. The window proc runs it on WM_ACTIVATE / WM_WINDOWPOSCHANGING
      (`FUN_1008_f1c8` -> `FUN_1008_edbc`), and the engine now models a
      focused window with `jg_scene_focus()` after `run_main`. Verified with
      `JG_TRACE_SCRIPTS=1`: focus -> res16 -> res15 -> **timer 0** (tag 0x13,
      10 s) -> res131 (a 28-byte script whose only record is tag 0x08 for
      audio handle 532). So this timer is an *audio* cue; the scripted pose
      timeline is not started by it. Full chain, kind-21 host-callback decode
      (`FUN_1000_43be` staging at `ctx+0xA84` -> callback at `ctx+0x0C`) and
      the remaining questions are in `findings/animation_timeline.md`.
      The oracle is unchanged (94.2% exact at 100 ticks; the timer fires at
      10 s, and its effect is audio). Tick-to-tick visual movement already
      comes from the type-1/5 behaviour animation.
- [x] **Kind 21 (timeline behaviour) — implemented 2026-12-04.** The staged
      record's params are raw and word0 is a script **handle**, proven three
      ways: builtin params are handles (the same call's object arg 579 is used
      directly), no script ever references uid `0x022F`, and the two uid bases
      coincide mod 2^16 (`0x8ACF == -0x7531`, and `FUN_1008_669c` resolves by
      adding 0x7531 with wrap). `store_bparams` now keeps type-21 params raw;
      `jg_runtime_behaviour_tick` runs `bparam[0]` with `bparam[1]` parked at
      uid 0x13FE under a `kind21_busy` latch (the original's `ctx+0xA7F`).
      Dormant in the menu until something starts res551; tests
      `test_builtin_type21` + the updated type-21 param assertion.
- [x] **What starts res551 — FOUND and wired 2026-12-04: tag 0x15.** Every
      container's res0 ends with `15 00 d0 8a` = "run script uid 0x8AD0"
      (res1); res1 runs the screen script (JUNGMAIN res57), which runs res543,
      which calls res551(step) at scene load. `jg_script_exec` now implements
      tag 0x15 (`{tag, u16 uid}`, argc 0) instead of forwarding it to the
      effect hook. Verified: res1 -> 57 -> 543 -> 551 -> 556 at load.
      Correction (2026-12-08): 559 does **not** run every frame. Its kind-21
      record is appended *behind* res581's `{20, 12, 1}` block, so it fires
      only once that block's 5-frame/83 ms pose window has finished and the
      walker reaches it (`runtime.c` beh_tick case 21); the old single-record
      model fired it from the field model on every frame. Analysis and the
      full call graph: `findings/timeline_start.md`.
- [x] **Harness gated as a corpus test (2026-12-04).** `oracle_menu`
      (`engine/tests/oracle_gate.py`) runs `jg_dump_frame` through
      `tools/compare_frames.py` and fails below the floors, for tick 0
      (coverage >= 0.99, match >= 0.948) and tick 22 (>= 0.950) plus a
      best-phase sweep (>= 0.965). It exits 77 -- ctest "skipped" -- unless
      `JUNGLE_DATA`, a captured reference (auto-found under `JUNGLE_DATA`,
      `JUNGLE_ORACLE_REF`, or the newest frame in
      `~/.cache/jungle-oracle/refs/` since 2026-12-07) and Pillow are all
      present, because the reference frame is copyrighted content. The floors
      are a ratchet: raise with an improvement, never lower. **Live on this
      machine as of 2026-12-07** (B6 closed): 17/17 ctest pass, measured
      95.53% / 95.73% / 96.60%. Re-measured 2026-12-08 after the 90/91
      record port: 95.58% / 96.10% / **97.01%** (best phase tick 15), and
      the floors were raised to 95.3% / 95.8% / 96.8%.
- [x] **`--clusters N` in `compare_frames.py` (2026-12-04).** Connected
      regions of wrong-index pixels, largest first, with each region's box and
      dominant reference palette entries; also in the `--json` report. This is
      what showed the menu residual is absent sprites (6,892 px Pumbaa, 5,844
      px waterfall, 1,644 px frog), not animation phase -- see
      `findings/script_frames.md` §4.
- [x] **The oracle environment is reproducible (2026-12-07).** `tools/oracle.sh`
      extracts the media, merges the six Win 3.1 disks, runs the unattended
      setup with an answer file (`network=` must be cleared or a LAN Manager
      dialog blocks the first boot), copies the game in, snapshots `C:` (53 MB)
      so a re-spin is a restore, and drives the instance over the REST API:
      `run` cold boots and waits for VESA 0x101, `capture` saves PNG + raw +
      info/text reference frames, `verify` diffs the engine against them,
      `doctor` prints the checklist. Measured here: install ~60 s, and with no
      S3 driver the game reproduces the "requires 256 colors" refusal. Recipe
      and API gotchas: `findings/oracle.md`; README shows the commands.
- [x] **The player path is gated (2026-12-08).** `tools/player_shot.py` runs
      `build/jungle <scene>` on a private 640x480 Xvfb display, grabs the
      window with ImageMagick's `import` and inverts it back to palette
      indices (the container palette verbatim, not the DAC's `expand6`), so a
      player frame drops into `compare_frames.py --engine-frame` like an
      engine dump. `ctest player_gate` requires the best `jg_dump_frame` tick
      in a 1 s window to agree on >= 95% of pixels; measured 98.43%
      (302,362/307,200). Against the device capture with no phase search:
      96.0% of reference paint. This is the only test of the palette LUT,
      texture upload, window size and audio pump. Skips (77) without
      Xvfb/import/Pillow/the SDL player/`JUNGLE_DATA`. Detail:
      `findings/oracle.md` "The player under Xvfb". Also note: SDL3 scales
      the window when the display is not 640x480 (an 800x600 Xvfb produced a
      1.25x, 23,969-colour grab), which is why the tool pins the size.
- [ ] [L6] Keep the documented-divergence list current (mesh with `findings/`), so
      drift stays visible now that the comparison is index-for-index.

### P5 — Milestone: JUNGMAIN.BIN to the main menu
- [x] [B4] **Converted assets are what the engine draws — done 2026-12-07.**
      `jungle/assets.[ch]` opens `manifest.json`, `jungle/json.[ch]` parses it,
      `jungle/png.[ch]` decodes the paletted PNGs (zlib, optional at build
      time: `jg_png_supported()` is false and the loader says so when the build
      has none), and `jg_scene_attach_assets` seams **every** type-1 sprite --
      objects, kind-2 parts, the tag-0x06 backdrop, the pixel hit tests -- plus
      `jg_scene_palette` through the open formats. `jg_dump_frame --assets DIR`
      and `JUNGLE_ASSETS=DIR` in the player select it.
      **Verification is exact, not a floor:** 1,861/1,861 JUNGHIPP..JUNGMAIN
      sprites decode to the same bytes as the container path, and
      `engine/tests/assets_gate.py` exports all 13 containers, renders each at
      ticks 0 and 22 both ways and requires **26/26 byte-identical frames**
      (ctest `assets_gate`, ~23 s; skips without JUNGLE_DATA/zlib).
      Two loader rules were found the hard way and are pinned in the test: the
      export keeps the container's **DIB row order** (flip on load, or every
      sprite draws upside down) and the delivered PNG row is `width`, not
      `stride` (pad on load).
      **Audio rides the same set (2026-12-07, later):** `jg_assets_sound` turns
      a manifest sound entry into the mixer source directly -- the WAV is
      already PCM, so the voice is the *uncoded* path over a lazily cached
      buffer, while the uid, the high flag byte (gate override) and the
      authored priority come from the manifest, which is exactly what
      `jg_audio_source` derives from the 28-byte header on the container side.
      `jg_dump_audio <scene.BIN> [--assets DIR] --out DIR` dumps PCM + fields
      for every type-7 resource, and the same gate requires the bytes to match:
      **628/628 shipped sounds identical**, plus the frames (26/26).
      **The script/object split landed (2026-12-07, later):**
      `tools/pack7l.py build` writes a 7L *script pack* -- every index entry kept
      (the index space must not change), dir-type payloads re-concatenated into
      slot 5, slots 3/4/6 copied, media records emptied to `{type,0,0}`. Media
      identity then comes from the manifest (`jg_assets_find_uid`, which the
      scene consults before the container's header), so a scene runs off two
      project-built files: the pack + the asset export. `engine/tests/pack_gate.py`
      packs all 13 containers and requires **26/26 byte-identical frames and
      identical scene statistics** (script calls, faults, no-ops, objects,
      painted pixels; ~19 s, ctest `pack_gate`). Not converted: the bytecode
      itself -- the VM still interprets the shipped command streams; an IR would
      replace the pack's slot 5, which is why the pack is the seam.
- [x] [B1] **Menu hover and click — CLOSED 2026-12-07.** Both fire, and the
      port reproduces both; the only thing it cannot show is the transition
      they lead to (split out as `B3` below). Ground truth
      (`findings/oracle.md`, "B1: the menu's pointer"; `input_path_p3.md` §6.2):
      - Hover: the sign flashes orange (937 px in (441,99)-(525,160)) and
        **loops** -- 0.33 s orange, 0.33 s blue, ~0.66 s period -- while the
        pointer stays. That is res105 (kind 1 `[0,1]` @333 ms followed by kind 6
        `{0,0,back 0}`, a jump back to the block start). The engine does the
        same; `test_behaviour_kind6_loop` pins it. Measured with
        `tools/oracle_mouse.py probe X Y --box L,T,R,B`.
      - Click: **one** left press-release on the sign starts the Slingshooter
        (~4.8 s to the jungle scene). The engine posts the same event and runs
        the same chain, res575 -> res576 -> res11 -> res63 -> res552 -> res551
        (`jg_dump_frame --click 483,131:5`, pinned by `test_click_activate`).
      - Two measurement traps, both now in the findings: a capture taken later
        than ~0.2 s misses a transient (the first "the original never
        highlights"), and a click sent right after a 200-event relative-move
        replay is coalesced by the guest's slow input pump, so it looks like
        nothing happened (the second "a click does nothing", and the
        "two clicks" reading). Move, drain ~10 s, then click.
      Decoded on the way: `S_039`'s frame rule (`FUN_1000_6364`, ported and
      tested), the hover chain (`res62` registers `res64`; `res64` runs the
      hovered object's own script with the enter flag), `FUN_1008_2b04`'s
      payload[0] rule, and the tag-0x04 region rects being world coordinates
      (shifted at registration through `jg_runtime_ops.view_origin`; the
      viewport must be set before `jg_scene_run_main`).
- [x] [B3] **Scene switch — CLOSED 2026-12-07.** The menu hands over to a
      minigame container end to end. `findings/scene_switch.md`:
      - Trigger: the step machine's last step calls `res32(index)`; `res32`
        stores the 1-based index in `v139B` and runs a tag-0x4E link block whose
        entries name the scenes (`jungburp, jungbugd, junghipp, jungpinb,
        jungshot`). Verified on the device: SLINGSHOOTER reaches `res32(5)` and
        the original shows the Slingshooter; BUG DROP reaches `res32(2)` and
        shows Bug Drop.
      - Tag 0x4E is *also* a plain code block (JUNGHIPP has 24), so the parser
        only accepts a table whose entries validate as `*.bin` names and never
        clobbers a parsed one. `jg_scene_link_count/name`,
        `jg_scene_pending_scene`, `jg_scene_take_link`.
      - The swap: `jg_scene_follow_link` opens the requested container from the
        same directory (basename upper-cased on retry — the tables are lower
        case, the files upper), re-applies the viewport, runs its main script
        and focus, then closes the old scene; the player rebuilds its palette
        LUT afterwards. `jg_dump_frame ... --follow` and the player both use it.
      - Verification: Bug Drop is **byte-identical** to a direct `JUNGBUGD.BIN`
        open (same statistics); Slingshooter lands on the oracle's scene at
        69.6 % (direct open 70.6 %); `test_scene_switch` pins it against the
        corpus.
      - Not reconciled: the exit animation's length (the engine switches at
        2.0-2.5 s, the device showed the new scene 4.8 s after the click; the
        device's input pump alone was 8.8 s late once, so this may be a
        measurement artifact, otherwise it is the `v0024` step chain).
- [ ] [L7] Per-minigame fidelity, starting with Bug Drop.
      **First device measurement (2026-12-07, `findings/bugdrop_intro.md`):**
      the menu click reaches the Bug Drop intro (device switches 4.8 s after the
      click, reproduced three times; a click sent before the pump drains is
      coalesced). The port paints the **RULES/KEYBOARD card's final state at
      tick 0** and then never changes -- frames at ticks 0..600 are
      byte-identical and script calls stop at 85 -- while the device unrolls the
      card over several seconds. Scores: **64.9 %** against the +1 s pre-roll
      capture, **73.6 %** against the fully-unrolled card.
      Two concrete gaps:
      (a) the card's **text and buttons are missing** in the port (blank paper).
      The empty boxes in the object table are a red herring: object 1 renders
      when drawn alone (`--only 1` -> (558,4)-(573,26), a score digit, its
      type-10 frame resolving to sprite 975), so the text simply is not part of
      any object the port creates -- find who creates it (the original's card
      text is one large sprite block);
      (b) **nothing animates**: objects 18/19 carry behaviour blocks (495/496)
      and frame 28, but no tick, timer or script advances after ~0.5 s.
      Next: trace the behaviour tick (`JG_TRACE_BEH=1`) and the empty-box
      objects' banks, then re-capture the device to phase-match.
      **Landed 2026-12-07 (tag 0x4E is a switch).** The port was silently
      skipping every tag-0x4E record that is not a scene table; they are
      switch blocks with executable case bodies (322 shipped, 13 of them the
      scene lists). Detail: `findings/scene_switch.md` §5. BUGD's `res988`
      calls `559(2, 2777, 6)` and res559's 0x4E dispatches on that first
      argument, so the Bug Drop branch now runs. Also corrected: the text
      object's uid is **0x95A8**, not the 0x9280 the first pass named (0x9280
      is a type-10 hot-spot override uid, `0x8ACF + 1969`).
      **Second device measurement, same day** (`findings/bugdrop_intro_timeline.md`):
      the intro is ~12 s -- the card is **absent for the first 11 s**, then
      slides in from above in under half a second (device paper rows
      69..345, i.e. the card's rest position is object **y = -43**, not 0;
      script 113 parks it rolled up at y = -437 and hides it). Script **113 is
      the builder**: called directly after `run_main` it hides/rolls the card
      and creates the text object `0x95A8` (bank 2777) plus the four button
      objects (`0x8b44`..`0x8b48` = indices 117/119/120/121), through script
      95 reading `v068b = 2777`. Measured: the pre-roll frames go 64.9 % ->
      **92.3 %** (t+1 s), 91.3 % (t+4 s); forcing the rest state as well
      reproduces the fully-unrolled card at **96.4 %** (73.1 % shipped).
      The intro director is object 20 (bank `res1172`, 255 frames) with
      behaviour `res1174`: kind-2 part lists at 83 ms per record, i.e. an
      atlas animation -- and it **runs now** (the tag-0x4E fix created the
      objects it needs; frames were byte-identical before). So the remaining
      gap is only the card's roll/reveal: object 0 y = -437 hidden -> -43 at
      ~11 s, with the text/buttons hidden until then.
      **The whole pre-roll gap is the card, and nothing in the content can
      move it (2026-12-08, `findings/object_visibility.md`).** Hiding object 0
      takes the port's pre-roll frames from 59.0 % / 58.6 % (device t00 / t04)
      to **93.0 % / 92.6 %**; creating every object hidden gives
      **93.9 % / 93.6 %**. The card paints 108,564 of 307,200 pixels on its
      own, i.e. it *is* the 11-second difference. A structured walk of every
      type-9/14 record in JUNGBUGD finds the handle variable `v0688` only in
      script 93 and the literal uid `0x8B3C` in no record operand, so no
      shipped record hides or moves it (the `0x8B3C`s in `res1049`/`res1174`
      are frame uids, `0x8ACF + 109`). The decompiled creation path
      (`1008:5e9a` -> `S_009` `1000:15b0` -> zeroed `LOCALALLOC`) leaves the
      draw gate `obj+0x4E` at 0, and `FUN_1000_36a2` paints nothing while it
      is 0 -- but "created hidden" is *not* the answer either: `JUNGOPTIONS`
      `res69` guards its item bindings on builtin 68 (that same byte), so the
      content expects a fresh object to report non-zero (the rule costs 7
      script calls per page in `test_scene`). Both rules were tried and
      reverted; `ctest` 20/20 on the committed tree. Also corrected: type-15
      `+0x0C` is the object's **group id** (`obj+0x38`), not an initial
      sprite, and `S_009` cannot fail on a bogus handle -- the real creation
      failure is the frame-array build (`1008:5fdc` -> `S_003` ->
      `1000:1278`).
      **F1 probe run (2026-12-08): script 113 is the card's reveal builder.**
      Pressing F1 at t+8 s of the pre-roll on the live oracle makes the full
      RULES/KEYBOARD card -- paper, banner, key tables, buttons -- appear
      within 0.45 s and then stay byte-identical (frames kept in
      `$ORACLE_DIR/refs/JUNGBUGD_f1_before.png` / `_f1_card.png`). So the
      pre-roll truly has *no* card, and the port's own run of 113 (which
      lands at `y=-437, hid=1`) is where it diverges: **fix the port's
      113 -> 95 -> 114 chain to end at the rest state**, testable by diffing
      `JUNGBUGD_f1_card.png`. Note the F1 card sits ~16 px lower than the
      intro's own 11 s reveal (paper 85..355 vs 69..345 in
      `JUNGBUGD_intro_t11b.raw.bin`), so it is the help path, not proof of
      the intro's placement. Still unidentified: what schedules the intro's
      11 s reveal (`bugdrop_intro_timeline.md` §9).
      **The 113 chain decoded (2026-12-08, `bugdrop_intro_timeline.md` §10).**
      `jg_dump_frame --script 113` plus `JG_TRACE_BUILTINS=1` gives the page's
      whole builtin sequence: `108(0,1)` hides every *live* object, `109(1)`
      pauses, then `101(109)` **creates the card**, then four `91(109, ...)`
      calls append behaviour records -- types 1, 16, **9** (linear move to
      (0,-43) in 32 steps) and 21 (the script-96 callback). So on the device
      the card is created *after* the hide-all and is never hidden, while the
      port's card already exists (script 93 at load), gets hidden, and
      `101(109)` is a no-op on an existing handle. Two engine gaps fell out:
      (a) `109` must not stop object animation -- `DS:0x5A5E` is read only by
      the two script-timer tables, **fixed 2026-12-08** and pinned by
      `test_pause_does_not_stop_objects`; (b) builtin 90/91 must *append* a
      behaviour record instead of overwriting the single `o->behavior` field
      (see the P2 item), and behaviour type 9 must interpolate, otherwise only
      the last record (the type-21 callback) survives and the paper stays at
      y = -437.

- [x] **Expression VM array stride — fixed 2026-12-04.** `0x06`/`0x03` now
      step one uid word (`+idx` global, `-idx` local, `+idx` for a handle
      base); `test_expr::test_array` pins all three. Shipped pairs still
      cancel, so corpus counts and the oracle are unchanged, as predicted —
      the difference shows where a buffer is handed to a builtin (JUNGHIPP
      res0463 -> builtin 90). `findings/script_frames.md` §1 updated.
- [ ] [note] **Former array-stride note (superseded).** `0x06 idx.addr` computes `base_byte + 2*idx` on a *byte*
      address, so the element stride is **one uid word**, and the local
      region's descending direction flips the sign: `uid + idx` for a global
      base, `uid - idx` for a local one. `expr.c` uses `a + b*2` in both cases.
      It is currently unobservable -- every shipped writer and reader goes
      through the same token pair, so the two errors cancel, and no shipped
      site indexes a window that overlaps a live variable -- but it will
      corrupt JUNGHIPP's entity arrays (`res0463` fills `&v072e`..`&v072e+3`
      and hands the buffer to builtin 90) once anything else touches those
      uids. Do it as its own change: `test_expr` pins the current `*2`
      behaviour and must be rewritten with the fix. Decode:
      `findings/script_frames.md` §1 "Corollary: the array stride".

### Loose analysis ends (low priority; nothing depends on them)
- [x] **Tag 0x4E is a switch, not only a scene table (2026-12-07).** All 322
      shipped 0x4E records share one shape: `{0x4E, 0, u16 tbl, u16 size,
      u16 count}` + a guard RPN + case bodies, with `count` 6-byte 0x71
      `{match, distance}` entries at `record+tbl` (which may lie past `size`)
      and the default branch at `+size`. 13 are the scene-link name tables;
      the other 309 are executable dispatches the port used to skip. Ported in
      `runtime.c`, three unit tests (both table placements), pins moved in
      `test_scene` (PINB 4->73 objects, HIPP 18->34, OPTS 6->17, ...).
      `findings/scene_switch.md` §5, PROJECT.md tag table.
- [x] **Type-1 sprite header field B = the row stride, `width` rounded up to
      a multiple of 4** (closed 2026-12-07: 11,506/11,506 sprites, 0
      exceptions; 233 of the 317 distinct `(width, stride)` pairs are padded,
      e.g. 93->96, 57->60). It is an alignment artefact of the original's
      DWORD row writers; the index list is authoritative. `PROJECT.md` sprite
      section.
- [ ] [L5] Media types 2/4/8 have no converter and no round-trip test.
- [x] **The type-13 behaviour layer decoded (2026-12-04)** —
      `findings/behaviour_records.md`. The `DS:0x0BCE` size table is
      initialised by `FUN_1000_4554` (matches `TYPE13_SIZES`); kind 6 is a
      loop record and **kind 0x14 is a length-prefixed wrapper whose payload
      is a command stream** (run by the host callback `FUN_1008_c59e` →
      `c724`); builtin 90/91 *appends* to a behaviour block (`5d06`) while tag
      0x05 replaces (`S_039`); tag 0x18's field order is word1 = new type-15,
      word2 = object (`FUN_1008_e7a6` → `e0ca`/`a312`).
- [x] **Kind-21 question answered:** the constructor stores every parameter
      as a uid (`value - 0x7531`) and `FUN_1008_c63e` resolves it back, so
      **slot 0 receives the step id value**, not a handle. The engine's model
      is numerically right; the engine now also executes kind-0x14 payloads
      and ticks pose records alongside a kind-21 binding.
- [x] **Tag 0x22 + type-9 script tables (2026-12-04).** Type-9 resources are
      tables of command records (`FUN_1008_c502` counts, `FUN_1008_d056` runs
      entry n); tag 0x22 (`FUN_1008_9f30`) runs one entry from a counter
      variable and increments it. Implemented + `test_table22_step`. It fires
      at load in JUNGMAIN (4), JUNGHIPP (2) and JUNGPRTY (builds 14 objects);
      oracle 94.81 -> **94.97 %** / 95.27 -> **95.42 %**, floors raised.
      `findings/behaviour_records.md` §10.
- [x] **A finished kind-1 window advances (2026-12-04).** `FUN_1000_35cc`
      checks the count *before* the deadline and returns "advance" when it is
      zero, so a window hands over to the record behind it -- and shipped
      behaviours put their `556(next step)` call in a tag-0x14 wrapper right
      there. The engine tested the deadline first and stalled on the window
      forever, which is why the whole menu step chain never progressed. Fixed;
      with it the object walks 603 -> ... -> 607 -> the res1004 + behaviour
      1005 rebind by tick 400. JUNGMAIN scripts 40 -> 42; oracle 94.97 % at
      tick 0, 95.15 % at tick 22.
- [x] **Kind 1 window enter semantics (2026-12-04).** `FUN_1000_6364` sets the
      window + direction and keeps a current frame inside it;
      `FUN_1000_63ee` (via the redraw helper 36a2) steps one frame per
      interval and wraps to `first`. Implemented + `test_frame_window_advance`.
      This closes the long-standing "who advances the frame" question.
      `FUN_1000_6364` keeps a current frame that already lies inside the new
      window and clamps to `first` otherwise, and `FUN_1000_63ee` steps one
      frame per interval in the window's direction, wrapping to `first` —
      both ported and pinned (`test_frame_window_step`). Verified against the
      reference: binding res599 to object 0x8D12 lands on frame 113 at box
      (446,326)-(487,369) — the warthog pose — and the cluster disappears
      (95.8 % at tick 2, **96.7 %** at tick 8). The earlier suite
      disagreement was the *test's* type-10 resolver (it compared the
      referenced sprite uid instead of the resource's own uid, and read the
      hot spot from the wrong offsets); fixed with the step. Also: the live
      oracle shows Pumbaa **walking**, so the reference is one phase of a
      cycle.
- [x] **Kind-2 cadence fixed (2026-12-04).** `FUN_1000_0d3c` tests the
      deadline before the "evaluated" flag; the port had it the other way, so
      a composite record advanced every frame instead of every interval.
      JUNGMAIN's waterfall (res72, 30 records x 83 ms) ran 2.6x too fast.
      Verified against a 7 s ZMBV capture: the original's waterfall period is
      176 frames at 70 Hz = 2.514 s = 83.8 ms/record; the engine now steps one
      record per interval (2.88 s at a 16 ms tick, 2.57 s at 14 ms). Oracle
      pixels are phase-limited and unchanged within noise. See
      `findings/behaviour_records.md` §13.
- [ ] [B2] **The warthog's phase — re-analysed 2026-12-07, the premise was
      wrong.** `v0022` is **never written**: it lives at `DS:0x1562`
      (0x151E + 2·0x22; the old 0x1540 was one-byte arithmetic), no shipped
      script stores it (byte scan of every type-14/9 record: 0 hits), and the
      only intended writer — `RtLibInit` via `GetProcAddress` — is absent from
      all four shipped DLLs, so the call is skipped and the slot stays BSS
      zero. res578 therefore always takes its `0` case (call res1000), which
      creates res1049 **and** res1004 and makes tag 0x20's gate pass. The
      reference's `(446,326)-(487,369)` is exactly **res579 frame 113 =
      res693** at anchor (0,0) — no anchor path is missing; the engine is on
      the wrong *object and bank* and consumes res599's window in one tick
      instead of 3 × 125 ms. Full evidence, the fix list (tag-0x18 word order
      is source@+2/target@+4 and the engine knowingly inverts it; e0ca state
      transfer; tag 0x20 must always be on; the 10 s idle timer chain that
      makes the reference pose exist at all; window cadence) and what the
      floors can certify: `findings/warthog_phase.md`. Nothing in this item is
      measurable without the live capture.
      **Landed 2026-12-07 (fix-list item 4, first half):** tag 0x13's word is
      a script *uid* (`index + 0x8ACF`) — all 83 shipped timer records say so,
      and the scene fed it to the script caller as an index, so every timer in
      every scene was a silent no-op. It is now resolved like the event drain's
      handler words, which fires JUNGMAIN's 10 s idle timer and starts the
      chain (`res12 -> res14 -> res11 -> res63 -> res60 -> res133`, `v0011`
      0 -> 1, 5 new calls, 0 faults). Every pinned frame (ticks 0/22/100/700)
      is byte-identical, so the recorded oracle numbers stand; JUNGHIPP's
      corpus pin moved 135 -> 150 calls and 2 -> 0 no-ops (those "no-ops" were
      its two timer words). Still open: nothing re-arms res12 and res559 does
      not re-enter res60, so `v0011` never reaches 5 and the step that creates
      res1447 never runs. See `findings/behaviour_records.md` §14.
      **Nailed down 2026-12-07 (census):** the executor is `FUN_1008_ddd6` /
      poll `FUN_1008_df36` (the note's `0xDDB6` is the neighbouring table-B
      remover), and both re-arm in place keyed by the slot word. JUNGMAIN ships
      exactly **two** tag-0x13 records, both one-shot: res12 slot 0 -> res14 on
      `v0008` (10 s), res142 slot 1 -> res143 on `v13fe` (builtin 46's random
      5-15 s click timer). res60 has **no** other reference of any form (uid,
      literal index, store or `556 60`), and its only entry is res14's
      `v0009 callscript`, with `v0009 = 60` written by res13 from res55's
      `13(60, 10000)`. res12's only re-entry points are the focus script res16
      (`FUN_1008_edbc`, focus *gain* only), res382 and res1088 — so the shipped
      data advances `v0011` one step per focus change, and the reference's
      warthog is a later state than the load-time one. A fix that makes the
      counter advance "by itself" would model something the records do not say.
      The live trace that could settle how the original gets there is still
      **not available**, but for a narrower reason than first recorded: with the
      game running, single `GET /memory/<flat>/<len>` reads work fine (the
      engine log's earlier claim was caused by `POST /memory/search` over
      megabytes, which does wedge the thread), but the segment form is plain
      real-mode (`607:0x1540` == linear 15152) and `cpu/state` gives selector
      numbers only, with `"debugger": false` -- so Win16 selector-addressed
      state, which is what `DS:0x151E` is, cannot be reached from outside.
      See `findings/oracle.md`, "How to inspect the guest while the game runs"
      (corrected 2026-12-07).
      (The old note follows, kept for the numbers.) A fresh-boot
      capture burst (12 frames, 300 ms apart) matches the engine best at
      96.51 %, but the warthog is still the largest cluster (2,126 px) and the
      trace shows why: the engine reaches behaviour 599 (res579 frame 112, box
      (418,360)-(445,386)) for one tick at t=174, then rebinds to
      res1004+1005 (`v0024 == 1005`); the reference shows a ~77x78 warthog at
      **(160,382)-(236,459)** — the `res709`-ish 603 window at a *different
      anchor* (engine: (115,216)-(184,319)). So the walk **path** (which kind
      moves `0x8D12`, with what step/timing) is wrong, not the phase.
- [ ] [note] **The warthog's binding (former note).** With the kind-1 step
      landed the engine follows the shipped chain on its own (581 -> 603 ->
      605 -> 607 -> 609 -> the res1004 + behaviour 1005 rebind at tick 180),
      i.e. it reaches the *designed idle end state*. The live capture instead
      shows the warthog on the **res579** bank (behaviour 596/599, frames
      105..117, walking) — a different `v0024` phase. Question: which phase the
      shipped idle holds and what sets `v0024` to it (res534's 588/591/594/
      597/600 dispatch vs res543's 1005/583). `pose_match` pins the target;
      forcing res599 on 0x8D12 gives 96.7 % at tick 8.
- [ ] [note] **Former warthog note (kept for the numbers).** `pose_match` pins it:
      res1447 (bank) kind-2 `{5,6}` = sprites 696 + 693 at
      (439,326)-(487,369); forcing that binding closes the 1056-px cluster
      (test_reference_warthog, and §11 for the frame stepping it needs). The
      shipped driver is decoded end to end:
      res55 arms a 10 s timer for **res60** -> tag 0x22 over **res61** (v0011)
      -> res544 -> tag 0x22 over **res545** (v0027) -> res546 creates res1447
      and calls 551(1450) -> res559 case 596 re-points it at res579 +
      behaviour 1450. Remaining: make the timer chain fire (res13/res55, the
      10 s idle timer) and res559's case 596 evaluate with v0024 == 1450.
- [ ] [note] **`v0022` (deprioritised).** `res578`
      dispatches on it: 1403..1406 create the real warthog object `res1447`
      (bank `res579`, behaviour `res1448`/`1450`) and tag-0x19 it; 0 runs
      `res1000` (creates res1004's object) so tag 0x20 passes and `res1002`
      drives the other branch. The engine boots at 0. Because nothing in the
      shipped streams writes `v0022`, it is host-set: find the JUNGLE writer
      (`DS:0x151E + 0x44`, uid 0x22) and model the phase, then re-check the
      tag-0x18 order and re-enable tag 0x20 (`jg_runtime_enable_tag20`).
      Payoff: the reference's warthog — `res579` frames 113/116 (sprites
      693/696 at (446,326)-(487,369)) — is currently absent.
- [ ] [L5] `S_017` (2964) real role; how clip helper `0x2f1e` flags reach the RLE
      loop; the unresolved allocator call inside `0x3d5e`.
- [ ] [L5] Which resource type (if any) carries MIDI (JUNGA01 has `midiOut*`).
- [ ] [L5] Phase 1 leftover: name the ordinal-only S_/A_/U_ export surface from
      relocation/call-site data.

### Conventions
- Run the suite with `JUNGLE_DATA=/path/to/originals`; corpus tests self-skip
  (77) otherwise, so a green CI run alone does **not** prove corpus parity.
- Re-run `tools/roundtrip7l.py` after touching any converter (sprite leg is
  fast, audio leg ~37 min).
- New findings rows -> `python3 3_review.py --export-findings findings/`.
- Keep copyrighted binaries/assets out of the repo; the player only ever
  reads user-supplied originals.
