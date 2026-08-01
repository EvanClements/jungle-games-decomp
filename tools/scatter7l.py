#!/usr/bin/env python3
"""7L scatter lists and the container's fixed-width LZW codec.

A resource's payload is not always one contiguous blob. It can be a
**scatter list**: a chain of `{u16 descriptor}{descriptor bytes}` records,
walked by JUNGR01 seg1 file offset `0x2B1C`. The descriptor splits as

    tag = word & 0xE000     len = word & 0x1FFF

    0x0000  plain bytes, copied with COPYHUGEBYTES (JUNGU01 ordinal 2)
    0x2000  the byte-run codec at 0x3044
    0x4000  LZW, type 0x10 -> out of the 9..12 clamp, so width 11
    0x6000  LZW, type 0x0B -> width 11
    0x8000  LZW, type 0x0C -> width 12
    0xE000  terminator; the list ends here

The LZW is textbook Welch (`func_0x00002e00`) with two engine specifics:
codes are a **fixed** width for the whole record -- `ctx+0x12` is written
once by the initializer `func_0x00024da8` and never touched by the decoder,
so there is no 9-bit-and-grow ramp -- and the bit packing is **MSB-first**
(verified instruction-for-instruction against `GetNextCode`). Code
`(1<<width)-1` is end-of-information; the dictionary starts at 256 and
stops growing when it reaches that sentinel.

Inside an LZW descriptor the bytes are one length-prefixed sub-record --
`{u16 n}{n bytes}`, `n == len-2` -- which is what the outer driver
`func_0x00002fca` walks.

Who uses this: type-1 sprite objects whose header flags are `0x0000`.
`RESEXPANDBITMAP`'s driver (`fcn.00000c78`) tests `header+9 & 0x80` and
sends the *clear* case here, not to the sprite RLE at `0xBC0` -- so the
flag selects a codec rather than marking "compressed", and a `0x0000`
sprite is LZW, not raw. Those are the 800x600 and 640x480 backgrounds,
28 of them across the 13 shipped containers.

Encoder chunking reproduces the shipped layout: the raw image is cut into
16000-byte blocks, each block emitted as records of at most 8191 raw bytes
(so 8191 + 7809), with a short final record for the remainder.
"""
import struct

TAG_PLAIN = 0x0000
TAG_RUNS = 0x2000
TAG_END = 0xE000
LZW_TAG_TYPE = {0x4000: 0x10, 0x6000: 0x0B, 0x8000: 0x0C}

BLOCK = 16000        # staging-buffer size the original encoder worked in
MAX_RECORD = 0x1FFF  # 13-bit descriptor length, also the raw cap per record


def lzw_width(type_code):
    """`func_0x00024da8` clamps its type argument to 9..12, else defaults 11."""
    return type_code if 9 <= type_code <= 12 else 11


def lzw_decode(data, width):
    """Fixed-width MSB-first LZW. Returns (output, bytes_consumed)."""
    eoi = (1 << width) - 1
    table = {i: bytes([i]) for i in range(256)}
    nxt = 0x100
    out = bytearray()
    acc = nbits = pos = 0
    prev = None
    while True:
        while nbits < width:
            if pos >= len(data):
                raise ValueError("LZW stream ended without EOI")
            acc = (acc << 8) | data[pos]
            pos += 1
            nbits += 8
        code = (acc >> (nbits - width)) & eoi
        nbits -= width
        acc &= (1 << nbits) - 1
        if code == eoi:
            return bytes(out), pos
        if code in table:
            s = table[code]
        elif prev is not None:
            s = prev + prev[:1]          # the KwKwK case
        else:
            raise ValueError(f"LZW first code {code} is not a literal")
        out += s
        if prev is not None and nxt < eoi:
            table[nxt] = prev + s[:1]
            nxt += 1
        prev = s


