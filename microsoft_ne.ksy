meta:
  id: microsoft_ne
  title: Microsoft NE (New Executable) format
  application: Microsoft Windows
  file-extension:
    - exe
    - dll
    - drv
    - fon
  xref:
    justsolve: NE_EXE
    pronom: x-fmt/410
    wikidata: Q1882110
  tags:
    - dos
    - executable
    - windows
  license: CC0-1.0
  ks-version: 0.9
  encoding: ASCII
  endian: le
doc: |
  Windows NE (New Executable) is the 16-bit segmented executable format
  used by Windows 1.x through 3.x and by OS/2 1.x. It carries a full DOS
  executable as a stub, so every NE file starts with a DOS header whose
  `e_lfanew` field (at offset 0x3C) points to the NE header.

  On-disk layout:

  * DOS stub (a real DOS program, usually printing a "requires Microsoft
    Windows" message)
  * NE header, 64 bytes at `dos_stub.ofs_ne_header`
  * segment table
  * resource table
  * resident-names table
  * module-reference table
  * imported-names table
  * entry table
  * non-resident-names table (at an *absolute* file offset)
  * segment data, followed by each segment's relocation table

  Every table offset in the NE header is relative to the start of the NE
  header, *except* `ofs_nonresident_names_table`, which is relative to the
  start of the file. Segment data is addressed by logical-sector index,
  where the sector size is `1 << file_align_shift`.
doc-ref:
  - https://wiki.osdev.org/NE
  - https://www.fileformat.info/format/exe/corion-ne.htm
  - http://www.delorie.com/djgpp/doc/exe/
seq:
  - id: dos_stub
    type: dos_stub
instances:
  ne_header:
    pos: dos_stub.ofs_ne_header
    type: ne_header
    doc: |
      The NE header, located at the file position recorded in the DOS
      stub's `e_lfanew` field.
  segment_table:
    pos: dos_stub.ofs_ne_header + ne_header.ofs_segment_table
    type: segment_entry
    repeat: expr
    repeat-expr: ne_header.num_segments
    doc: Array of segment descriptors, one per segment. Each is 8 bytes.
  resource_table:
    pos: dos_stub.ofs_ne_header + ne_header.ofs_resource_table
    type: resource_table
    if: ne_header.ofs_resource_table != ne_header.ofs_resident_names_table
    doc: |
      Resource table. Compilers signal an empty table with
      `ofs_resource_table == ofs_resident_names_table`; this equality test
      is what Windows uses, so it is reproduced here.
  resident_names_table:
    pos: dos_stub.ofs_ne_header + ne_header.ofs_resident_names_table
    type: counted_string_table
    doc: |
      Resident-names table: the names kept in memory while the module is
      loaded, starting with the module name itself. Terminated by a
      zero-length string.
  module_reference_table:
    pos: dos_stub.ofs_ne_header + ne_header.ofs_module_ref_table
    type: module_reference
    repeat: expr
    repeat-expr: ne_header.num_module_refs
    doc: |
      One entry per imported module (DLL). Each holds a byte offset into
      the imported-names table, from which the module name is resolved.
  imported_names_table_offset:
    value: dos_stub.ofs_ne_header + ne_header.ofs_imported_names_table
    doc: |
      File offset of the imported-names table, for consumers that want the
      raw byte range. Use `module_reference_table[i].name` to read the
      individual module names.
  nonresident_names_table:
    pos: ne_header.ofs_nonresident_names_table
    type: counted_string_table
    doc: |
      Non-resident-names table: the names that need not stay in memory,
      starting with the module description string. Unlike every other
      table, its offset is absolute from the start of the file.
  entry_table:
    pos: dos_stub.ofs_ne_header + ne_header.ofs_entry_table
    size: ne_header.len_entry_table
    type: entry_table
    if: ne_header.len_entry_table != 0
    doc: |
      Entry table: the entry points of the module, grouped into
      variable-length bundles. Absent (rather than empty) when
      `len_entry_table` is 0.
enums:
  target_os:
    0: unknown
    1: os2
    2: windows
    3: european_dos_4
    4: windows_386
    5: boss
  reloc_source_type:
    0: lobyte
    2: segment
    3: far_addr
    5: offset
types:
  dos_stub:
    doc: |
      DOS header ("MZ") of the stub program that precedes the NE image.

      Only `ofs_ne_header` is needed to reach the NE header. The remaining
      DOS fields describe the stub alone — in particular `num_pages` and
      `last_page_extra_bytes` are commonly far smaller than the actual
      file, so they must not be used to bound the NE image. They are left
      unparsed for that reason; see the `dos_mz` format for their layout.
    seq:
      - id: magic
        size: 2
        type: str
        valid:
          any-of:
            - '"MZ"'
            - '"ZM"'
        doc: Must be "MZ" ("ZM" appears in a few packed executables).
      - id: rest
        size: 0x3a
        doc: |
          Remaining DOS header fields. Note that `e_lfanew` at offset 0x3C
          is not part of the original DOS 2.0 header; it was added for the
          "new executable" formats.
      - id: ofs_ne_header
        type: u4
        doc: |
          File offset of the NE header. Known as `e_lfanew`; PE and LE
          executables store their own header offset in the same field.
  ne_header:
    doc: |
      The 64-byte NE header. All table offsets are relative to the start
      of this header, except `ofs_nonresident_names_table`, which is an
      absolute file offset.
    seq:
      - id: magic
        size: 2
        type: str
        valid: '"NE"'
        doc: Signature, must be "NE".
      - id: linker_version_major
        type: u1
        doc: Major version of the linker that produced the file.
      - id: linker_version_minor
        type: u1
        doc: Minor version of the linker.
      - id: ofs_entry_table
        type: u2
        doc: Offset of the entry table, relative to this header.
      - id: len_entry_table
        type: u2
        doc: Length of the entry table in bytes.
      - id: file_load_crc
        type: u4
        doc: |
          32-bit CRC of the file. Rarely filled in; many linkers write 0.
      - id: program_flags
        type: u1
        doc: |
          Bitmapped program flags:

          * bits 0-1: DGROUP type (0 = none, 1 = single, 2 = multiple,
            3 = null)
          * bit 2: global initialization
          * bit 3: protected mode only
          * bit 4: 8086 instructions present
          * bit 5: 80286 instructions present
          * bit 6: 80386 instructions present
          * bit 7: 80x87 (FPU) instructions present
      - id: app_flags
        type: u1
        doc: |
          Bitmapped application flags:

          * bits 0-2: application type (1 = full screen, not using the
            Windows API; 2 = compatible with the Windows/PM API; 3 = uses
            the Windows/PM API)
          * bit 3: OS/2 family application
          * bit 4: reserved
          * bit 5: errors in image
          * bit 6: non-conforming program
          * bit 7: dynamic-link library or driver, i.e. `CS:IP` points to
            a far initialization routine and `SS:SP` is unused
      - id: auto_data_seg_index
        type: u1
        doc: |
          Segment index of the automatic data segment (DGROUP), or 0 if
          the module has none.
      - id: reserved
        type: u1
        doc: Unused byte publishing the alignment of the next field.
      - id: init_heap_size
        type: u2
        doc: Initial size of the local heap in bytes (0 if there is none).
      - id: init_stack_size
        type: u2
        doc: |
          Initial size of the stack in bytes (0 if the caller supplies the
          stack, which is the case for libraries).
      - id: entry_point
        type: segment_offset
        doc: |
          Program entry point. The segment word is a 1-based index into the
          segment table, not a real selector.
      - id: initial_stack
        type: segment_offset
        doc: |
          Initial stack pointer. The segment word is a 1-based index into
          the segment table. Both words are 0 for libraries, which use the
          stack of their caller.
      - id: num_segments
        type: u2
        doc: Number of entries in the segment table.
      - id: num_module_refs
        type: u2
        doc: Number of entries in the module-reference table.
      - id: len_nonresident_names_table
        type: u2
        doc: Size of the non-resident-names table in bytes.
      - id: ofs_segment_table
        type: u2
        doc: Offset of the segment table, relative to this header.
      - id: ofs_resource_table
        type: u2
        doc: Offset of the resource table, relative to this header.
      - id: ofs_resident_names_table
        type: u2
        doc: Offset of the resident-names table, relative to this header.
      - id: ofs_module_ref_table
        type: u2
        doc: Offset of the module-reference table, relative to this header.
      - id: ofs_imported_names_table
        type: u2
        doc: |
          Offset of the imported-names table, relative to this header.

          The table holds counted strings, but it is neither reliably
          terminated by a zero-length string nor walkable from its start:
          linkers commonly emit an empty string at offset 0 and may leave
          gaps between names. Names must be resolved through the
          `ofs_module_ref_table` offsets instead, which is what Windows
          does.
      - id: ofs_nonresident_names_table
        type: u4
        doc: |
          ABSOLUTE file offset of the non-resident-names table. Unlike all
          other table offsets, this one is not relative to the NE header.
      - id: num_moveable_entry_points
        type: u2
        doc: |
          Number of entry points located in movable segments. Should equal
          the number of entries in the bundles of the entry table marked
          with a segment indicator of 0xff.
      - id: file_align_shift
        type: u2
        doc: |
          Logical-sector alignment shift count: the sector size is
          `1 << file_align_shift`. A stored value of 0 is treated as 9.
      - id: num_resource_table_entries
        type: u2
        doc: |
          Number of entries in the resource table. UNRELIABLE: several
          linkers write 0 here even when resources are present, so Windows
          ignores it and walks the table until a type ID of 0. This spec
          does the same and does not use this field.
      - id: target_os
        type: u1
        enum: target_os
        doc: Operating system the module targets.
      - id: os2_exe_flags
        type: u1
        doc: |
          Additional OS/2 flags:

          * bit 0: long filename support
          * bit 1: OS/2 2.x protected-mode executable
          * bit 2: OS/2 2.x proportional fonts
          * bit 3: has a gangload area
      - id: ofs_return_thunks
        type: u2
        doc: Offset to the return thunks, or start of the gangload area.
      - id: ofs_segment_ref_thunks
        type: u2
        doc: Offset to the segment-reference thunks, or size of the
          gangload area.
      - id: min_code_swap_size
        type: u2
        doc: Minimum code-swap area size in bytes.
      - id: expected_win_version_minor
        type: u1
        doc: Expected Windows version, minor part.
      - id: expected_win_version_major
        type: u1
        doc: |
          Expected Windows version, major part. Note that the minor part
          precedes the major part in the header.
    instances:
      sector_size:
        value: '1 << (file_align_shift == 0 ? 9 : file_align_shift)'
        doc: Logical sector size in bytes used to locate segment data.
  segment_offset:
    doc: |
      A packed 16:16 segment:offset pair, as stored in the NE header for
      the entry point and the initial stack.
    seq:
      - id: offset
        type: u2
      - id: segment_index
        type: u2
        doc: |
          1-based index into the segment table, not a real selector.
  segment_entry:
    doc: |
      One entry in the NE segment table, 8 bytes.

      The data of a segment with a non-zero `sector_base` starts at
      `file_offset`. If the segment has relocations, its relocation table
      follows the segment data.
    seq:
      - id: sector_base
        type: u2
        doc: |
          Logical-sector index of the first byte of the segment on disk;
          multiply by `ne_header.sector_size` to get the file offset. 0
          means the segment has no image on disk (a BSS-style segment).
      - id: len_in_file
        type: u2
        doc: |
          Length of the segment data in the file, in bytes. 0 means 64 KiB,
          the maximum size of a 16-bit segment.
      - id: flags
        type: u2
        doc: |
          Segment attribute flags:

          * bits 0-2: segment type (0 = code, 1 = data)
          * bit 3: iterated segment
          * bit 4: movable
          * bit 5: shareable / pure
          * bit 6: preloaded
          * bit 7: execute-only (code) or read-only (data)
          * bit 8: segment has relocations
          * bit 9: debug information present
          * bits 10-11: 80286 DPL
          * bit 12: discardable
          * bits 13-15: discard priority
      - id: min_alloc_size
        type: u2
        doc: |
          Minimum allocation size in bytes. 0 means 64 KiB.
    instances:
      has_file_data:
        value: sector_base != 0
        doc: True if the segment has an image in the file.
      file_offset:
        value: sector_base * _root.ne_header.sector_size
        doc: |
          File offset of the segment data. Only meaningful when
          `has_file_data` is true; it is 0 otherwise.
      file_size:
        value: 'len_in_file != 0 ? len_in_file : 0x10000'
        doc: Length of the segment data in bytes, with 0 resolved to 64 KiB.
      alloc_size:
        value: 'min_alloc_size != 0 ? min_alloc_size : 0x10000'
        doc: Minimum allocation size in bytes, with 0 resolved to 64 KiB.
      has_relocations:
        value: (flags & 0x100) != 0
        doc: True if a relocation table follows the segment data.
      num_relocations:
        pos: file_offset + file_size
        type: u2
        if: has_relocations and has_file_data
        doc: Number of entries in this segment's relocation table.
      relocations:
        pos: file_offset + file_size + 2
        type: relocation
        repeat: expr
        repeat-expr: num_relocations
        if: has_relocations and has_file_data
        doc: |
          This segment's relocation table. The number of entries is read
          from the word preceding the table.
  relocation:
    doc: |
      One entry of a segment's relocation table. These are the fixups the
      loader applies when it places the segment in memory; they are not
      the DOS relocations of the stub.

      A single entry describes a chain of fixup sites: every site except
      the last holds, at its offset within the segment, a `u2` offset of
      the next site, and 0xffff ends the chain. Entries flagged as
      additive have exactly one site. Resolving chains therefore requires
      following pointers inside the segment data, which this spec does not
      do; it describes the table itself.
    seq:
      - id: source_type
        type: u1
        enum: reloc_source_type
        doc: Width and kind of the value stored at each fixup site.
      - id: flags
        type: u1
        doc: |
          Target flags:

          * bits 0-1: target type (0 = internal reference, 1 = imported
            ordinal, 2 = imported name, 3 = operating-system fixup)
          * bit 2: additive fixup, i.e. the chain has a single site and the
            stored value is added rather than replaced
          * bits 3-7: reserved
      - id: offset
        type: u2
        doc: |
          Offset within the segment of the first fixup site. Also the head
          of the chain, unless the additive flag is set.
      - id: target
        type: u2
        doc: |
          Target of the fixup, interpreted according to the target type:

          * internal reference: 1-based index of the target segment, or
            0xff if the target segment is movable, in which case
            `target_offset` holds an entry-table index
          * imported ordinal or name: 1-based index into the
            module-reference table
          * operating-system fixup: fixup-specific
      - id: target_offset
        type: u2
        doc: |
          Second half of the target, interpreted according to the target
          type:

          * internal reference: offset within the target segment, or an
            entry-table index when `target` is 0xff
          * imported ordinal: ordinal of the export in the target module
          * imported name: byte offset into the imported-names table of the
            counted name of the export
          * operating-system fixup: fixup-specific
  resource_table:
    doc: |
      The resource table lists the resources of the module, grouped by
      type. It starts with a 2-byte alignment shift count, followed by
      type blocks, and is terminated by a type ID of 0.

      Resource names and type names, where present, are counted strings
      stored after the table itself, still inside the region that ends at
      `ne_header.ofs_resident_names_table`.
    seq:
      - id: align_shift
        type: u2
        doc: |
          Alignment shift count for resource data: file offsets and lengths
          are stored as `value << align_shift`.
      - id: type_blocks
        type: resource_type_block
        repeat: until
        repeat-until: _.type_id == 0
        doc: Type blocks, terminated by an entry whose type ID is 0.
  resource_type_block:
    doc: |
      A group of resources sharing the same type. A type ID of 0 marks the
      end of the resource table.
    seq:
      - id: type_id
        type: u2
        doc: |
          Resource type. If bit 15 is set, bits 0-14 are a predefined
          integer type (1 = cursor, 2 = bitmap, 3 = icon, 4 = menu,
          5 = dialog, 6 = string, 9 = accelerator, 10 = raw data,
          12 = cursor group, 14 = icon group, 16 = version info, ...). If
          bit 15 is clear, the value is an offset from the start of the
          resource table to a counted type name. 0 terminates the table.
      - id: num_resources
        type: u2
        if: type_id != 0
        doc: Number of resources of this type.
      - id: reserved
        type: u4
        if: type_id != 0
        doc: Reserved, must be 0.
      - id: resources
        type: resource_entry
        repeat: expr
        repeat-expr: 'type_id != 0 ? num_resources : 0'
        doc: The resources of this type.
    instances:
      name:
        pos: _root.dos_stub.ofs_ne_header + _root.ne_header.ofs_resource_table + type_id
        type: counted_name
        if: (type_id & 0x8000) == 0
        doc: |
          Type name, resolved from `type_id`. Only present when bit 15 of
          `type_id` is clear; numeric types have no stored name.
  resource_entry:
    doc: One individual resource, 12 bytes.
    seq:
      - id: data_offset_shifted
        type: u2
        doc: |
          File offset of the resource data, right-shifted by
          `resource_table.align_shift`.
      - id: data_length_shifted
        type: u2
        doc: |
          Length of the resource data in bytes, right-shifted by
          `resource_table.align_shift`.
      - id: flags
        type: u2
        doc: |
          Resource flags:

          * bit 4: movable
          * bit 5: shareable / pure
          * bit 6: preloaded, rather than loaded on demand
      - id: resource_id
        type: u2
        doc: |
          Resource ID. If bit 15 is set, bits 0-14 are an integer ID. If
          bit 15 is clear, the value is an offset from the start of the
          resource table to a counted resource name.
      - id: reserved
        size: 4
        doc: |
          Reserved, must be 0. In memory this word is a handle filled in by
          the loader.
    instances:
      name:
        pos: _root.dos_stub.ofs_ne_header + _root.ne_header.ofs_resource_table + resource_id
        type: counted_name
        if: (resource_id & 0x8000) == 0
        doc: |
          Resource name, resolved from `resource_id`. Only present when bit
          15 of `resource_id` is clear.
  counted_string_table:
    doc: |
      A sequence of length-prefixed (Pascal-style) strings. A string whose
      length byte is 0 terminates the table.

      In the resident-names and non-resident-names tables every string is
      followed by a 2-byte ordinal. The imported-names table uses the same
      string encoding but has no ordinals, and is not terminated; it is
      reached through `module_reference_table` instead.
    seq:
      - id: entries
        type: counted_string_entry
        repeat: until
        repeat-until: _.length == 0
  counted_string_entry:
    doc: One counted string followed by its export ordinal.
    seq:
      - id: length
        type: u1
        doc: |
          Length of the string in bytes. 0 terminates the table and is not
          followed by any further fields.
      - id: value
        size: length
        type: str
        if: length != 0
        doc: The string data, not null-terminated.
      - id: ordinal
        type: u2
        if: length != 0
        doc: |
          Export ordinal associated with this name. The first entry of a
          table is the module name or module description and uses ordinal 0.
  counted_name:
    doc: |
      A counted string with no trailing ordinal, as stored in the
      imported-names table and in the resource-table name strings. Unlike
      `counted_string_entry` it is never a terminator, so `value` is always
      present.
    seq:
      - id: length
        type: u1
        doc: Length of the string in bytes.
      - id: value
        size: length
        type: str
        doc: The string data, not null-terminated.
  module_reference:
    doc: |
      One entry of the module-reference table: a byte offset into the
      imported-names table.

      Names are resolved from these offsets rather than by walking the
      imported-names table, because that table may open with an empty
      string and may contain unused gaps.
    seq:
      - id: name_offset
        type: u2
        doc: Byte offset from the start of the imported-names table.
    instances:
      name:
        pos: _root.dos_stub.ofs_ne_header + _root.ne_header.ofs_imported_names_table + name_offset
        type: counted_name
        doc: The name of the imported module.
  entry_table:
    doc: |
      The entry table is a sequence of bundles. Each bundle starts with a
      count byte and a segment indicator byte, followed by the entry
      records. The format of the records depends on the segment indicator:

      * 0x00: unused entries, no records follow
      * 0xff: entries of movable segments, 6 bytes each
      * other: entries of the fixed segment with that 1-based index,
        3 bytes each

      A bundle with a count of 0 terminates the table. Some linkers emit
      that terminating byte twice, so the last byte of the table may be
      unused.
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
        doc: Number of entries in the bundle. 0 terminates the table.
      - id: segment_indicator
        type: u1
        if: num_entries != 0
        doc: |
          Segment the entries belong to: 0x00 for unused entries, 0xff for
          movable segments, or a 1-based segment table index.
      - id: entries
        type:
          switch-on: segment_indicator
          cases:
            0xff: movable_entry
            _: fixed_entry
        repeat: expr
        repeat-expr: num_entries
        if: num_entries != 0 and segment_indicator != 0
        doc: The entries of this bundle.
  fixed_entry:
    doc: Entry point in a fixed (non-movable) segment, 3 bytes.
    seq:
      - id: flags
        type: u1
        doc: |
          Entry flags:

          * bit 0: exported
          * bit 1: uses the shared (global) data segment
      - id: offset
        type: u2
        doc: Offset of the entry point within the segment.
  movable_entry:
    doc: Entry point in a movable segment, 6 bytes.
    seq:
      - id: flags
        type: u1
        doc: |
          Entry flags:

          * bit 0: exported
          * bit 1: uses the shared (global) data segment
      - id: int3f
        size: 2
        doc: The thunk instruction `int 3fh`, i.e. bytes 0xcd 0x3f.
      - id: segment_index
        type: u1
        doc: 1-based index into the segment table.
      - id: offset
        type: u2
        doc: Offset of the entry point within the segment.
