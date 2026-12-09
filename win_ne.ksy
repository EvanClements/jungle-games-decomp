meta:
  id: win_ne
  title: Windows NE (New Executable) 16-bit executable
  file-extension:
    - exe
    - dll
    - drv
    - fon
  xref:
    justsolve: NE_EXE
    wikidata: Q1882110
  tags:
    - dos
    - windows
  license: CC0-1.0
  ks-version: 0.9
  encoding: ASCII
  endian: le
doc: |
  Windows NE (New Executable) is the 16-bit executable format used by
  Windows 1.x through 3.x (and OS/2 1.x). Every NE file begins with a
  standard DOS MZ stub whose e_lfanew field (at offset 0x3C) points to
  the NE header. The NE header describes segments, resources, imports,
  exports, and entry points.

  Layout of a NE file on disk:
    [DOS MZ stub (prints "This program requires Microsoft Windows")]
    [NE header  – 64 bytes, at offset mz.ofs_ne_header]
    [Segment table]
    [Resource table]
    [Resident-names table]
    [Module-reference table]
    [Imported-names table]
    [Entry table]
    [Non-resident-names table  – offset is absolute from start of file]
    [Segment data]

  All table offsets inside the NE header are relative to the start of
  the NE header itself, except ofs_nonresident_names_table which is an
  absolute file offset.

doc-ref:
  - https://wiki.osdev.org/NE
  - https://www.fileformat.info/format/exe/corion-ne.htm
  - http://www.delorie.com/djgpp/doc/exe/

seq:
  # The file always begins with the DOS MZ stub.
  - id: mz_stub
    type: mz_header
    doc: |
      Standard DOS MZ header. The field mz_stub.ofs_ne_header (e_lfanew,
      at byte offset 0x3C inside the MZ header) holds the absolute file
      offset of the NE header.

instances:
  ne_header:
    pos: mz_stub.ofs_ne_header
    type: ne_header
    doc: |
      The NE header, located at the absolute file position recorded in
      mz_stub.ofs_ne_header.

  # ---------------------------------------------------------------------------
  # Tables – all positions are (mz_stub.ofs_ne_header + table_offset)
  # ---------------------------------------------------------------------------
  segment_table:
    pos: mz_stub.ofs_ne_header + ne_header.ofs_segment_table
    type: segment_entry
    repeat: expr
    repeat-expr: ne_header.num_segments
    doc: Array of segment descriptors. Each entry is 8 bytes.

  resource_table:
    pos: mz_stub.ofs_ne_header + ne_header.ofs_resource_table
    type: resource_table
    if: ne_header.ofs_resource_table != ne_header.ofs_resident_names_table
    doc: |
      Resource table. Present only when ofs_resource_table !=
      ofs_resident_names_table (a common way compilers signal an empty
      resource table).

  resident_names_table:
    pos: mz_stub.ofs_ne_header + ne_header.ofs_resident_names_table
    type: counted_string_table
    doc: |
      Resident-names table. A sequence of length-prefixed strings kept
      in memory while the module is loaded. Index 0 is the module name.
      Terminated by a zero-length string.

  module_reference_table:
    pos: mz_stub.ofs_ne_header + ne_header.ofs_module_ref_table
    type: module_reference
    repeat: expr
    repeat-expr: ne_header.num_module_refs
    doc: |
      One entry per imported module (DLL). Each holds a byte offset into
      the imported-names table, from which the module name is resolved.

  # NOTE: there is deliberately no parsed `imported_names_table` instance.
  # The imported-names table is NOT a well-formed counted-string sequence:
  # real linkers emit an empty string at offset 0 (so a sequential walk
  # stops immediately) and names may be shared or separated by gaps. Names
  # are resolved through module_reference_table offsets instead, which is
  # what Windows itself does.
  imported_names_table_offset:
    value: mz_stub.ofs_ne_header + ne_header.ofs_imported_names_table
    doc: |
      Absolute file offset of the imported-names table, for consumers that
      want the raw byte range. Follow module_reference_table[i].name to
      read individual module names.

  nonresident_names_table:
    pos: ne_header.ofs_nonresident_names_table
    type: counted_string_table
    doc: |
      Non-resident-names table. Unlike every other table, the offset is
      absolute from the start of the file. Index 0 is the module
      description string. Contains exported names that need not remain
      resident in memory.

  entry_table:
    pos: mz_stub.ofs_ne_header + ne_header.ofs_entry_table
    size: ne_header.len_entry_table
    type: entry_table
    if: ne_header.len_entry_table != 0
    doc: |
      Entry table, composed of variable-length bundles. Absent (not null)
      when len_entry_table is 0.