def lzw_encode(data, width):
    """Inverse of lzw_decode: greedy longest-match, same dictionary schedule.

    The decoder adds one entry per code after the first and freezes at the
    EOI sentinel, so the encoder must add and freeze at exactly the same
    points or the two dictionaries drift apart mid-stream."""
    eoi = (1 << width) - 1
    table = {bytes([i]): i for i in range(256)}
    nxt = 0x100
    out = bytearray()
    acc = nbits = 0

    def emit(code):
        nonlocal acc, nbits
        acc = (acc << width) | code
        nbits += width
        while nbits >= 8:
            out.append((acc >> (nbits - 8)) & 0xFF)
            nbits -= 8
            acc &= (1 << nbits) - 1

    cur = b""
    for byte in data:
        nxt_str = cur + bytes([byte])
        if nxt_str in table:
            cur = nxt_str
            continue
        emit(table[cur])
        if nxt < eoi:
            table[nxt_str] = nxt
            nxt += 1
        cur = bytes([byte])
    if cur:
        emit(table[cur])
    emit(eoi)
    # Final flush. The original writes ceil((total_bits + 4) / 8) bytes, i.e.
    # it behaves as though 4 bits were always still pending -- so a stream
    # that ends byte-aligned still gets a trailing 0, and one with 5..7 bits
    # left over gets two bytes rather than one. Measured over all 1,470
    # shipped records, no exception. The reader has already stopped at EOI,
    # so these bytes are padding; matching them is what makes the encoder
    # byte-exact rather than merely legal.
    if nbits:
        out.append((acc << (8 - nbits)) & 0xFF)
    if nbits == 0 or nbits >= 5:
        out.append(0)
    return bytes(out)


def runs_decode(data):
    """The `0x3044` byte-run codec, for `0x2000`-tagged descriptors.

    Opcode c: 1..200 = fill run of c; 201..255 = literal run of c-200;
    0 = read int16 v, negative -> literal run of |v|, else fill run of v.
    No shipped type-1 resource uses this tag, so it is decode-only."""
    out = bytearray()
    i = 0
    while i < len(data):
        c = data[i]
        i += 1
        if c == 0:
            v = struct.unpack_from("<h", data, i)[0]
            i += 2
            if v < 0:
                out += data[i:i - v]
                i += -v
            else:
                out += bytes([data[i]]) * v
                i += 1
        elif c <= 200:
            out += bytes([data[i]]) * c
            i += 1
        else:
            n = c - 200
            out += data[i:i + n]
            i += n
    return bytes(out)


def scatter_extent(blob, start=0):
    """Byte length of the scatter list at blob[start:], terminator included."""
    p = start
    while p + 2 <= len(blob):
        word = struct.unpack_from("<H", blob, p)[0]
        p += 2
        if word & 0xE000 == TAG_END:
            return p - start
        p += word & 0x1FFF
    raise ValueError("scatter list has no terminator")


def decode_scatter(blob, start=0, want=None):
    """Walk the scatter list at blob[start:] and return the bytes it describes.

    `want` is the expected output size; the engine gets it from the caller
    (for a sprite, dest_stride * count) and uses it to decide whether the
    list satisfied the request."""
    out = bytearray()
    p = start
    while p + 2 <= len(blob):
        word = struct.unpack_from("<H", blob, p)[0]
        tag, n = word & 0xE000, word & 0x1FFF
        p += 2
        if tag == TAG_END:
            break
        chunk = blob[p:p + n]
        if len(chunk) != n:
            raise ValueError(f"descriptor at {p - 2} runs past the resource")
        p += n
        if tag in LZW_TAG_TYPE:
            sub = struct.unpack_from("<H", chunk, 0)[0]
            if sub != n - 2:
                raise ValueError(f"sub-record length {sub} != {n - 2}")
            out += lzw_decode(chunk[2:], lzw_width(LZW_TAG_TYPE[tag]))[0]
        elif tag == TAG_PLAIN:
            out += chunk
        elif tag == TAG_RUNS:
            out += runs_decode(chunk)
        else:
            raise ValueError(f"unsupported scatter tag {tag:#06x}")
    else:
        raise ValueError("scatter list has no terminator")
    if want is not None and len(out) != want:
        raise ValueError(f"scatter list yielded {len(out)} bytes, wanted {want}")
    return bytes(out)


def encode_scatter(raw, tag=0x6000):
    """Inverse of decode_scatter, reproducing the original's record layout.

    Blocks of BLOCK raw bytes, each cut into records of at most MAX_RECORD
    raw bytes, then the 0xE000 terminator. A record that fails to compress
    below the 13-bit descriptor limit falls back to a plain 0x0000 copy."""
    width = lzw_width(LZW_TAG_TYPE[tag])
    out = bytearray()
    for base in range(0, len(raw), BLOCK):
        block = raw[base:base + BLOCK]
        for off in range(0, len(block), MAX_RECORD):
            part = block[off:off + MAX_RECORD]
            body = lzw_encode(part, width)
            if len(body) + 2 <= MAX_RECORD:
                out += struct.pack("<HH", tag | (len(body) + 2), len(body))
                out += body
            else:
                out += struct.pack("<H", TAG_PLAIN | len(part)) + part
    out += struct.pack("<H", TAG_END)
    return bytes(out)
