#!/usr/bin/env python3
"""Parser for 7th Level '7L' .BIN containers (Timon & Pumbaa's Jungle Games).

Verified structure (see PROJECT.md "7L container format"):

  0x000  '7L' magic, u16 version (0x011E), u32 = 2
  0x054  u32 = 2
  0x060  u32 size of the directory section (== slot 5 size)
  0x0BE  nine {u32 offset, u32 size} slots, in file order:
           slot 0: resource index table (10-byte records)
           slot 1: (unused/0 in all shipped files)
           slot 2: (unused/0 in all shipped files)
           slot 3: small table, purpose TBD (absent in some files)
           slot 4: name/string table (NUL-separated)
           slot 5: directory / command stream (tagged records; script-like)
           slot 6: palette (u8 R,G,B,0 per entry; typically 236 entries)
           slots 7-8: (unused/0)
  0x110  bulk of the resource heap. Heap ends exactly at slot 0's file
         offset.

Index record: {u16 type, u32 offset, u32 size}. There are **two disjoint
address spaces**, selected by the resource type:

  * media types {1, 2, 4, 7, 8} -> `offset` is an **absolute file
    offset** into the resource heap. Those records tile [286, slot0)
    exactly: no overlaps, no gaps, and max(offset+size) == slot 0's own
    file offset, in all 13 shipped containers.
  * directory types {9, 10, 11, 13, 14, 15, 16} -> `offset` is relative
    to **slot 5** (the "directory" blob). Those records also tile
    [0, len(slot5)) exactly -- no overlaps, no gaps, and
    max(offset+size) == slot 5's size, again in all 13 containers.

So slot 5 is not one flat command stream: it is a second heap of small
typed records, which is why a linear/branching walk of the whole blob
never reached 100% coverage. Earlier revisions treated every offset as
absolute (and, before that, added a bogus 0x110 heap base).

Resource types, all now framed (see PROJECT.md for field semantics):
  1  RLE sprite/image (tools/render7l.py)          -- media space
  2  large blob, JUNGLE.BIN only (2 instances)     -- media space
  4  large blob (9 instances)                      -- media space
  7  audio: 28-byte header + 4-bit IMA ADPCM       -- media space
  8  12 bytes, one instance (JUNGLE.BIN)           -- media space
  9  script records, RECORD_SIZES framing (100%)   -- directory space
  10 fixed 6 bytes: {u16 uid, i16, i16}            -- directory space
  11 array of u16 uids (a uid collection)          -- directory space
  13 records with their OWN opcode space (100%)    -- directory space
  14 the real command stream, RECORD_SIZES (100%)  -- directory space
  15 script object: 28 + 2*count bytes, uid list   -- directory space
  16 fixed 18 bytes                                -- directory space
"""
import argparse
import struct
import sys
from collections import Counter
from pathlib import Path

SLOT_TABLE = 0xBE
SLOT_NAMES = [
    "index", "unused1", "unused2", "small", "names",
    "directory", "palette", "unused7", "unused8",
]

# Resource types whose index offset is relative to slot 5 rather than to the
# start of the file. Verified by exact tiling of both spaces in all 13
# shipped containers (see the module docstring).
DIR_TYPES = frozenset({9, 10, 11, 13, 14, 15, 16})


def parse_header(d):
    if d[:2] != b"7L":
        raise ValueError("not a 7L container")
    version = struct.unpack_from("<H", d, 2)[0]
    slots = []
    for i in range(9):
        off, size = struct.unpack_from("<II", d, SLOT_TABLE + 8 * i)
        slots.append((off, size))
    return version, slots


