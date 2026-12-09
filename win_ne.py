# This is a generated file! Please edit source .ksy file and use kaitai-struct-compiler to rebuild
# type: ignore

import kaitaistruct
from kaitaistruct import KaitaiStruct, KaitaiStream, BytesIO
from enum import IntEnum


if getattr(kaitaistruct, 'API_VERSION', (0, 9)) < (0, 11):
    raise Exception("Incompatible Kaitai Struct Python API: 0.11 or later is required, but you have %s" % (kaitaistruct.__version__))

class WinNe(KaitaiStruct):
    """Windows NE (New Executable) is the 16-bit executable format used by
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
    
    .. seealso::
       Source - https://wiki.osdev.org/NE
    
    
    .. seealso::
       Source - https://www.fileformat.info/format/exe/corion-ne.htm
    
    
    .. seealso::
       Source - http://www.delorie.com/djgpp/doc/exe/
    """

    class TargetOsEnum(IntEnum):
        unknown = 0
        os2 = 1
        windows = 2
        european_dos_4 = 3
        windows_386 = 4
        boss = 5
    def __init__(self, _io, _parent=None, _root=None):
        super(WinNe, self).__init__(_io)
        self._parent = _parent
        self._root = _root or self
        self._read()

    def _read(self):
        self.mz_stub = WinNe.MzHeader(self._io, self, self._root)


    def _fetch_instances(self):
        pass
        self.mz_stub._fetch_instances()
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
        """A length-prefixed (Pascal-style) string with no trailing ordinal, as
        stored in the imported-names table and in the resource-table name
        strings (resource type names and resource names). Unlike
        counted_string_entry this is never a terminator, so `value` is always
        generated (an empty string when length is 0).
        """
        def __init__(self, _io, _parent=None, _root=None):
            super(WinNe.CountedName, self).__init__(_io)
            self._parent = _parent
            self._root = _root
            self._read()

        def _read(self):
            self.length = self._io.read_u1()
            self.value = (self._io.read_bytes(self.length)).decode(u"ASCII")


        def _fetch_instances(self):
            pass


    class CountedStringEntry(KaitaiStruct):
        """One counted string, optionally followed by an ordinal."""
        def __init__(self, _io, _parent=None, _root=None):
            super(WinNe.CountedStringEntry, self).__init__(_io)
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
        """A sequence of length-prefixed (Pascal-style) strings. A string
        whose length byte is 0 acts as the end-of-table sentinel.
        In the resident- and non-resident-names tables each string is
        followed by a 2-byte ordinal.
        """
        def __init__(self, _io, _parent=None, _root=None):
            super(WinNe.CountedStringTable, self).__init__(_io)
            self._parent = _parent
            self._root = _root
            self._read()

        def _read(self):
            self.entries = []
            i = 0
            while True:
                _ = WinNe.CountedStringEntry(self._io, self, self._root)
                self.entries.append(_)
                if _.length == 0:
                    break
                i += 1


        def _fetch_instances(self):
            pass
            for i in range(len(self.entries)):
                pass
                self.entries[i]._fetch_instances()



    class EntryBundle(KaitaiStruct):
        """One bundle of entry-table records."""
        def __init__(self, _io, _parent=None, _root=None):
            super(WinNe.EntryBundle, self).__init__(_io)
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
                for i in range((self.num_entries if  ((self.num_entries != 0) and (self.segment_indicator != 0))  else 0)):
                    _on = self.segment_indicator
                    if _on == 255:
                        pass
                        self.entries.append(WinNe.MoveableEntry(self._io, self, self._root))
                    else:
                        pass
                        self.entries.append(WinNe.FixedEntry(self._io, self, self._root))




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
        """The entry table is composed of variable-length bundles. Each
        bundle starts with a count byte (number of entries) and a segment
        indicator byte, followed by count entry records whose format
        depends on the segment indicator:
          0x00  unused entries (no records follow)
          0xFF  moveable-segment entries (6 bytes each)
          other  fixed-segment entries (3 bytes each, segment = indicator)
        """
        def __init__(self, _io, _parent=None, _root=None):
            super(WinNe.EntryTable, self).__init__(_io)
            self._parent = _parent
            self._root = _root
            self._read()

        def _read(self):
            self.bundles = []
            i = 0
            while True:
                _ = WinNe.EntryBundle(self._io, self, self._root)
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
        """Entry point in a fixed (non-moveable) segment (3 bytes)."""
        def __init__(self, _io, _parent=None, _root=None):
            super(WinNe.FixedEntry, self).__init__(_io)
            self._parent = _parent
            self._root = _root
            self._read()

        def _read(self):
            self.flags = self._io.read_u1()
            self.offset = self._io.read_u2le()


        def _fetch_instances(self):
            pass


    class ModuleReference(KaitaiStruct):
        """A module-reference table entry: a byte offset into the imported-names
        table. Names are resolved from these offsets rather than by walking
        the imported-names table, because that table may start with an empty
        string and may contain unused gaps.
        """
        def __init__(self, _io, _parent=None, _root=None):
            super(WinNe.ModuleReference, self).__init__(_io)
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
            """The imported module (DLL) name at name_offset."""
            if hasattr(self, '_m_name'):
                return self._m_name

            _pos = self._io.pos()
            self._io.seek((self._root.mz_stub.ofs_ne_header + self._root.ne_header.ofs_imported_names_table) + self.name_offset)
            self._m_name = WinNe.CountedName(self._io, self, self._root)
            self._io.seek(_pos)
            return getattr(self, '_m_name', None)


    class MoveableEntry(KaitaiStruct):
        """Entry point in a moveable segment (6 bytes)."""
        def __init__(self, _io, _parent=None, _root=None):
            super(WinNe.MoveableEntry, self).__init__(_io)
            self._parent = _parent
            self._root = _root
            self._read()

        def _read(self):
            self.flags = self._io.read_u1()
            self.int3f_signature = self._io.read_bytes(2)
            self.segment_index = self._io.read_u1()
            self.offset = self._io.read_u2le()


        def _fetch_instances(self):
            pass


    class MzHeader(KaitaiStruct):
        """The leading DOS header of the stub program. Parsed in full for
        information, but note that in an NE file these DOS fields describe
        only the stub: num_pages / last_page_extra_bytes do NOT delimit the
        real image (the shipped JUNGLE.EXE claims 4 pages / 1763 bytes while
        the file is 116480 bytes long and its NE header sits at 0x400).
        
        The field at offset 0x3C (e_lfanew) is the 32-bit file offset of the
        extended (NE/PE/LE) header. Field naming mostly follows the upstream
        Kaitai `dos_mz` format, except for header_size_paras (called
        `header_size` there) and the reserved-split around oem_id.
        """
        def __init__(self, _io, _parent=None, _root=None):
            super(WinNe.MzHeader, self).__init__(_io)
            self._parent = _parent
            self._root = _root
            self._read()

        def _read(self):
            self.magic = (self._io.read_bytes(2)).decode(u"ASCII")
            if not  ((self.magic == u"MZ") or (self.magic == u"ZM")) :
                raise kaitaistruct.ValidationNotAnyOfError(self.magic, self._io, u"/types/mz_header/seq/0")
            self.last_page_extra_bytes = self._io.read_u2le()
            self.num_pages = self._io.read_u2le()
            self.num_relocations = self._io.read_u2le()
            self.header_size_paras = self._io.read_u2le()
            self.min_allocation = self._io.read_u2le()
            self.max_allocation = self._io.read_u2le()
            self.initial_ss = self._io.read_u2le()
            self.initial_sp = self._io.read_u2le()
            self.checksum = self._io.read_u2le()
            self.initial_ip = self._io.read_u2le()
            self.initial_cs = self._io.read_u2le()
            self.ofs_relocations = self._io.read_u2le()
            self.overlay_id = self._io.read_u2le()
            self.reserved1 = self._io.read_bytes(8)
            self.oem_id = self._io.read_u2le()
            self.oem_info = self._io.read_u2le()
            self.reserved2 = self._io.read_bytes(20)
            self.ofs_ne_header = self._io.read_u4le()


        def _fetch_instances(self):
            pass


    class NeHeader(KaitaiStruct):
        """The 64-byte NE header. All internal table offsets are relative to
        the start of this header, except ofs_nonresident_names_table which
        is absolute from the beginning of the file.
        """
        def __init__(self, _io, _parent=None, _root=None):
            super(WinNe.NeHeader, self).__init__(_io)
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
            self.reserved_pad = self._io.read_u1()
            self.init_heap_size = self._io.read_u2le()
            self.init_stack_size = self._io.read_u2le()
            self.entry_point_cs_ip = WinNe.SegmentOffset(self._io, self, self._root)
            self.initial_stack_ss_sp = WinNe.SegmentOffset(self._io, self, self._root)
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
            self.target_os = KaitaiStream.resolve_enum(WinNe.TargetOsEnum, self._io.read_u1())
            self.os2_exe_flags = self._io.read_u1()
            self.ofs_return_thunks = self._io.read_u2le()
            self.ofs_segment_ref_thunks = self._io.read_u2le()
            self.min_code_swap_size = self._io.read_u2le()
            self.expected_win_version_minor = self._io.read_u1()
            self.expected_win_version_major = self._io.read_u1()


        def _fetch_instances(self):
            pass
            self.entry_point_cs_ip._fetch_instances()
            self.initial_stack_ss_sp._fetch_instances()

        @property
        def sector_size(self):
            """Logical sector size in bytes used to locate segment data on disk."""
            if hasattr(self, '_m_sector_size'):
                return self._m_sector_size

            self._m_sector_size = 1 << (9 if self.file_align_shift == 0 else self.file_align_shift)
            return getattr(self, '_m_sector_size', None)


    class ResourceEntry(KaitaiStruct):
        """One individual resource (12 bytes)."""
        def __init__(self, _io, _parent=None, _root=None):
            super(WinNe.ResourceEntry, self).__init__(_io)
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
            """Name of this resource, resolved from resource_id. Only generated
            when bit 15 of resource_id is clear; otherwise the resource has
            an integer ID and this instance is absent.
            """
            if hasattr(self, '_m_name'):
                return self._m_name

            if self.resource_id & 32768 == 0:
                pass
                _pos = self._io.pos()
                self._io.seek((self._root.mz_stub.ofs_ne_header + self._root.ne_header.ofs_resource_table) + self.resource_id)
                self._m_name = WinNe.CountedName(self._io, self, self._root)
                self._io.seek(_pos)

            return getattr(self, '_m_name', None)


    class ResourceTable(KaitaiStruct):
        """The resource table lists all Win16 resources grouped by type.
        The table begins with a 2-byte alignment shift count, followed by
        zero or more type blocks, terminated by a type_id of 0.
        """
        def __init__(self, _io, _parent=None, _root=None):
            super(WinNe.ResourceTable, self).__init__(_io)
            self._parent = _parent
            self._root = _root
            self._read()

        def _read(self):
            self.align_shift = self._io.read_u2le()
            self.type_blocks = []
            i = 0
            while True:
                _ = WinNe.ResourceTypeBlock(self._io, self, self._root)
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
        """A group of resources sharing the same type. type_id == 0 marks
        the end of the resource table.
        """
        def __init__(self, _io, _parent=None, _root=None):
            super(WinNe.ResourceTypeBlock, self).__init__(_io)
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
                self.resources.append(WinNe.ResourceEntry(self._io, self, self._root))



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
            """Type name string, resolved from type_id when bit 15 is clear.
            Absent for predefined numeric resource types.
            """
            if hasattr(self, '_m_name'):
                return self._m_name

            if self.type_id & 32768 == 0:
                pass
                _pos = self._io.pos()
                self._io.seek((self._root.mz_stub.ofs_ne_header + self._root.ne_header.ofs_resource_table) + self.type_id)
                self._m_name = WinNe.CountedName(self._io, self, self._root)
                self._io.seek(_pos)

            return getattr(self, '_m_name', None)


    class SegmentEntry(KaitaiStruct):
        """One entry in the NE segment table. The on-disk position of the
        segment data is: sector_base * ne_header.sector_size.
        """
        def __init__(self, _io, _parent=None, _root=None):
            super(WinNe.SegmentEntry, self).__init__(_io)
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

        @property
        def alloc_size(self):
            """Minimum allocation size in bytes. A stored 0 means 64 KiB."""
            if hasattr(self, '_m_alloc_size'):
                return self._m_alloc_size

            self._m_alloc_size = (self.min_alloc_size if self.min_alloc_size != 0 else 65536)
            return getattr(self, '_m_alloc_size', None)

        @property
        def file_offset(self):
            """Absolute file offset of the segment data. Only meaningful when
            has_file_data is true (it is 0 otherwise).
            """
            if hasattr(self, '_m_file_offset'):
                return self._m_file_offset

            self._m_file_offset = self.sector_base * self._root.ne_header.sector_size
            return getattr(self, '_m_file_offset', None)

        @property
        def file_size(self):
            """Segment data length in bytes. A stored 0 means 64 KiB, the
            maximum size of a 16-bit segment.
            """
            if hasattr(self, '_m_file_size'):
                return self._m_file_size

            self._m_file_size = (self.len_in_file if self.len_in_file != 0 else 65536)
            return getattr(self, '_m_file_size', None)

        @property
        def has_file_data(self):
            """True when the segment has an image in the file. sector_base == 0
            marks a BSS-style segment with no on-disk data.
            """
            if hasattr(self, '_m_has_file_data'):
                return self._m_has_file_data

            self._m_has_file_data = self.sector_base != 0
            return getattr(self, '_m_has_file_data', None)


    class SegmentOffset(KaitaiStruct):
        """A packed 16:16 segment:offset pair as stored in the NE header for
        the entry point (CS:IP) and initial stack (SS:SP). The segment word
        is a 1-based index into the segment table, not a real selector.
        """
        def __init__(self, _io, _parent=None, _root=None):
            super(WinNe.SegmentOffset, self).__init__(_io)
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
        """Entry table, composed of variable-length bundles. Absent (not null)
        when len_entry_table is 0.
        """
        if hasattr(self, '_m_entry_table'):
            return self._m_entry_table

        if self.ne_header.len_entry_table != 0:
            pass
            _pos = self._io.pos()
            self._io.seek(self.mz_stub.ofs_ne_header + self.ne_header.ofs_entry_table)
            self._raw__m_entry_table = self._io.read_bytes(self.ne_header.len_entry_table)
            _io__raw__m_entry_table = KaitaiStream(BytesIO(self._raw__m_entry_table))
            self._m_entry_table = WinNe.EntryTable(_io__raw__m_entry_table, self, self._root)
            self._io.seek(_pos)

        return getattr(self, '_m_entry_table', None)

    @property
    def imported_names_table_offset(self):
        """Absolute file offset of the imported-names table, for consumers that
        want the raw byte range. Follow module_reference_table[i].name to
        read individual module names.
        """
        if hasattr(self, '_m_imported_names_table_offset'):
            return self._m_imported_names_table_offset

        self._m_imported_names_table_offset = self.mz_stub.ofs_ne_header + self.ne_header.ofs_imported_names_table
        return getattr(self, '_m_imported_names_table_offset', None)

    @property
    def module_reference_table(self):
        """One entry per imported module (DLL). Each holds a byte offset into
        the imported-names table, from which the module name is resolved.
        """
        if hasattr(self, '_m_module_reference_table'):
            return self._m_module_reference_table

        _pos = self._io.pos()
        self._io.seek(self.mz_stub.ofs_ne_header + self.ne_header.ofs_module_ref_table)
        self._m_module_reference_table = []
        for i in range(self.ne_header.num_module_refs):
            self._m_module_reference_table.append(WinNe.ModuleReference(self._io, self, self._root))

        self._io.seek(_pos)
        return getattr(self, '_m_module_reference_table', None)

    @property
    def ne_header(self):
        """The NE header, located at the absolute file position recorded in
        mz_stub.ofs_ne_header.
        """
        if hasattr(self, '_m_ne_header'):
            return self._m_ne_header

        _pos = self._io.pos()
        self._io.seek(self.mz_stub.ofs_ne_header)
        self._m_ne_header = WinNe.NeHeader(self._io, self, self._root)
        self._io.seek(_pos)
        return getattr(self, '_m_ne_header', None)

    @property
    def nonresident_names_table(self):
        """Non-resident-names table. Unlike every other table, the offset is
        absolute from the start of the file. Index 0 is the module
        description string. Contains exported names that need not remain
        resident in memory.
        """
        if hasattr(self, '_m_nonresident_names_table'):
            return self._m_nonresident_names_table

        _pos = self._io.pos()
        self._io.seek(self.ne_header.ofs_nonresident_names_table)
        self._m_nonresident_names_table = WinNe.CountedStringTable(self._io, self, self._root)
        self._io.seek(_pos)
        return getattr(self, '_m_nonresident_names_table', None)

    @property
    def resident_names_table(self):
        """Resident-names table. A sequence of length-prefixed strings kept
        in memory while the module is loaded. Index 0 is the module name.
        Terminated by a zero-length string.
        """
        if hasattr(self, '_m_resident_names_table'):
            return self._m_resident_names_table

        _pos = self._io.pos()
        self._io.seek(self.mz_stub.ofs_ne_header + self.ne_header.ofs_resident_names_table)
        self._m_resident_names_table = WinNe.CountedStringTable(self._io, self, self._root)
        self._io.seek(_pos)
        return getattr(self, '_m_resident_names_table', None)

    @property
    def resource_table(self):
        """Resource table. Present only when ofs_resource_table !=
        ofs_resident_names_table (a common way compilers signal an empty
        resource table).
        """
        if hasattr(self, '_m_resource_table'):
            return self._m_resource_table

        if self.ne_header.ofs_resource_table != self.ne_header.ofs_resident_names_table:
            pass
            _pos = self._io.pos()
            self._io.seek(self.mz_stub.ofs_ne_header + self.ne_header.ofs_resource_table)
            self._m_resource_table = WinNe.ResourceTable(self._io, self, self._root)
            self._io.seek(_pos)

        return getattr(self, '_m_resource_table', None)

    @property
    def segment_table(self):
        """Array of segment descriptors. Each entry is 8 bytes."""
        if hasattr(self, '_m_segment_table'):
            return self._m_segment_table

        _pos = self._io.pos()
        self._io.seek(self.mz_stub.ofs_ne_header + self.ne_header.ofs_segment_table)
        self._m_segment_table = []
        for i in range(self.ne_header.num_segments):
            self._m_segment_table.append(WinNe.SegmentEntry(self._io, self, self._root))

        self._io.seek(_pos)
        return getattr(self, '_m_segment_table', None)


