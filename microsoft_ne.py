# This is a generated file! Please edit source .ksy file and use kaitai-struct-compiler to rebuild
# type: ignore

import kaitaistruct
from kaitaistruct import KaitaiStruct, KaitaiStream, BytesIO
from enum import IntEnum


if getattr(kaitaistruct, 'API_VERSION', (0, 9)) < (0, 11):
    raise Exception("Incompatible Kaitai Struct Python API: 0.11 or later is required, but you have %s" % (kaitaistruct.__version__))

class MicrosoftNe(KaitaiStruct):
    """Windows NE (New Executable) is the 16-bit segmented executable format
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
    
    .. seealso::
       Source - https://wiki.osdev.org/NE
    
    
    .. seealso::
       Source - https://www.fileformat.info/format/exe/corion-ne.htm
    
    
    .. seealso::
       Source - http://www.delorie.com/djgpp/doc/exe/
    """

    class RelocSourceType(IntEnum):
        lobyte = 0
        segment = 2
        far_addr = 3
        offset = 5

    class TargetOs(IntEnum):
        unknown = 0
        os2 = 1
        windows = 2
        european_dos_4 = 3
        windows_386 = 4
        boss = 5
    def __init__(self, _io, _parent=None, _root=None):
        super(MicrosoftNe, self).__init__(_io)
        self._parent = _parent
        self._root = _root or self
        self._read()

    def _read(self):
        self.dos_stub = MicrosoftNe.DosStub(self._io, self, self._root)


    def _fetch_instances(self):
        pass
        self.dos_stub._fetch_instances()
        _ = self.entry_table
        if hasattr(self, '_m_entry_table'):
            pass
            self._m_entry_table._fetch_instances()

        _ = self.module_reference_table
        if hasattr(self, '_m_module_reference_table'):
            pass
            for i in range(len(self._m_module_reference_table)):
                pass
                self._m_module_reference_table[i]._fetch_instances()


        _ = self.ne_header
        if hasattr(self, '_m_ne_header'):
            pass
            self._m_ne_header._fetch_instances()

        _ = self.nonresident_names_table
        if hasattr(self, '_m_nonresident_names_table'):
            pass
            self._m_nonresident_names_table._fetch_instances()

        _ = self.resident_names_table
        if hasattr(self, '_m_resident_names_table'):
            pass
            self._m_resident_names_table._fetch_instances()

        _ = self.resource_table
        if hasattr(self, '_m_resource_table'):
            pass
            self._m_resource_table._fetch_instances()

        _ = self.segment_table
        if hasattr(self, '_m_segment_table'):
            pass
            for i in range(len(self._m_segment_table)):
                pass
                self._m_segment_table[i]._fetch_instances()



    class CountedName(KaitaiStruct):
        """A counted string with no trailing ordinal, as stored in the
        imported-names table and in the resource-table name strings. Unlike
        `counted_string_entry` it is never a terminator, so `value` is always
        present.
        """
        def __init__(self, _io, _parent=None, _root=None):
            super(MicrosoftNe.CountedName, self).__init__(_io)
            self._parent = _parent
            self._root = _root
            self._read()

        def _read(self):
            self.length = self._io.read_u1()
            self.value = (self._io.read_bytes(self.length)).decode(u"ASCII")


        def _fetch_instances(self):
            pass


    class CountedStringEntry(KaitaiStruct):
        """One counted string followed by its export ordinal."""
        def __init__(self, _io, _parent=None, _root=None):
            super(MicrosoftNe.CountedStringEntry, self).__init__(_io)
            self._parent = _parent
            self._root = _root
            self._read()

        def _read(self):
            self.length = self._io.read_u1()
            if self.length != 0:
                pass
                self.value = (self._io.read_bytes(self.length)).decode(u"ASCII")

            if self.length != 0:
                pass
                self.ordinal = self._io.read_u2le()



        def _fetch_instances(self):
            pass
            if self.length != 0:
                pass

            if self.length != 0:
                pass



    class CountedStringTable(KaitaiStruct):
        """A sequence of length-prefixed (Pascal-style) strings. A string whose
        length byte is 0 terminates the table.
        
        In the resident-names and non-resident-names tables every string is
        followed by a 2-byte ordinal. The imported-names table uses the same
        string encoding but has no ordinals, and is not terminated; it is
        reached through `module_reference_table` instead.
        """
        def __init__(self, _io, _parent=None, _root=None):
            super(MicrosoftNe.CountedStringTable, self).__init__(_io)
            self._parent = _parent
            self._root = _root
            self._read()

        def _read(self):
            self.entries = []
            i = 0
            while True:
                _ = MicrosoftNe.CountedStringEntry(self._io, self, self._root)
                self.entries.append(_)
                if _.length == 0:
                    break
                i += 1


        def _fetch_instances(self):
            pass
            for i in range(len(self.entries)):
                pass
                self.entries[i]._fetch_instances()



    class DosStub(KaitaiStruct):
        """DOS header ("MZ") of the stub program that precedes the NE image.
        
        Only `ofs_ne_header` is needed to reach the NE header. The remaining
        DOS fields describe the stub alone — in particular `num_pages` and
        `last_page_extra_bytes` are commonly far smaller than the actual
        file, so they must not be used to bound the NE image. They are left
        unparsed for that reason; see the `dos_mz` format for their layout.
        """
        def __init__(self, _io, _parent=None, _root=None):
            super(MicrosoftNe.DosStub, self).__init__(_io)
            self._parent = _parent
            self._root = _root
            self._read()

        def _read(self):
            self.magic = (self._io.read_bytes(2)).decode(u"ASCII")
            if not  ((self.magic == u"MZ") or (self.magic == u"ZM")) :
                raise kaitaistruct.ValidationNotAnyOfError(self.magic, self._io, u"/types/dos_stub/seq/0")
            self.rest = self._io.read_bytes(58)
            self.ofs_ne_header = self._io.read_u4le()


        def _fetch_instances(self):
            pass


    class EntryBundle(KaitaiStruct):
        """One bundle of entry-table records."""
        def __init__(self, _io, _parent=None, _root=None):
            super(MicrosoftNe.EntryBundle, self).__init__(_io)
            self._parent = _parent
            self._root = _root
            self._read()

        def _read(self):
            self.num_entries = self._io.read_u1()
            if self.num_entries != 0:
                pass
                self.segment_indicator = self._io.read_u1()

            if  ((self.num_entries != 0) and (self.segment_indicator != 0)) :
                pass
                self.entries = []
                for i in range(self.num_entries):
                    _on = self.segment_indicator
                    if _on == 255:
                        pass
                        self.entries.append(MicrosoftNe.MovableEntry(self._io, self, self._root))
                    else:
                        pass
                        self.entries.append(MicrosoftNe.FixedEntry(self._io, self, self._root))




        def _fetch_instances(self):
            pass
            if self.num_entries != 0:
                pass

            if  ((self.num_entries != 0) and (self.segment_indicator != 0)) :
                pass
                for i in range(len(self.entries)):
                    pass
                    _on = self.segment_indicator
                    if _on == 255:
                        pass
                        self.entries[i]._fetch_instances()
                    else:
                        pass
                        self.entries[i]._fetch_instances()




    class EntryTable(KaitaiStruct):
        """The entry table is a sequence of bundles. Each bundle starts with a
        count byte and a segment indicator byte, followed by the entry
        records. The format of the records depends on the segment indicator:
        
        * 0x00: unused entries, no records follow
        * 0xff: entries of movable segments, 6 bytes each
        * other: entries of the fixed segment with that 1-based index,
          3 bytes each
        
        A bundle with a count of 0 terminates the table. Some linkers emit
        that terminating byte twice, so the last byte of the table may be
        unused.
        """
        def __init__(self, _io, _parent=None, _root=None):
            super(MicrosoftNe.EntryTable, self).__init__(_io)
            self._parent = _parent
            self._root = _root
            self._read()

        def _read(self):
            self.bundles = []
            i = 0
            while True:
                _ = MicrosoftNe.EntryBundle(self._io, self, self._root)
                self.bundles.append(_)
                if _.num_entries == 0:
                    break
                i += 1


        def _fetch_instances(self):
            pass
            for i in range(len(self.bundles)):
                pass
                self.bundles[i]._fetch_instances()



    class FixedEntry(KaitaiStruct):
        """Entry point in a fixed (non-movable) segment, 3 bytes."""
        def __init__(self, _io, _parent=None, _root=None):
            super(MicrosoftNe.FixedEntry, self).__init__(_io)
            self._parent = _parent
            self._root = _root
            self._read()

        def _read(self):
            self.flags = self._io.read_u1()
            self.offset = self._io.read_u2le()


        def _fetch_instances(self):
            pass


    class ModuleReference(KaitaiStruct):
        """One entry of the module-reference table: a byte offset into the
        imported-names table.
        
        Names are resolved from these offsets rather than by walking the
        imported-names table, because that table may open with an empty
        string and may contain unused gaps.
        """
        def __init__(self, _io, _parent=None, _root=None):
            super(MicrosoftNe.ModuleReference, self).__init__(_io)
            self._parent = _parent
            self._root = _root
            self._read()

        def _read(self):
            self.name_offset = self._io.read_u2le()


        def _fetch_instances(self):
            pass
            _ = self.name
            if hasattr(self, '_m_name'):
                pass
                self._m_name._fetch_instances()


        @property
        def name(self):
            """The name of the imported module."""
            if hasattr(self, '_m_name'):
                return self._m_name

            _pos = self._io.pos()
            self._io.seek((self._root.dos_stub.ofs_ne_header + self._root.ne_header.ofs_imported_names_table) + self.name_offset)
            self._m_name = MicrosoftNe.CountedName(self._io, self, self._root)
            self._io.seek(_pos)
            return getattr(self, '_m_name', None)


    class MovableEntry(KaitaiStruct):
        """Entry point in a movable segment, 6 bytes."""
        def __init__(self, _io, _parent=None, _root=None):
            super(MicrosoftNe.MovableEntry, self).__init__(_io)
            self._parent = _parent
            self._root = _root
            self._read()

        def _read(self):
            self.flags = self._io.read_u1()
            self.int3f = self._io.read_bytes(2)
            self.segment_index = self._io.read_u1()
            self.offset = self._io.read_u2le()


        def _fetch_instances(self):
            pass


    class NeHeader(KaitaiStruct):
        """The 64-byte NE header. All table offsets are relative to the start
        of this header, except `ofs_nonresident_names_table`, which is an
        absolute file offset.
        """
        def __init__(self, _io, _parent=None, _root=None):
            super(MicrosoftNe.NeHeader, self).__init__(_io)
            self._parent = _parent
            self._root = _root
            self._read()

        def _read(self):
            self.magic = (self._io.read_bytes(2)).decode(u"ASCII")
            if not self.magic == u"NE":
                raise kaitaistruct.ValidationNotEqualError(u"NE", self.magic, self._io, u"/types/ne_header/seq/0")
            self.linker_version_major = self._io.read_u1()
            self.linker_version_minor = self._io.read_u1()
            self.ofs_entry_table = self._io.read_u2le()
            self.len_entry_table = self._io.read_u2le()
            self.file_load_crc = self._io.read_u4le()
            self.program_flags = self._io.read_u1()
            self.app_flags = self._io.read_u1()
            self.auto_data_seg_index = self._io.read_u1()
            self.reserved = self._io.read_u1()
            self.init_heap_size = self._io.read_u2le()
            self.init_stack_size = self._io.read_u2le()
            self.entry_point = MicrosoftNe.SegmentOffset(self._io, self, self._root)
            self.initial_stack = MicrosoftNe.SegmentOffset(self._io, self, self._root)
            self.num_segments = self._io.read_u2le()
            self.num_module_refs = self._io.read_u2le()
            self.len_nonresident_names_table = self._io.read_u2le()
            self.ofs_segment_table = self._io.read_u2le()
            self.ofs_resource_table = self._io.read_u2le()
            self.ofs_resident_names_table = self._io.read_u2le()
            self.ofs_module_ref_table = self._io.read_u2le()
            self.ofs_imported_names_table = self._io.read_u2le()
            self.ofs_nonresident_names_table = self._io.read_u4le()
            self.num_moveable_entry_points = self._io.read_u2le()
            self.file_align_shift = self._io.read_u2le()
            self.num_resource_table_entries = self._io.read_u2le()
            self.target_os = KaitaiStream.resolve_enum(MicrosoftNe.TargetOs, self._io.read_u1())
            self.os2_exe_flags = self._io.read_u1()
            self.ofs_return_thunks = self._io.read_u2le()
            self.ofs_segment_ref_thunks = self._io.read_u2le()
            self.min_code_swap_size = self._io.read_u2le()
            self.expected_win_version_minor = self._io.read_u1()
            self.expected_win_version_major = self._io.read_u1()


        def _fetch_instances(self):
            pass
            self.entry_point._fetch_instances()
            self.initial_stack._fetch_instances()

        @property
        def sector_size(self):
            """Logical sector size in bytes used to locate segment data."""
            if hasattr(self, '_m_sector_size'):
                return self._m_sector_size

            self._m_sector_size = 1 << (9 if self.file_align_shift == 0 else self.file_align_shift)
            return getattr(self, '_m_sector_size', None)


    class Relocation(KaitaiStruct):
        """One entry of a segment's relocation table. These are the fixups the
        loader applies when it places the segment in memory; they are not
        the DOS relocations of the stub.
        
        A single entry describes a chain of fixup sites: every site except
        the last holds, at its offset within the segment, a `u2` offset of
        the next site, and 0xffff ends the chain. Entries flagged as
        additive have exactly one site. Resolving chains therefore requires
        following pointers inside the segment data, which this spec does not
        do; it describes the table itself.
        """
        def __init__(self, _io, _parent=None, _root=None):
            super(MicrosoftNe.Relocation, self).__init__(_io)
            self._parent = _parent
            self._root = _root
            self._read()

        def _read(self):
            self.source_type = KaitaiStream.resolve_enum(MicrosoftNe.RelocSourceType, self._io.read_u1())
            self.flags = self._io.read_u1()
            self.offset = self._io.read_u2le()
            self.target = self._io.read_u2le()
            self.target_offset = self._io.read_u2le()


        def _fetch_instances(self):
            pass


    class ResourceEntry(KaitaiStruct):
        """One individual resource, 12 bytes."""
        def __init__(self, _io, _parent=None, _root=None):
            super(MicrosoftNe.ResourceEntry, self).__init__(_io)
            self._parent = _parent
            self._root = _root
            self._read()

        def _read(self):
            self.data_offset_shifted = self._io.read_u2le()
            self.data_length_shifted = self._io.read_u2le()
            self.flags = self._io.read_u2le()
            self.resource_id = self._io.read_u2le()
            self.reserved = self._io.read_bytes(4)


        def _fetch_instances(self):
            pass
            _ = self.name
            if hasattr(self, '_m_name'):
                pass
                self._m_name._fetch_instances()


        @property
        def name(self):
            """Resource name, resolved from `resource_id`. Only present when bit
            15 of `resource_id` is clear.
            """
            if hasattr(self, '_m_name'):
                return self._m_name

            if self.resource_id & 32768 == 0:
                pass
                _pos = self._io.pos()
                self._io.seek((self._root.dos_stub.ofs_ne_header + self._root.ne_header.ofs_resource_table) + self.resource_id)
                self._m_name = MicrosoftNe.CountedName(self._io, self, self._root)
                self._io.seek(_pos)

            return getattr(self, '_m_name', None)


    class ResourceTable(KaitaiStruct):
        """The resource table lists the resources of the module, grouped by
        type. It starts with a 2-byte alignment shift count, followed by
        type blocks, and is terminated by a type ID of 0.
        
        Resource names and type names, where present, are counted strings
        stored after the table itself, still inside the region that ends at
        `ne_header.ofs_resident_names_table`.
        """
        def __init__(self, _io, _parent=None, _root=None):
            super(MicrosoftNe.ResourceTable, self).__init__(_io)
            self._parent = _parent
            self._root = _root
            self._read()

        def _read(self):
            self.align_shift = self._io.read_u2le()
            self.type_blocks = []
            i = 0
            while True:
                _ = MicrosoftNe.ResourceTypeBlock(self._io, self, self._root)
                self.type_blocks.append(_)
                if _.type_id == 0:
                    break
                i += 1


        def _fetch_instances(self):
            pass
            for i in range(len(self.type_blocks)):
                pass
                self.type_blocks[i]._fetch_instances()



    class ResourceTypeBlock(KaitaiStruct):
        """A group of resources sharing the same type. A type ID of 0 marks the
        end of the resource table.
        """
        def __init__(self, _io, _parent=None, _root=None):
            super(MicrosoftNe.ResourceTypeBlock, self).__init__(_io)
            self._parent = _parent
            self._root = _root
            self._read()

        def _read(self):
            self.type_id = self._io.read_u2le()
            if self.type_id != 0:
                pass
                self.num_resources = self._io.read_u2le()

            if self.type_id != 0:
                pass
                self.reserved = self._io.read_u4le()

            self.resources = []
            for i in range((self.num_resources if self.type_id != 0 else 0)):
                self.resources.append(MicrosoftNe.ResourceEntry(self._io, self, self._root))



        def _fetch_instances(self):
            pass
            if self.type_id != 0:
                pass

            if self.type_id != 0:
                pass

            for i in range(len(self.resources)):
                pass
                self.resources[i]._fetch_instances()

            _ = self.name
            if hasattr(self, '_m_name'):
                pass
                self._m_name._fetch_instances()


        @property
        def name(self):
            """Type name, resolved from `type_id`. Only present when bit 15 of
            `type_id` is clear; numeric types have no stored name.
            """
            if hasattr(self, '_m_name'):
                return self._m_name

            if self.type_id & 32768 == 0:
                pass
                _pos = self._io.pos()
                self._io.seek((self._root.dos_stub.ofs_ne_header + self._root.ne_header.ofs_resource_table) + self.type_id)
                self._m_name = MicrosoftNe.CountedName(self._io, self, self._root)
                self._io.seek(_pos)

            return getattr(self, '_m_name', None)


    class SegmentEntry(KaitaiStruct):
        """One entry in the NE segment table, 8 bytes.
        
        The data of a segment with a non-zero `sector_base` starts at
        `file_offset`. If the segment has relocations, its relocation table
        follows the segment data.
        """
        def __init__(self, _io, _parent=None, _root=None):
            super(MicrosoftNe.SegmentEntry, self).__init__(_io)
            self._parent = _parent
            self._root = _root
            self._read()

        def _read(self):
            self.sector_base = self._io.read_u2le()
            self.len_in_file = self._io.read_u2le()
            self.flags = self._io.read_u2le()
            self.min_alloc_size = self._io.read_u2le()


        def _fetch_instances(self):
            pass
            _ = self.num_relocations
            if hasattr(self, '_m_num_relocations'):
                pass

            _ = self.relocations
            if hasattr(self, '_m_relocations'):
                pass
                for i in range(len(self._m_relocations)):
                    pass
                    self._m_relocations[i]._fetch_instances()



        @property
        def alloc_size(self):
            """Minimum allocation size in bytes, with 0 resolved to 64 KiB."""
            if hasattr(self, '_m_alloc_size'):
                return self._m_alloc_size

            self._m_alloc_size = (self.min_alloc_size if self.min_alloc_size != 0 else 65536)
            return getattr(self, '_m_alloc_size', None)

        @property
        def file_offset(self):
            """File offset of the segment data. Only meaningful when
            `has_file_data` is true; it is 0 otherwise.
            """
            if hasattr(self, '_m_file_offset'):
                return self._m_file_offset

            self._m_file_offset = self.sector_base * self._root.ne_header.sector_size
            return getattr(self, '_m_file_offset', None)

        @property
        def file_size(self):
            """Length of the segment data in bytes, with 0 resolved to 64 KiB."""
            if hasattr(self, '_m_file_size'):
                return self._m_file_size

            self._m_file_size = (self.len_in_file if self.len_in_file != 0 else 65536)
            return getattr(self, '_m_file_size', None)

        @property
        def has_file_data(self):
            """True if the segment has an image in the file."""
            if hasattr(self, '_m_has_file_data'):
                return self._m_has_file_data

            self._m_has_file_data = self.sector_base != 0
            return getattr(self, '_m_has_file_data', None)

        @property
        def has_relocations(self):
            """True if a relocation table follows the segment data."""
            if hasattr(self, '_m_has_relocations'):
                return self._m_has_relocations

            self._m_has_relocations = self.flags & 256 != 0
            return getattr(self, '_m_has_relocations', None)

        @property
        def num_relocations(self):
            """Number of entries in this segment's relocation table."""
            if hasattr(self, '_m_num_relocations'):
                return self._m_num_relocations

            if  ((self.has_relocations) and (self.has_file_data)) :
                pass
                _pos = self._io.pos()
                self._io.seek(self.file_offset + self.file_size)
                self._m_num_relocations = self._io.read_u2le()
                self._io.seek(_pos)

            return getattr(self, '_m_num_relocations', None)

        @property
        def relocations(self):
            """This segment's relocation table. The number of entries is read
            from the word preceding the table.
            """
            if hasattr(self, '_m_relocations'):
                return self._m_relocations

            if  ((self.has_relocations) and (self.has_file_data)) :
                pass
                _pos = self._io.pos()
                self._io.seek((self.file_offset + self.file_size) + 2)
                self._m_relocations = []
                for i in range(self.num_relocations):
                    self._m_relocations.append(MicrosoftNe.Relocation(self._io, self, self._root))

                self._io.seek(_pos)

            return getattr(self, '_m_relocations', None)


    class SegmentOffset(KaitaiStruct):
        """A packed 16:16 segment:offset pair, as stored in the NE header for
        the entry point and the initial stack.
        """
        def __init__(self, _io, _parent=None, _root=None):
            super(MicrosoftNe.SegmentOffset, self).__init__(_io)
            self._parent = _parent
            self._root = _root
            self._read()

        def _read(self):
            self.offset = self._io.read_u2le()
            self.segment_index = self._io.read_u2le()


        def _fetch_instances(self):
            pass


    @property
    def entry_table(self):
        """Entry table: the entry points of the module, grouped into
        variable-length bundles. Absent (rather than empty) when
        `len_entry_table` is 0.
        """
        if hasattr(self, '_m_entry_table'):
            return self._m_entry_table

        if self.ne_header.len_entry_table != 0:
            pass
            _pos = self._io.pos()
            self._io.seek(self.dos_stub.ofs_ne_header + self.ne_header.ofs_entry_table)
            self._raw__m_entry_table = self._io.read_bytes(self.ne_header.len_entry_table)
            _io__raw__m_entry_table = KaitaiStream(BytesIO(self._raw__m_entry_table))
            self._m_entry_table = MicrosoftNe.EntryTable(_io__raw__m_entry_table, self, self._root)
            self._io.seek(_pos)

        return getattr(self, '_m_entry_table', None)

    @property
    def imported_names_table_offset(self):
        """File offset of the imported-names table, for consumers that want the
        raw byte range. Use `module_reference_table[i].name` to read the
        individual module names.
        """
        if hasattr(self, '_m_imported_names_table_offset'):
            return self._m_imported_names_table_offset

        self._m_imported_names_table_offset = self.dos_stub.ofs_ne_header + self.ne_header.ofs_imported_names_table
        return getattr(self, '_m_imported_names_table_offset', None)

    @property
    def module_reference_table(self):
        """One entry per imported module (DLL). Each holds a byte offset into
        the imported-names table, from which the module name is resolved.
        """
        if hasattr(self, '_m_module_reference_table'):
            return self._m_module_reference_table

        _pos = self._io.pos()
        self._io.seek(self.dos_stub.ofs_ne_header + self.ne_header.ofs_module_ref_table)
        self._m_module_reference_table = []
        for i in range(self.ne_header.num_module_refs):
            self._m_module_reference_table.append(MicrosoftNe.ModuleReference(self._io, self, self._root))

        self._io.seek(_pos)
        return getattr(self, '_m_module_reference_table', None)

    @property
    def ne_header(self):
        """The NE header, located at the file position recorded in the DOS
        stub's `e_lfanew` field.
        """
        if hasattr(self, '_m_ne_header'):
            return self._m_ne_header

        _pos = self._io.pos()
        self._io.seek(self.dos_stub.ofs_ne_header)
        self._m_ne_header = MicrosoftNe.NeHeader(self._io, self, self._root)
        self._io.seek(_pos)
        return getattr(self, '_m_ne_header', None)

    @property
    def nonresident_names_table(self):
        """Non-resident-names table: the names that need not stay in memory,
        starting with the module description string. Unlike every other
        table, its offset is absolute from the start of the file.
        """
        if hasattr(self, '_m_nonresident_names_table'):
            return self._m_nonresident_names_table

        _pos = self._io.pos()
        self._io.seek(self.ne_header.ofs_nonresident_names_table)
        self._m_nonresident_names_table = MicrosoftNe.CountedStringTable(self._io, self, self._root)
        self._io.seek(_pos)
        return getattr(self, '_m_nonresident_names_table', None)

    @property
    def resident_names_table(self):
        """Resident-names table: the names kept in memory while the module is
        loaded, starting with the module name itself. Terminated by a
        zero-length string.
        """
        if hasattr(self, '_m_resident_names_table'):
            return self._m_resident_names_table

        _pos = self._io.pos()
        self._io.seek(self.dos_stub.ofs_ne_header + self.ne_header.ofs_resident_names_table)
        self._m_resident_names_table = MicrosoftNe.CountedStringTable(self._io, self, self._root)
        self._io.seek(_pos)
        return getattr(self, '_m_resident_names_table', None)

    @property
    def resource_table(self):
        """Resource table. Compilers signal an empty table with
        `ofs_resource_table == ofs_resident_names_table`; this equality test
        is what Windows uses, so it is reproduced here.
        """
        if hasattr(self, '_m_resource_table'):
            return self._m_resource_table

        if self.ne_header.ofs_resource_table != self.ne_header.ofs_resident_names_table:
            pass
            _pos = self._io.pos()
            self._io.seek(self.dos_stub.ofs_ne_header + self.ne_header.ofs_resource_table)
            self._m_resource_table = MicrosoftNe.ResourceTable(self._io, self, self._root)
            self._io.seek(_pos)

        return getattr(self, '_m_resource_table', None)

    @property
    def segment_table(self):
        """Array of segment descriptors, one per segment. Each is 8 bytes."""
        if hasattr(self, '_m_segment_table'):
            return self._m_segment_table

        _pos = self._io.pos()
        self._io.seek(self.dos_stub.ofs_ne_header + self.ne_header.ofs_segment_table)
        self._m_segment_table = []
        for i in range(self.ne_header.num_segments):
            self._m_segment_table.append(MicrosoftNe.SegmentEntry(self._io, self, self._root))

        self._io.seek(_pos)
        return getattr(self, '_m_segment_table', None)