def parse_index(d, slots):
    off, size = slots[0]
    recs = []
    for i in range(size // 10):
        t, o, s = struct.unpack_from("<HII", d, off + 10 * i)
        recs.append((t, o, s))
    return recs


def resource_base(slots, rtype):
    """File offset that a resource of `rtype`'s index offset is relative to."""
    return slots[5][0] if rtype in DIR_TYPES else 0


def resource_bytes(d, slots, rec):
    """Raw bytes of one index record, resolving its address space."""
    t, o, s = rec
    base = resource_base(slots, t)
    return d[base + o:base + o + s]


def parse_names(d, slots):
    off, size = slots[4]
    if not size:
        return []
    return [s.decode("ascii", "replace") for s in d[off:off + size].split(b"\0") if s]


def parse_palette(d, slots):
    off, size = slots[6]
    return [tuple(d[off + 4 * i:off + 4 * i + 3]) for i in range(size // 4)]


# ---------------------------------------------------------------------------
# Directory / command-stream records.
#
# Framing recovered from the engine's own record-size function, JUNGLE.EXE
# file offset 0xD478 ("RecordSize"): {u16 tag} first, then a per-tag rule.
# Sizes below are TOTAL record bytes including the tag word. Tags absent
# from this table return size 0 in the engine (its callers treat 0 as
# "stop"): either compound records whose length only their executor handler
# computes (0x4C/0x4D/0x4F/0x59/0x2B/0x26, handled explicitly in
# record_size/disassemble_stream) or the 25 unassigned/data-only tags
# (0x33, 0x4A, 0x5A, 0x5B, 0x5F, 0x62-0x69, 0x6B-0x76) that never occur as
# records in shipped streams (see stream_tag_ops).
#
# The stream is NOT one flat script: the engine partitions it into per-UID
# sub-streams, each described by an 8-byte descriptor {far ptr, u16 len}
# reached via UID lookup (UID < 0x13FE: table DS:0x151E; 0x13FE..0x159E:
# reversed table DS:0x27FC; > 0x159E: +0x7531). See JUNGLE.EXE 0xD6FE
# (record counter) and 0xE236 (nth-record fetch, verifies resource type 9).
# ---------------------------------------------------------------------------
RECORD_SIZES = {}
for _tags, _sz in [
    ((0x00,), 4),                                     # end-of-block + u16 id (empirical)
    ((0x02, 0x03, 0x09, 0x0A, 0x0B, 0x0E, 0x15, 0x1D, 0x1F, 0x23, 0x25,
      0x35, 0x40, 0x43, 0x51, 0x5D, 0x60, 0x6A), 4),
    ((0x04, 0x12, 0x16, 0x17, 0x21), 18),
    ((0x05, 0x0F, 0x1E, 0x24, 0x27, 0x28, 0x29, 0x2E, 0x34, 0x39, 0x3A,
      0x3F, 0x55), 8),
    ((0x06, 0x11, 0x5C), 14),
    ((0x07, 0x22, 0x2A, 0x30, 0x3B, 0x3C, 0x46, 0x50, 0x53, 0x58), 10),
    ((0x08,), 28),
    ((0x0C, 0x13, 0x18, 0x31, 0x36, 0x37, 0x4B, 0x61), 12),
    ((0x0D, 0x2C, 0x2D, 0x45), 2),
    ((0x10,), 24),
    ((0x14, 0x19, 0x1A, 0x1B, 0x1C, 0x20, 0x2F, 0x41, 0x42, 0x44, 0x47,
      0x48, 0x49, 0x54, 0x57, 0x5E, 0x71), 6),
    ((0x32,), 20),
    ((0x38,), 32),
    ((0x3D, 0x52, 0x56, 0x77), 16),
    ((0x3E,), 22),
]:
    for _t in _tags:
        RECORD_SIZES[_t] = _sz


# Per-tag classification derived from the executor's per-tag handlers
# (JUNGLE.EXE 0xD904 tag switch, table @ 0xD93A) + the imports each handler
# calls (relocations x exports join in ne_analysis.duckdb; full notes in the
# DB table `stream_tag_ops`). Sparse on purpose: only tags with a confident
# subsystem/meaning. S_/A_ = JUNGS01 (sprite) / JUNGA01 (audio) ordinals.
TAG_LABELS = {
    0x00: "end-block", 0x01: "op1-var", 0x02: "CREATE-obj", 0x03: "DESTROY-obj",
    0x05: "sprite", 0x08: "audio", 0x09: "audio",
    0x0A: "fade-in", 0x0B: "fade-out",
    0x0D: "cond-5aac", 0x0E: "audio", 0x0F: "audio", 0x12: "audio-file",
    0x13: "timer", 0x19: "sprite", 0x1C: "sprite", 0x1D: "set-g14e6",
    0x21: "debugstr", 0x23: "set-g14e8", 0x24: "sprite", 0x26: "IF-cmp",
    0x27: "sprite",
    0x28: "sprite", 0x2A: "sprite", 0x2C: "END", 0x2D: "NOP", 0x2F: "window",
    0x31: "getangle", 0x32: "math", 0x34: "file", 0x37: "sprite",
    0x38: "alloc", 0x3B: "bind-res", 0x3C: "bind-res", 0x3E: "intersect",
    0x3F: "sprite", 0x40: "set-g14e2", 0x41: "trig", 0x42: "trig",
    0x44: "sprite", 0x45: "mmio", 0x47: "sprite", 0x48: "set-reg",
    0x4B: "sprite", 0x4C: "STMT", 0x4D: "IF", 0x4E: "scene-link",
    0x4F: "IF2", 0x59: "EXPR", 0x2B: "switch-uid",
    0x50: "audio", 0x51: "audio", 0x5C: "audio", 0x5D: "audio-ctl",
    0x60: "sprite", 0x61: "sprite", 0x6A: "set-g40b0", 0x77: "set-strbuf",
}


# ---------------------------------------------------------------------------
# Expression bytecode (RPN), evaluated by JUNGLE.EXE 0x2DD2 with a value
# stack at DS:0x70E (index DS:0x40AC). Token dispatch: 39-case jump table at
# file 0x2E0A (tokens 0x01..0x27, 0x00 terminates, result = top of stack).
# Tags 0x4C (statement), 0x4D/0x4F (if), 0x59 (expr statement) carry this
# bytecode; 0x4C prologue records decode to e.g. "v0001 = 0".
# ---------------------------------------------------------------------------
def decode_expr(b):
    """Disassemble RPN expression bytecode to a readable string."""
    out = []
    i = 0
    BIN = {0x11: "+", 0x12: "-", 0x13: "*", 0x14: "/", 0x15: "%",
           0x16: "==", 0x17: "<=", 0x18: "<", 0x19: ">=", 0x1A: ">",
           0x1B: "!=", 0x1C: "&&", 0x1D: "||", 0x1E: "&", 0x1F: "|",
           0x20: "^"}
    UN = {0x0E: "neg", 0x0F: "!", 0x10: "~", 0x21: "++pre", 0x22: "post++",
          0x23: "--pre", 0x24: "post--", 0x27: "dup*"}
    while i < len(b):
        t = b[i]
        if t == 0x00:
            out.append(";")
            i += 1
        elif t in (0x01, 0x02, 0x04):
            v = struct.unpack_from("<H", b, i + 1)[0]
            out.append({0x01: str(v), 0x02: f"v{v:04x}",
                        0x04: f"&v{v:04x}"}[t])
            i += 3
        elif t == 0x03:
            out.append("arr[]")
            i += 1
        elif t == 0x05:
            out.append("*")
            i += 1
        elif t == 0x06:
            out.append("idx&")
            i += 1
        elif t == 0x08:
            out.append("=")
            i += 1
        elif t == 0x0C:
            # fn id = stack value below the argc args: 0x1B..0x8C = engine
            # builtin (0x1E32), > 0x8C = external table (0x2CF0). First
            # operand word unused by the dispatcher (0x2CB4).
            _, argc = struct.unpack_from("<HH", b, i + 1)
            out.append(f"callfn(argc={argc})")
            i += 5
        elif t == 0x0D:
            # call script-defined function (0x2D3E): pushes a locals frame
            # of frame_size words (locals = uid range 0x13FE..0x159E),
            # copies argc args in, runs the callee sub-stream; tag 0x59's
            # store to DS:0x40AE is the return value.
            frame, argc = struct.unpack_from("<HH", b, i + 1)
            out.append(f"callscript(frame={frame},argc={argc})")
            i += 5
        elif t in (0x25, 0x26):
            skip = struct.unpack_from("<H", b, i + 1)[0]
            out.append(f"{'||skip' if t == 0x25 else '&&skip'}{skip}")
            i += 3
        elif t in BIN:
            out.append(BIN[t])
            i += 1
        elif t in UN:
            out.append(UN[t])
            i += 1
        elif t in (0x07, 0x09, 0x0A, 0x0B):
            i += 1  # no-ops in the engine
        else:
            out.append(f"?{t:02x}?")
            i += 1
    return " ".join(out)


def record_size(s, i):
    """Total size of the record at s[i:], per the engine's RecordSize.
    Returns 0 for tags the engine also reports as 0 (compound/unknown)."""
    if i + 2 > len(s):
        return 0
    tag = struct.unpack_from("<H", s, i)[0]
    try:
        if tag == 0x01:                   # variable: (byte[5] + 3) * 2
            return (s[i + 5] + 3) * 2
        if tag == 0x4C:                   # u16 total length at +2
            return struct.unpack_from("<H", s, i + 2)[0]
        if tag == 0x4D:                   # u16 total length at +4
            return struct.unpack_from("<H", s, i + 4)[0]
        if tag == 0x4E:                   # scene-linkage; u16 total at +6 (empirical)
            return struct.unpack_from("<H", s, i + 6)[0]
        if tag == 0x4F:                   # if-variant: {skip@+2, size@+4, expr}
            return struct.unpack_from("<H", s, i + 4)[0]
        if tag == 0x59:                   # expression statement {size@+2, RPN}
            return struct.unpack_from("<H", s, i + 2)[0]
        if tag == 0x26:                   # if-compare; u16 total length at +2
            return struct.unpack_from("<H", s, i + 2)[0]
        if tag == 0x2B:                   # switch-on-uid; u16 total length at
            return struct.unpack_from("<H", s, i + 6)[0]   # +6 (guard-pool
                                          # offset is the u16 at +4)
    except (IndexError, struct.error):    # size field past end of stream
        return 0
    return RECORD_SIZES.get(tag, 0)


# ---------------------------------------------------------------------------
# Type-13 resources use a SECOND, unrelated opcode space: small kind values
# (0x01..0x16) with their own fixed sizes, sharing nothing with the type-9/14
# command-stream tags above. Sizes were pinned from resources that hold a
# single record (e.g. a 2-byte blob "08 00", a 4-byte "11 00 ff ff") and then
# closed by constraint propagation over all 1,262 type-13 resources; kind 0x05
# was the last one, fixed by intersecting its feasible sizes across the 14
# resources that contain it. The table below walks 271,704 / 271,704 bytes.
#
# Kind 0x14 is the only variable-length one: its second word IS the record's
# total size (6, 10, 12 all observed).
#
# The two most common kinds are uid-trigger records:
#   0x01 (10 bytes)  {kind, uid_a, uid_b, u16 0, uid_target}
#   0x02 (14 bytes)  {kind, uid[4] zero-padded, uid_target, u8 0, u8 n_used}
# ---------------------------------------------------------------------------
TYPE13_SIZES = {
    0x01: 10, 0x02: 14, 0x05: 30, 0x06: 8, 0x07: 10, 0x08: 2, 0x09: 22,
    0x0A: 8, 0x0B: 6, 0x0C: 8, 0x0D: 4, 0x0E: 4, 0x0F: 8, 0x10: 6,
    0x11: 4, 0x16: 12,
}
TYPE13_VAR = frozenset({0x14})            # size is the u16 at +2


def record_size_13(s, i):
    """Total size of the type-13 record at s[i:]; 0 if it can't be framed."""
    if i + 2 > len(s):
        return 0
    kind = struct.unpack_from("<H", s, i)[0]
    if kind in TYPE13_VAR:
        if i + 4 > len(s):
            return 0
        return struct.unpack_from("<H", s, i + 2)[0]
    return TYPE13_SIZES.get(kind, 0)


def walk_records(s, sizer):
    """Yield (offset, tag, size) for a self-contained record list, stopping at
    the first record that cannot be framed. Complete iff the last yielded
    record ends exactly at len(s)."""
    i = 0
    while i < len(s):
        size = sizer(s, i)
        if not size or i + size > len(s):
            return
        yield i, struct.unpack_from("<H", s, i)[0], size
        i += size


def chain_step_size(s, i, tag):
    """Bytes to advance when walking a chain of records linearly. Branching
    compound records step by their fall-through distance (0x4D/0x4F if:
    length at +4; 0x26 if-compare and 0x2B switch: 10), everything else by
    the engine's RecordSize. Returns 0 when the size can't be determined."""
    if tag in (0x4D, 0x4F):
        if i + 6 > len(s):
            return 0
        return struct.unpack_from("<H", s, i + 4)[0]
    if tag in (0x26, 0x2B):
        return 10
    return record_size(s, i)


def plausible_record(s, i, depth=3):
    """True if `depth` consecutive records with valid tags/sizes start at i
    (or the chain hits a clean terminator / end of stream)."""
    for _ in range(depth):
        if i == len(s):
            return True
        if i + 2 > len(s):
            return False
        tag = struct.unpack_from("<H", s, i)[0]
        if tag > 0x77:
            return False
        if tag in (0x2C, 0x00):
            return True
        sz = chain_step_size(s, i, tag)
        if sz < 2 or i + sz > len(s):
            return False
        i += sz
    return True


def disassemble_stream(s, entries=(0,)):
    """Branch-following disassembly of a directory/command stream.

    Follows the engine's real control flow (consumed-size = branch
    distance, all relative to the record start): 0x25 jmp, 0x4D/0x4F if
    (both arms), 0x2B switch (fall-through body + every table distance),
    0x2C / 0x00 terminate a path. Returns (records, data_regions, bad):
      records:      {offset: (tag, size, [branch_targets])}
      data_regions: [(start, end, kind)] — 0x2B match tables
      bad:          [(offset, tag)] — walk stopped, unknown size

    Branch distances are **signed** int16: negative ones are backward
    branches, i.e. loops. Reading them unsigned is survivable when the whole
    of slot 5 is one buffer (a -27 read as +65509 still lands on real bytes
    somewhere) and immediately obvious per resource, where it overshoots the
    end. Measured across all 3,323 type-14 resources, every overshooting
    target lands exactly on a known record start once read signed: 365/365,
    distances -1511..-23. A target equal to len(s) is one-past-the-end and
    ends the path rather than starting a record.
    """
    records, bad = {}, []
    data_regions = []
    work = list(entries)
    while work:
        i = work.pop()
        if i in records or not (0 <= i and i + 2 <= len(s)):
            continue
        in_data = any(a <= i < b for a, b, _ in data_regions)
        if in_data:
            continue
        tag = struct.unpack_from("<H", s, i)[0]
        succ = []
        if tag == 0x25:
            size = 4
            succ = [i + struct.unpack_from("<h", s, i + 2)[0]]
            nxt = None                       # unconditional jump
        elif tag in (0x4D, 0x4F):
            if i + 6 > len(s):
                bad.append((i, tag))
                continue
            skip = struct.unpack_from("<h", s, i + 2)[0]
            size = struct.unpack_from("<H", s, i + 4)[0]
            succ = [i + skip]
            nxt = i + size                   # condition-true arm
        elif tag == 0x26:
            # IF-compare {else_dist@+2, uidA@+4, uidB@+6, op@+8}: handler
            # 0xA45C returns 10 if compare true, else else_dist.
            if i + 10 > len(s):
                bad.append((i, tag))
                continue
            skip = struct.unpack_from("<h", s, i + 2)[0]
            size = 10
            succ = [i + skip]
            nxt = i + 10                     # compare-true arm
        elif tag == 0x2B:
            if i + 10 > len(s):
                bad.append((i, tag))
                continue
            # Match table at i+tbl: `cnt` 6-byte entries, each one a tag-0x71
            # record {u16 0x71, u16 match value, u16 distance}, so the k-th
            # distance is at i+tbl+6k+4 and the table is exactly 6*cnt bytes.
            # (An earlier +4 in the bound check assumed 4 leading bytes and
            # rejected every switch whose table tiles flush to the end of its
            # resource -- all 21 walk stops were that, not real data.)
            tbl = struct.unpack_from("<H", s, i + 4)[0]
            dflt = struct.unpack_from("<h", s, i + 6)[0]
            cnt = s[i + 8]
            if i + tbl + 6 * cnt > len(s):
                bad.append((i, tag))
                continue
            size = 10
            nxt = i + 10                     # case body records
            succ = [i + dflt]
            for k in range(cnt):
                succ.append(i + struct.unpack_from(
                    "<h", s, i + tbl + 4 + 6 * k)[0])
            data_regions.append((i + tbl, i + tbl + 6 * cnt, "0x2B table"))
        elif tag in (0x2C, 0x00):
            # Path terminators, but blocks are laid out back-to-back:
            # fall through iff the next bytes start a plausible record.
            size = RECORD_SIZES[tag] if tag == 0x00 else 2
            nxt = i + size
            if not (nxt + 2 <= len(s) and plausible_record(s, nxt)):
                nxt = None
        else:
            size = record_size(s, i)
            if size < 2 or i + size > len(s):
                bad.append((i, tag))
                continue
            nxt = i + size
        records[i] = (tag, size, succ)
        if nxt is not None and nxt <= len(s) - 2:
            work.append(nxt)
        work.extend(t for t in succ if 0 <= t <= len(s) - 2)
    return records, data_regions, bad


def is_match_table(s, a, b):
    """True if s[a:b] is exactly a run of 6-byte tag-0x71 match entries.

    Checked before the uid-array heuristic because the two overlap: a
    match value like 0x7530 has a high byte inside the uid range, so a
    table reads as "80% uid-shaped" and gets mislabelled."""
    n = b - a
    if not n or n % 6 or b > len(s):
        return False
    return all(struct.unpack_from("<H", s, a + k)[0] == 0x71
               for k in range(0, n, 6))


def classify_gap(s, a, b):
    """Best-effort label for an unvisited byte range."""
    chunk = s[a:b]
    if not any(chunk):
        return "zeros"
    if is_match_table(s, a, b):
        return "0x71 table"
    n = len(chunk) // 2
    uidish = sum(1 for k in range(n)
                 if 0x8A <= chunk[2 * k + 1] <= 0x8C or chunk[2 * k + 1] == 0)
    if n and uidish / n > 0.8:
        return "uid-array"
    return "data/unreached"


def gap_ranges(s, records, data_regions):
    """Byte ranges of `s` covered by neither a record nor a data region."""
    covered = sorted([(i, i + sz) for i, (_, sz, _) in records.items()] +
                     [(a, b) for a, b, _ in data_regions])
    out, pos = [], 0
    for a, b in covered:
        if a > pos:
            out.append((pos, a))
        pos = max(pos, b)
    if pos < len(s):
        out.append((pos, len(s)))
    return out


def dis_resource(s):
    """Disassemble one type-14 resource from its single entry point at 0.

    Returns (records, data_regions, bad, gaps) where gaps is
    [(start, end, kind)] for everything the walk did not reach. Across all
    13 containers this leaves nothing but 0x71 match tables belonging to
    switches in blocks the walk never enters, so records + data + gaps
    accounts for 100% of every resource."""
    records, data_regions, bad = disassemble_stream(s, entries=(0,))
    gaps = [(a, b, classify_gap(s, a, b))
            for a, b in gap_ranges(s, records, data_regions)]
    return records, data_regions, bad, gaps


def print_resource_dis(s, records, data_regions, bad, gaps, maxrecs=None):
    """Print one resource's listing. Returns the number of records printed."""
    targets = {t for _, (_, _, succ) in records.items() for t in succ}
    labelled = dict(((a, b), k) for a, b, k in gaps)
    shown = 0
    prev_end = 0
    for i in sorted(records):
        tag, sz, succ = records[i]
        if i > prev_end:
            kind = labelled.get((prev_end, i)) or classify_gap(s, prev_end, i)
            print(f"  ....gap +{prev_end:#06x}..{i:#06x} "
                  f"({i - prev_end} bytes, {kind})")
        prev_end = max(prev_end, i + sz)
        shown += 1
        if maxrecs is not None and shown > maxrecs:
            continue
        label = f"L_{i:04x}:" if i in targets else " " * 7
        name = TAG_LABELS.get(tag, f"{tag:#04x}")
        body = s[i:i + sz]
        end = f"end" if succ and succ[0] == len(s) else None
        if tag in (0x4C, 0x59):
            det = decode_expr(body[4:])
        elif tag in (0x4D, 0x4F):
            det = (f"expr[{decode_expr(body[6:])}] else goto "
                   f"{end or f'L_{succ[0]:04x}'}")
        elif tag == 0x26:
            uid_a, uid_b = struct.unpack_from("<HH", body, 4)
            det = (f"cmp v{uid_a:04x} op{body[8]:02x} v{uid_b:04x}"
                   f" else goto {end or f'L_{succ[0]:04x}'}")
        elif tag == 0x25:
            det = f"goto {end or f'L_{succ[0]:04x}'}"
        elif tag == 0x2B:
            det = ("cases " + ", ".join(
                "end" if t == len(s) else f"L_{t:04x}" for t in succ))
        else:
            det = body[2:26].hex(" ")
        print(f"{label} +{i:#06x} {name:11s} {det}")
    for a, b, kind in sorted(data_regions):
        print(f"  [data +{a:#06x}..{b:#06x} {kind}]")
    for a, b, kind in gaps:
        if a >= prev_end:
            print(f"  ....gap +{a:#06x}..{b:#06x} ({b - a} bytes, {kind})")
    for i, t in bad[:8]:
        print(f"  !walk stopped at +{i:#x} tag {t:#x}")
    return shown


def cmd_dis(path, maxrecs=None, only_res=None, quiet=False, trace=False):
    """Disassemble the command stream, one type-14 resource at a time.

    Type 14 is the real command stream, and each resource is a
    self-contained script with a single entry point at offset 0 -- so this
    needs no resync heuristics, unlike walking slot 5 as one blob (which
    plateaued at 74-92% and had to guess where the next record chain
    started). Branch distances are resource-relative, and a target equal to
    the resource length means "end of script"."""
    d = Path(path).read_bytes()
    _, slots = parse_header(d)
    recs = parse_index(d, slots)

    n_res = n_rec = n_bad = 0
    tot_bytes = tot_records = tot_data = tot_gap = 0
    gap_kinds = {}
    for ri, rec in enumerate(recs):
        if rec[0] != 14 or (only_res is not None and ri != only_res):
            continue
        s = resource_bytes(d, slots, rec)
        if not s:
            continue
        records, data_regions, bad, gaps = dis_resource(s)
        if trace:
            for i in sorted(records):
                tag, sz, succ = records[i]
                print(f"{ri}\t{i}\t{tag}\t{sz}\t{','.join(map(str, succ))}")
            continue
        n_res += 1
        n_rec += len(records)
        n_bad += len(bad)
        tot_bytes += len(s)
        tot_records += sum(sz for _, (_, sz, _) in records.items())
        tot_data += sum(b - a for a, b, _ in data_regions)
        for a, b, kind in gaps:
            tot_gap += b - a
            gap_kinds[kind] = gap_kinds.get(kind, 0) + (b - a)
        if not quiet:
            print(f"=== res{ri:04d}  {len(s)} bytes, {len(records)} records"
                  + (f", {len(bad)} stops" if bad else ""))
            print_resource_dis(s, records, data_regions, bad, gaps, maxrecs)

    if not trace:
        accounted = tot_records + tot_data + tot_gap
        print(f"{path}: {n_res} type-14 resources, {n_rec} records, "
              f"{tot_bytes} bytes")
        print(f"  disassembled {tot_records} ({100.0 * tot_records / tot_bytes:.2f}%), "
              f"match tables {tot_data}, unreached {tot_gap} "
              f"{gap_kinds if gap_kinds else ''}")
        print(f"  accounted {accounted}/{tot_bytes} "
              f"({100.0 * accounted / tot_bytes:.2f}%), {n_bad} stops")


def walk_directory(d, slots):
    """Yield (stream_offset, tag, record_bytes) for the directory stream.
    Stops at the first size-0 (compound/unknown) tag."""
    off, size = slots[5]
    s = d[off:off + size]
    i = 0
    while i + 2 <= len(s):
        tag = struct.unpack_from("<H", s, i)[0]
        sz = record_size(s, i)
        if sz < 2:
            yield i, tag, None  # unknown: caller sees None body and stops
            return
        yield i, tag, s[i:i + sz]
        i += sz


def cmd_dir(path, maxrecs=None):
    d = Path(path).read_bytes()
    _, slots = parse_header(d)
    n = 0
    hist = Counter()
    for i, tag, body in walk_directory(d, slots):
        if body is None:
            print(f"  +{i:#08x}  tag {tag:#06x}  <compound/unknown to RecordSize"
                  f" — linear walk stops here>")
            break
        hist[tag] += 1
        n += 1
        if maxrecs is None or n <= maxrecs:
            label = TAG_LABELS.get(tag, "")
            if tag in (0x4C, 0x59):
                detail = "RPN: " + decode_expr(body[4:])
            elif tag in (0x4D, 0x4F):
                skip = struct.unpack_from("<H", body, 2)[0]
                detail = f"if-false-skip {skip}, RPN: " + decode_expr(body[6:])
            else:
                detail = body[2:34].hex(" ")
            print(f"  +{i:#08x}  tag {tag:#04x} {label:11s} len {len(body):3d}  "
                  f"{detail}")
    print(f"{path}: {n} records walked, tag histogram "
          f"{ {hex(k): v for k, v in sorted(hist.items())} }")


def decode_dir_resource(rtype, b):
    """Human-readable lines for one directory-space resource."""
    if rtype == 10:                        # {uid, i16, i16}
        uid, a, c = struct.unpack("<Hhh", b)
        return [f"uid {uid:#06x}  {a:6d} {c:6d}"]
    if rtype == 11:                        # uid collection
        uids = struct.unpack_from(f"<{len(b) // 2}H", b, 0)
        return ["uids " + " ".join(f"{u:#06x}" for u in uids)]
    if rtype == 15:                        # script object
        f0, n, n2 = struct.unpack_from("<3H", b, 0)
        kind = struct.unpack_from("<H", b, 12)[0]
        uids = struct.unpack_from(f"<{n}H", b, 20)
        tail = b[20 + 2 * n:].hex(" ")
        return [f"f0={f0:#06x} count={n}/{n2} kind={kind:#06x} "
                f"uids " + " ".join(f"{u:#06x}" for u in uids) + f" tail {tail}"]
    if rtype == 16:                        # fixed 18-byte record
        return ["fields " + " ".join(f"{w:#06x}"
                                     for w in struct.unpack("<9H", b))]
    sizer = record_size_13 if rtype == 13 else record_size
    out, end = [], 0
    for off, tag, size in walk_records(b, sizer):
        out.append(f"  +{off:04x} tag {tag:#04x} [{size:3d}] "
                   f"{b[off + 2:off + size][:24].hex(' ')}")
        end = off + size
    if end != len(b):
        out.append(f"  +{end:04x} !! unframed, {len(b) - end} bytes left: "
                   f"{b[end:end + 16].hex(' ')}")
    return out


def cmd_res(path, want_type=None, maxres=None):
    d = Path(path).read_bytes()
    _, slots = parse_header(d)
    recs = parse_index(d, slots)
    shown = complete = framed = 0
    for i, rec in enumerate(recs):
        t = rec[0]
        if t not in DIR_TYPES or (want_type is not None and t != want_type):
            continue
        if maxres is not None and shown >= maxres:
            break
        b = resource_bytes(d, slots, rec)
        lines = decode_dir_resource(t, b)
        framed += 1
        if not any("!!" in ln for ln in lines):
            complete += 1
        print(f"res{i:04d} type {t:2d} +{len(b)}")
        for ln in lines:
            print("  " + ln)
        shown += 1
    print(f"{path}: {complete}/{framed} resources fully framed")


def cmd_info(path):
    d = Path(path).read_bytes()
    version, slots = parse_header(d)
    print(f"{path}: 7L v{version:#x}, {len(d)} bytes")
    for name, (off, size) in zip(SLOT_NAMES, slots):
        if off or size:
            print(f"  {name:10s} @ {off:#9x} +{size:#x}")
    recs = parse_index(d, slots)
    heap_end = slots[0][0]
    print(f"  heap 0x0..{heap_end:#x}, {len(recs)} resources, "
          f"types {dict(Counter(t for t, _, _ in recs))}")
    names = parse_names(d, slots)
    if names:
        print(f"  names: {names}")
    pal = parse_palette(d, slots)
    print(f"  palette: {len(pal)} entries")


def cmd_extract(path, outdir):
    d = Path(path).read_bytes()
    _, slots = parse_header(d)
    out = Path(outdir)
    out.mkdir(parents=True, exist_ok=True)
    recs = parse_index(d, slots)
    for i, rec in enumerate(recs):
        (out / f"res{i:04d}_t{rec[0]:02d}.bin").write_bytes(
            resource_bytes(d, slots, rec))
    pal = parse_palette(d, slots)
    with open(out / "palette.ppm", "wb") as f:
        f.write(b"P6\n16 16 255\n")
        for i in range(256):
            r, g, b = pal[i] if i < len(pal) else (0, 0, 0)
            f.write(bytes((r, g, b)))
    print(f"extracted {len(recs)} resources + palette to {out}")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)

    p = sub.add_parser("info", help="container structure summary")
    p.add_argument("file")

    p = sub.add_parser("extract", help="dump raw resources + palette")
    p.add_argument("file")
    p.add_argument("outdir", nargs="?", default="extracted")

    p = sub.add_parser("dir", help="linear walk of the command stream")
    p.add_argument("file")
    p.add_argument("maxrecs", nargs="?", type=int, default=40)

    p = sub.add_parser("dis", help="branch-following disassembly, per "
                                   "type-14 resource")
    p.add_argument("file")
    p.add_argument("maxrecs", nargs="?", type=int, default=None,
                   help="cap records printed per resource")
    p.add_argument("--res", type=int, default=None, dest="only_res",
                   help="disassemble only this resource index")
    p.add_argument("--quiet", action="store_true",
                   help="totals only, no listings")
    p.add_argument("--trace", action="store_true",
                   help="machine-readable TSV of the walk (for C-port diffing)")

    p = sub.add_parser("res", help="decode directory-space resources "
                                   "(types 9/10/11/13/14/15/16)")
    p.add_argument("file")
    p.add_argument("--type", type=int, default=None, help="only this type")
    p.add_argument("--max", type=int, default=None, dest="maxres")

    a = ap.parse_args()
    if a.cmd == "info":
        cmd_info(a.file)
    elif a.cmd == "extract":
        cmd_extract(a.file, a.outdir)
    elif a.cmd == "dir":
        cmd_dir(a.file, a.maxrecs)
    elif a.cmd == "res":
        cmd_res(a.file, a.type, a.maxres)
    else:
        cmd_dis(a.file, a.maxrecs, a.only_res, a.quiet, a.trace)
    return 0


if __name__ == "__main__":
    sys.exit(main())
