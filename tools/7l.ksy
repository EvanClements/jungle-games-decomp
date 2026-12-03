meta:
  id: seventh_level_7l
  title: 7th Level '7L' scene container (Timon & Pumbaa's Jungle Games, 1995)
  file-extension: bin
  endian: le
  license: CC0-1.0

doc: |
  Scene container used by 7th Level's Runtime Player 1.2 (Win16).
  One container per scene/minigame (JUNGMAIN.BIN, JUNGHIPP.BIN, ...).

  Layout: fixed header, then a flat resource heap starting at 0x110,
  then metadata sections (index, names, directory, palette) near EOF,
  located via nine {offset,size} slots at header offset 0xBE.

  Caveat: index entries are storage chunks, not object boundaries —
  logical objects (e.g. sprites) may start mid-chunk and span several
  consecutive chunks. To decode a sprite, reassemble the byte stream
  from its header onward across chunks, then parse with `sprite`
  (see seq of that type below). Verified against all 12 shipped
  containers; fields marked TBD are not yet understood.

seq:
  - id: magic
    contents: "7L"
  - id: version
    type: u2
    doc: 0x011E in all shipped files
  - id: unk04
    type: u4
    doc: 2 in all shipped files

instances:
  unk54:
    pos: 0x54
    type: u4
    doc: 2 in all shipped files
  directory_size_copy:
    pos: 0x60
    type: u4
    doc: duplicates slots[5].size
  slots:
    pos: 0xbe
    type: slot
    repeat: expr
    repeat-expr: 9
    doc: |
      [0] resource index, [1]-[2] unused, [3] small table (TBD, absent in
      some files), [4] name table, [5] directory/command stream (scene
      script, tagged records - FRAMING SOLVED, see below), [6] palette,
      [7]-[8] unused.

      Directory/command stream framing (recovered from the engine's own
      record-size routine, JUNGLE.EXE file offset 0xD478; sizes are total
      bytes including the u16 tag):
        tag 0x01: (byte[5] + 3) * 2       tag 0x4C: u16 total length at +2
        tag 0x4D: u16 total length at +4  tag 0x4E: u16 total length at +6
        fixed  2: 0D 2C 2D 45
        fixed  4: 00 02 03 09 0A 0B 0E 15 1D 1F 23 25 35 40 43 51 5D 60 6A
        fixed  6: 14 19 1A 1B 1C 20 2F 41 42 44 47 48 49 54 57 5E
        fixed  8: 05 0F 1E 24 27 28 29 2E 34 39 3A 3F 55
        fixed 10: 07 22 2A 30 3B 3C 46 50 53 58
        fixed 12: 0C 13 18 31 36 37 4B 61
        fixed 14: 06 11 5C          fixed 16: 3D 52 56 77
        fixed 18: 04 12 16 17 21    fixed 20: 32
        fixed 22: 3E                fixed 24: 10
        fixed 28: 08                fixed 32: 38
      All other tags size 0 in the engine (compound records consumed by
      higher-level code, e.g. 0x59/0x4A/0x4F with trailing 0x8000-flagged
      UID arrays). The stream is partitioned into per-UID sub-streams via
      8-byte descriptors {far ptr, u16 len}; a full declarative spec is
      therefore not attempted here - use parse7l.py walk_directory().
  resource_index:
    pos: slots[0].offset
    size: slots[0].len
    type: resource_index
  name_table:
    pos: slots[4].offset
    size: slots[4].len
    type: name_table
    if: slots[4].len > 0
  palette:
    pos: slots[6].offset
    size: slots[6].len
    type: palette
    if: slots[6].len > 0

types:
  slot:
    seq:
      - id: offset
        type: u4
      - id: len
        type: u4

  resource_index:
    seq:
      - id: entries
        type: index_entry
        repeat: eos

  index_entry:
    seq:
      - id: type
        type: u2
        doc: |
          1 = sprite/image chunks (RLE, see `sprite`), 7 = large blob
          (likely audio), 14 = misc structs (first resource is a scene
          descriptor), 9/10/13/15 = small-alphabet streams (TBD),
          4/11/16 seen only in minigame containers
      - id: offset
        type: u4
        doc: relative to heap base 0x110
      - id: len
        type: u4
    instances:
      body:
        io: _root._io
        pos: 0x110 + offset
        size: len

  name_table:
    seq:
      - id: names
        type: strz
        encoding: ASCII
        repeat: eos
    doc: WIN.INI profile keys, printf formats, key names

  palette:
    seq:
      - id: colors
        type: rgb0
        repeat: eos
    doc: |
      Typically 236 entries - 256 minus the 20 reserved Windows system
      colors. Pixel index 0 doubles as sprite transparency.

  rgb0:
    seq:
      - id: r
        type: u1
      - id: g
        type: u1
      - id: b
        type: u1
      - id: zero
        type: u1

  sprite:
    doc: |
      Apply to a reassembled stream beginning at a sprite header. Every
      type-1 chunk starts with one, at offset 0, in all 13 containers
      (11,506 of them).

      `flags` selects the codec rather than marking compression -- both
      forms are compressed. Bit 15 set is the row-RLE form described
      below; clear is a scatter list of LZW records (see scatter_list),
      used by the 800x600 / 640x480 backgrounds. RESEXPANDBITMAP's driver
      (JUNGR01 fcn.00000c78) branches on it with `test byte [bx+9], 0x80`.

      In the RLE form num_offsets is also the row count: entry[0] is the start of the
row-data area and the last row has no entry (it ends at its own 0x00). The table is stored
      in REVERSE row order: read backwards, offsets[num_offsets-1]
      equals the table size (2*num_offsets) = start of row 0's data
      relative to table start, and each earlier entry is the cumulative
      end offset of successive rows.

      Row RLE grammar (each row decodes to exactly `width` pixels).
      Verified against the original decoder in JUNGR01.DLL @ 0xBC0:
        0x00        end of row (a second consecutive 0x00 = end of sprite)
        0x01..0x7f  run: c copies of the following byte
        0x80..0xfe  literal run of (0xff - c) bytes
        0xff NN     literal run of NN bytes
      Transparency is encoded as runs of pixel 0.
    seq:
      - id: header_size
        type: u2
        valid: 0x14
      - id: width
        type: u2
      - id: dest_stride
        type: u2
        doc: |
          Destination row stride for the expanded bitmap. The original
          decoder (JUNGR01.DLL, fn at file offset 0xBC0, reached via
          RESEXPANDBITMAP) advances the output pointer by
          (dest_stride - width) at each end-of-row.
      - id: num_offsets
        type: u2
        doc: |
          RLE form: offset-table entry count, so the row count is this
          minus 1. Scatter form: the row count itself, and there is no
          offset table.
      - id: flags
        type: u2
        doc: |
          bit 15 selects the codec: set = row RLE (JUNGR01 0xBC0), clear
          = scatter list of LZW records (JUNGR01 0x2B1C). After the RLE
          decoder expands an object in memory the engine clears the bit
          on that copy (decompress-once cache), which is why the two
          states also read as "compressed / already expanded" at runtime.
      - id: hot_x
        type: s2
      - id: hot_y
        type: s2
      - id: uid
        type: u2
        doc: global resource UID, ascending across the container
      - id: zero
        type: u4
      - id: row_offsets
        type: u2
        repeat: expr
        repeat-expr: num_offsets
        if: flags == 0x8000
      - id: row_data
        size-eos: true
        doc: |
          RLE form: rows sliced via reversed cumulative offsets, RLE per
          row. Scatter form: a scatter_list decoding to dest_stride *
          num_offsets bytes of plain 8-bit pixels.

  scatter_list:
    doc: |
      Chain of descriptor-prefixed chunks, walked by JUNGR01 seg1 file
      offset 0x2B1C. Tag = word & 0xE000, length = word & 0x1FFF:
        0x0000  plain bytes (COPYHUGEBYTES, JUNGU01 ordinal 2)
        0x2000  byte-run codec at 0x3044
        0x4000  LZW, type 0x10 -> outside the 9..12 clamp, so width 11
        0x6000  LZW, type 0x0B -> width 11   (the only tag shipped type-1 uses)
        0x8000  LZW, type 0x0C -> width 12
        0xE000  terminator, ends the list
      An LZW chunk's body is one length-prefixed sub-record, {u2 n}{n
      bytes} with n == length - 2, holding fixed-width MSB-first LZW:
      dictionary starts at 256, freezes at the (1<<width)-1 EOI code,
      classic KwKwK case. Not expressible as Kaitai; see
      tools/scatter7l.py.
    seq:
      - id: chunks
        type: scatter_chunk
        repeat: until
        repeat-until: (_.descriptor & 0xE000) == 0xE000

  scatter_chunk:
    seq:
      - id: descriptor
        type: u2
      - id: body
        size: descriptor & 0x1FFF
        if: (descriptor & 0xE000) != 0xE000