# =============================================================================
types:
# =============================================================================

  # ---------------------------------------------------------------------------
  # DOS MZ stub header
  # ---------------------------------------------------------------------------
  mz_header:
    doc: |
      The leading DOS header of the stub program. Parsed in full for
      information, but note that in an NE file these DOS fields describe
      only the stub: num_pages / last_page_extra_bytes do NOT delimit the
      real image (the shipped JUNGLE.EXE claims 4 pages / 1763 bytes while
      the file is 116480 bytes long and its NE header sits at 0x400).

      The field at offset 0x3C (e_lfanew) is the 32-bit file offset of the
      extended (NE/PE/LE) header. Field naming mostly follows the upstream
      Kaitai `dos_mz` format, except for header_size_paras (called
      `header_size` there) and the reserved-split around oem_id.
    seq:
      - id: magic
        size: 2
        type: str
        valid:
          any-of:
            - '"MZ"'
            - '"ZM"'
        doc: Must be "MZ" (or "ZM" for some packers).
      - id: last_page_extra_bytes
        type: u2
        doc: Number of bytes in the last 512-byte page (0 means full page).
      - id: num_pages
        type: u2
        doc: Total number of 512-byte pages in the file.
      - id: num_relocations
        type: u2
      - id: header_size_paras
        type: u2
        doc: Header size in 16-byte paragraphs.
      - id: min_allocation
        type: u2
      - id: max_allocation
        type: u2
      - id: initial_ss
        type: u2
      - id: initial_sp
        type: u2
      - id: checksum
        type: u2
      - id: initial_ip
        type: u2
      - id: initial_cs
        type: u2
      - id: ofs_relocations
        type: u2
      - id: overlay_id
        type: u2
      - id: reserved1
        size: 8
        doc: Reserved – 4 words.
      - id: oem_id
        type: u2
      - id: oem_info
        type: u2
      - id: reserved2
        size: 20
        doc: Reserved – 10 words.
      - id: ofs_ne_header
        type: u4
        doc: |
          Absolute file offset of the NE (or PE/LE) header. Known as
          e_lfanew in Microsoft headers.

  # ---------------------------------------------------------------------------
  # NE header (64 bytes, at file position mz_stub.ofs_ne_header)
  # ---------------------------------------------------------------------------
  ne_header:
    doc: |
      The 64-byte NE header. All internal table offsets are relative to
      the start of this header, except ofs_nonresident_names_table which
      is absolute from the beginning of the file.
    seq:
      - id: magic
        size: 2
        type: str
        valid: '"NE"'
        doc: Signature – must be "NE".

      - id: linker_version_major
        type: u1
        doc: Major version of the linker that produced this file.
      - id: linker_version_minor
        type: u1
        doc: Minor version of the linker.

      - id: ofs_entry_table
        type: u2
        doc: Offset of the entry table, relative to the start of the NE header.
      - id: len_entry_table
        type: u2
        doc: Length of the entry table in bytes.

      - id: file_load_crc
        type: u4
        doc: |
          32-bit CRC of the entire file. Borland TPW leaves this as 0.

      - id: program_flags
        type: u1
        doc: |
          Bitmapped program flags:
            bits 0-1  DGroup type  (0=none, 1=single, 2=multiple, 3=null)
            bit  2    Global initialization
            bit  3    Protected-mode only
            bit  4    8086 instructions present
            bit  5    80286 instructions present
            bit  6    80386 instructions present
            bit  7    80x87 (FPU) instructions present

      - id: app_flags
        type: u1
        doc: |
          Bitmapped application flags:
            bits 0-2  Application type
                        1 = full-screen (not Windows-API-aware)
                        2 = compatible with Windows/PM API
                        3 = uses Windows/PM API
            bit  3    OS/2 family application
            bit  4    reserved
            bit  5    Errors in image/executable
            bit  6    Non-conforming program
            bit  7    DLL or driver (CS:IP → FAR init routine; SS:SP invalid)

      - id: auto_data_seg_index
        type: u1
        doc: Index of the automatic data segment (DGROUP), or 0 if none.

      # NB: offset 0x000F is padding – the OSDev wiki shows AutoDataSegIndex
      # as u8 at 000Eh and the next field starting at 0010h, leaving one
      # unused byte. We skip it here.
      - id: reserved_pad
        type: u1
        doc: Unused padding byte between auto_data_seg_index and init_heap_size.

      - id: init_heap_size
        type: u2
        doc: Initial size of the local heap in bytes (0 if no local heap).
      - id: init_stack_size
        type: u2
        doc: Initial stack size in bytes (0 if SS:SP is set by the caller).

      - id: entry_point_cs_ip
        type: segment_offset
        doc: |
          Program entry point. The high word (cs) is an index into the
          segment table (1-based); the low word (ip) is the offset.
      - id: initial_stack_ss_sp
        type: segment_offset
        doc: |
          Initial stack pointer. ss is a segment-table index; sp is the
          offset. Both words are 0 for DLLs (which share the caller's stack).

      - id: num_segments
        type: u2
        doc: Number of entries in the segment table.
      - id: num_module_refs
        type: u2
        doc: Number of entries in the module-reference table (imported DLLs).
      - id: len_nonresident_names_table
        type: u2
        doc: Size of the non-resident-names table in bytes.

      - id: ofs_segment_table
        type: u2
        doc: Offset of the segment table, relative to the NE header.
      - id: ofs_resource_table
        type: u2
        doc: Offset of the resource table, relative to the NE header.
      - id: ofs_resident_names_table
        type: u2
        doc: Offset of the resident-names table, relative to the NE header.
      - id: ofs_module_ref_table
        type: u2
        doc: Offset of the module-reference table, relative to the NE header.
      - id: ofs_imported_names_table
        type: u2
        doc: |
          Offset of the imported-names table, relative to the NE header.
          It holds a series of counted strings, but it is NOT reliably
          terminated by a zero-length string nor walkable sequentially:
          linkers commonly emit an empty string at offset 0 and may leave
          gaps between names. Resolve names through the
          ofs_module_ref_table offsets instead.

      - id: ofs_nonresident_names_table
        type: u4
        doc: |
          ABSOLUTE file offset (from byte 0 of the file) of the
          non-resident-names table. Unlike all other NE table offsets,
          this is not relative to the NE header.

      - id: num_moveable_entry_points
        type: u2
        doc: Count of moveable entry points in the entry table.
      - id: file_align_shift
        type: u2
        doc: |
          Logical-sector alignment shift count. The sector size is
          (1 << file_align_shift). 0 is treated as 9 (→ 512-byte sectors).
      - id: num_resource_table_entries
        type: u2
        doc: |
          Number of entries in the resource table. UNRELIABLE: linkers often
          write 0 here even when resources are present (the shipped
          JUNGLE.EXE stores 0 and still has 29 resources). Windows ignores
          this field and walks the table until a type_id of 0, which is
          what this spec does too.

      - id: target_os
        type: u1
        enum: target_os_enum
        doc: |
          Target operating system:
            0 = unknown
            1 = OS/2
            2 = Windows (Win16)
            3 = European MS-DOS 4.x
            4 = Windows 386 (Win32s)
            5 = BOSS (Borland Operating System Services)

      - id: os2_exe_flags
        type: u1
        doc: |
          Additional OS/2 flags (bitmapped):
            bit 0  OS/2 long filename support
            bit 1  OS/2 2.x protected-mode executable
            bit 2  OS/2 2.x proportional fonts
            bit 3  Executable has gangload area

      - id: ofs_return_thunks
        type: u2
        doc: Offset to return thunks, or start of gangload area.
      - id: ofs_segment_ref_thunks
        type: u2
        doc: Offset to segment-reference thunks, or size of gangload area.
      - id: min_code_swap_size
        type: u2
        doc: Minimum code-swap area size in bytes.

      - id: expected_win_version_minor
        type: u1
        doc: Expected Windows version – minor part (e.g. 10 for Windows 3.1).
      - id: expected_win_version_major
        type: u1
        doc: Expected Windows version – major part (e.g. 3 for Windows 3.x).

    instances:
      # Convenience: sector size derived from file_align_shift
      sector_size:
        value: '1 << (file_align_shift == 0 ? 9 : file_align_shift)'
        doc: Logical sector size in bytes used to locate segment data on disk.

  # ---------------------------------------------------------------------------
  # Helper: segment_offset (CS:IP or SS:SP packed into a dword)
  # ---------------------------------------------------------------------------
  segment_offset:
    doc: |
      A packed 16:16 segment:offset pair as stored in the NE header for
      the entry point (CS:IP) and initial stack (SS:SP). The segment word
      is a 1-based index into the segment table, not a real selector.
    seq:
      - id: offset
        type: u2
      - id: segment_index
        type: u2

  # ---------------------------------------------------------------------------
  # Segment table entry (8 bytes each)
  # ---------------------------------------------------------------------------
  segment_entry:
    doc: |
      One entry in the NE segment table. The on-disk position of the
      segment data is: sector_base * ne_header.sector_size.
    seq:
      - id: sector_base
        type: u2
        doc: |
          Logical-sector index of the first byte of the segment on disk.
          Multiply by ne_header.sector_size to get the file offset.
          0 means the segment has no data in the file (BSS-style).
      - id: len_in_file
        type: u2
        doc: |
          Length of the segment data in the file (bytes). 0 means 64 KiB
          (the maximum for a 16-bit segment).
      - id: flags
        type: u2
        doc: |
          Segment attribute flags (bitmapped):
            bits 0-2  Segment type
                        0 = code
                        1 = data
            bit  3    Iterated segment
            bit  4    Moveable
            bit  5    Shareable / pure
            bit  6    Preloaded
            bit  7    Execute-only (code) / Read-only (data)
            bit  8    Segment has relocations
            bit  9    Debug information present
            bits 10-11 80286 DPL bits
            bit  12   Discardable
            bits 13-15 Discard priority
      - id: min_alloc_size
        type: u2
        doc: |
          Minimum allocation size (bytes). 0 means 64 KiB.

    instances:
      has_file_data:
        value: sector_base != 0
        doc: |
          True when the segment has an image in the file. sector_base == 0
          marks a BSS-style segment with no on-disk data.
      file_offset:
        value: sector_base * _root.ne_header.sector_size
        doc: |
          Absolute file offset of the segment data. Only meaningful when
          has_file_data is true (it is 0 otherwise).
      file_size:
        value: 'len_in_file != 0 ? len_in_file : 0x10000'
        doc: |
          Segment data length in bytes. A stored 0 means 64 KiB, the
          maximum size of a 16-bit segment.
      alloc_size:
        value: 'min_alloc_size != 0 ? min_alloc_size : 0x10000'
        doc: Minimum allocation size in bytes. A stored 0 means 64 KiB.

  # ---------------------------------------------------------------------------
  # Resource table
  # ---------------------------------------------------------------------------
  resource_table:
    doc: |
      The resource table lists all Win16 resources grouped by type.
      The table begins with a 2-byte alignment shift count, followed by
      zero or more type blocks, terminated by a type_id of 0.
    seq:
      - id: align_shift
        type: u2
        doc: |
          Resource data alignment shift count. Resource file offsets are
          stored as (value << align_shift).
      - id: type_blocks
        type: resource_type_block
        repeat: until
        repeat-until: _.type_id == 0
        doc: Type blocks until a terminating entry with type_id == 0.

  resource_type_block:
    doc: |
      A group of resources sharing the same type. type_id == 0 marks
      the end of the resource table.
    seq:
      - id: type_id
        type: u2
        doc: |
          Type identifier. If bit 15 is set, bits 0-14 are a predefined
          resource-type integer (RT_CURSOR=1, RT_BITMAP=2, RT_ICON=3,
          RT_MENU=4, RT_DIALOG=5, RT_STRING=6, RT_ACCELERATOR=9,
          RT_RCDATA=10, RT_GROUP_CURSOR=12, RT_GROUP_ICON=14, etc.).
          If bit 15 is clear, the value is a byte offset from the start
          of the resource table to a length-prefixed type-name string.
          type_id == 0 terminates the resource table.
      - id: num_resources
        type: u2
        if: type_id != 0
        doc: Number of resources of this type.
      - id: reserved
        type: u4
        if: type_id != 0
        doc: Reserved (must be 0).
      - id: resources
        type: resource_entry
        repeat: expr
        repeat-expr: 'type_id != 0 ? num_resources : 0'
        doc: Array of resource entries for this type.

    instances:
      name:
        pos: _root.mz_stub.ofs_ne_header + _root.ne_header.ofs_resource_table + type_id
        type: counted_name
        if: (type_id & 0x8000) == 0
        doc: |
          Type name string, resolved from type_id when bit 15 is clear.
          Absent for predefined numeric resource types.

  resource_entry:
    doc: One individual resource (12 bytes).
    seq:
      - id: data_offset_shifted
        type: u2
        doc: |
          Resource data file offset, right-shifted by
          resource_table.align_shift. Actual byte offset =
          data_offset_shifted << resource_table.align_shift.
      - id: data_length_shifted
        type: u2
        doc: |
          Resource data length (bytes), also shifted. Actual length =
          data_length_shifted << resource_table.align_shift.
      - id: flags
        type: u2
        doc: |
          Resource flags (bitmapped):
            bit  4  Moveable
            bit  5  Pure / shareable
            bit  6  Preloaded (else loaded on demand)
      - id: resource_id
        type: u2
        doc: |
          Resource name/ID. If bit 15 is set, bits 0-14 are the integer
          resource ID. Otherwise, the value is a byte offset into the
          resource table to a length-prefixed name string.
      - id: reserved
        size: 4
        doc: Reserved (2 words, must be 0).

    instances:
      name:
        pos: _root.mz_stub.ofs_ne_header + _root.ne_header.ofs_resource_table + resource_id
        type: counted_name
        if: (resource_id & 0x8000) == 0
        doc: |
          Name of this resource, resolved from resource_id. Only generated
          when bit 15 of resource_id is clear; otherwise the resource has
          an integer ID and this instance is absent.

  # ---------------------------------------------------------------------------
  # Counted-string tables (resident-names, non-resident-names)
  # ---------------------------------------------------------------------------
  counted_string_table:
    doc: |
      A sequence of length-prefixed (Pascal-style) strings. A string
      whose length byte is 0 acts as the end-of-table sentinel.
      In the resident- and non-resident-names tables each string is
      followed by a 2-byte ordinal.
    seq:
      - id: entries
        type: counted_string_entry
        repeat: until
        repeat-until: _.length == 0

  counted_string_entry:
    doc: One counted string, optionally followed by an ordinal.
    seq:
      - id: length
        type: u1
        doc: |
          Length of the string in bytes. 0 = end-of-table sentinel;
          no further fields follow when length == 0.
      - id: value
        type: str
        size: length
        if: length != 0
        doc: The string data (not null-terminated).
      - id: ordinal
        type: u2
        if: length != 0
        doc: |
          Export ordinal associated with this name. Present in the
          resident-names and non-resident-names tables. The first entry
          (module description string) uses ordinal 0.

  counted_name:
    doc: |
      A length-prefixed (Pascal-style) string with no trailing ordinal, as
      stored in the imported-names table and in the resource-table name
      strings (resource type names and resource names). Unlike
      counted_string_entry this is never a terminator, so `value` is always
      generated (an empty string when length is 0).
    seq:
      - id: length
        type: u1
        doc: Length of the string in bytes.
      - id: value
        type: str
        size: length
        doc: The string data (not null-terminated).

  module_reference:
    doc: |
      A module-reference table entry: a byte offset into the imported-names
      table. Names are resolved from these offsets rather than by walking
      the imported-names table, because that table may start with an empty
      string and may contain unused gaps.
    seq:
      - id: name_offset
        type: u2
        doc: Byte offset from the start of the imported-names table.
    instances:
      name:
        pos: _root.mz_stub.ofs_ne_header + _root.ne_header.ofs_imported_names_table + name_offset
        type: counted_name
        doc: The imported module (DLL) name at name_offset.

  # ---------------------------------------------------------------------------
  # Entry table (variable-length bundles)
  # ---------------------------------------------------------------------------
  entry_table:
    doc: |
      The entry table is composed of variable-length bundles. Each
      bundle starts with a count byte (number of entries) and a segment
      indicator byte, followed by count entry records whose format
      depends on the segment indicator:
        0x00  unused entries (no records follow)
        0xFF  moveable-segment entries (6 bytes each)
        other  fixed-segment entries (3 bytes each, segment = indicator)
    seq:
      - id: bundles
        type: entry_bundle
        repeat: until
        repeat-until: _.num_entries == 0

  entry_bundle:
    doc: One bundle of entry-table records.
    seq:
      - id: num_entries
        type: u1
        doc: |
          Number of entries in this bundle. 0 terminates the entry table.
      - id: segment_indicator
        type: u1
        if: num_entries != 0
        doc: |
          0x00  unused entries (skip; no records)
          0xFF  moveable-segment entries
          other  fixed-segment number (1-based segment index)
      - id: entries
        type:
          switch-on: segment_indicator
          cases:
            0xff: moveable_entry
            _: fixed_entry
        repeat: expr
        repeat-expr: '(num_entries != 0 and segment_indicator != 0) ? num_entries : 0'
        if: num_entries != 0 and segment_indicator != 0

  fixed_entry:
    doc: Entry point in a fixed (non-moveable) segment (3 bytes).
    seq:
      - id: flags
        type: u1
        doc: |
          Entry flags:
            bit 0  Exported
            bit 1  Uses shared (global) data segment
      - id: offset
        type: u2
        doc: Offset within the segment to the entry point.

  moveable_entry:
    doc: Entry point in a moveable segment (6 bytes).
    seq:
      - id: flags
        type: u1
        doc: |
          Entry flags:
            bit 0  Exported
            bit 1  Uses shared (global) data segment
      - id: int3f_signature
        size: 2
        doc: Always 0x3F 0xCD (INT 3Fh thunk instruction).
      - id: segment_index
        type: u1
        doc: 1-based index into the segment table.
      - id: offset
        type: u2
        doc: Offset within the segment to the entry point.

# =============================================================================
enums:
# =============================================================================

  target_os_enum:
    0: unknown
    1: os2
    2: windows
    3: european_dos_4
    4: windows_386
    5: boss
