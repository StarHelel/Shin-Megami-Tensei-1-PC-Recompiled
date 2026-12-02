#!/usr/bin/env python3
"""Apply an xdelta3 (VCDIFF, RFC 3284) patch. Standard library only.

Supports what xdelta3 3.x writes: the application header, the Adler-32 window checksum
extension and LZMA secondary compression (an .xz stream per section). DJW/FGK secondary
compressors and custom code tables are refused (Constitution art. VI: fail loudly).

    python xdelta.py SOURCE PATCH OUTPUT
"""
import lzma
import sys
import zlib

VCD_SOURCE, VCD_TARGET, VCD_ADLER32 = 0x01, 0x02, 0x04
NOOP, ADD, RUN, COPY = 0, 1, 2, 3
NEAR, SAME = 4, 3


class PatchError(Exception):
    pass


def default_code_table():
    """RFC 3284 section 5.6: 256 entries of (type1, size1, mode1, type2, size2, mode2)."""
    t = [(RUN, 0, 0, NOOP, 0, 0)]
    t += [(ADD, s, 0, NOOP, 0, 0) for s in range(0, 18)]
    for mode in range(9):
        t.append((COPY, 0, mode, NOOP, 0, 0))
        t += [(COPY, s, mode, NOOP, 0, 0) for s in range(4, 19)]
    for mode in range(6):
        for add in range(1, 5):
            t += [(ADD, add, 0, COPY, cs, mode) for cs in range(4, 7)]
    for mode in range(6, 9):
        t += [(ADD, add, 0, COPY, 4, mode) for add in range(1, 5)]
    t += [(COPY, 4, mode, ADD, 1, 0) for mode in range(9)]
    assert len(t) == 256
    return t


CODE_TABLE = default_code_table()


class Reader:
    def __init__(self, data, pos=0):
        self.d, self.p = data, pos

    def byte(self):
        if self.p >= len(self.d):
            raise PatchError("unexpected end of data")
        b = self.d[self.p]
        self.p += 1
        return b

    def varint(self):
        v = 0
        for _ in range(10):
            b = self.byte()
            v = (v << 7) | (b & 0x7F)
            if not b & 0x80:
                return v
        raise PatchError("integer too long")

    def take(self, n):
        if self.p + n > len(self.d):
            raise PatchError("section runs past the end of the patch")
        s = self.d[self.p:self.p + n]
        self.p += n
        return s


XZ_MAGIC = b"\xFD7zXZ\x00"


def decompress_section(section, secondary, streams, kind):
    """xdelta3 stores a compressed section as varint(decoded size) + compressor output.

    Its LZMA coder flushes (LZMA_SYNC_FLUSH) instead of ending the .xz stream, and keeps one
    stream per section kind (data/inst/addr) alive across windows: a section that starts
    with the .xz magic opens a new stream, any other continues the previous one."""
    r = Reader(section)
    size = r.varint()
    if secondary != 2:
        raise PatchError(f"secondary compressor {secondary} not supported (only LZMA)")
    body = section[r.p:]
    if body.startswith(XZ_MAGIC) or kind not in streams:
        streams[kind] = lzma.LZMADecompressor(format=lzma.FORMAT_XZ)
    out = streams[kind].decompress(body)
    if len(out) != size:
        raise PatchError("secondary section has the wrong size")
    return out


def apply(source: bytes, patch: bytes) -> bytes:
    r = Reader(patch)
    if r.take(4) != b"\xD6\xC3\xC4\x00":
        raise PatchError("not a VCDIFF file")
    hdr = r.byte()
    secondary = 0
    if hdr & 0x01:
        secondary = r.byte()
    if hdr & 0x02:
        raise PatchError("custom code tables are not supported")
    if hdr & 0x04:
        r.take(r.varint())  # application header (file names), unused
    out = bytearray()
    streams = {}
    while r.p < len(patch):
        win = r.byte()
        seg = b""
        if win & (VCD_SOURCE | VCD_TARGET):
            seg_len, seg_pos = r.varint(), r.varint()
            base = source if win & VCD_SOURCE else out
            if seg_pos + seg_len > len(base):
                raise PatchError("source segment out of range (wrong source file?)")
            seg = bytes(base[seg_pos:seg_pos + seg_len])
        r.varint()  # length of the delta encoding
        tlen = r.varint()
        comp = r.byte()
        dlen, ilen, alen = r.varint(), r.varint(), r.varint()
        cksum = int.from_bytes(r.take(4), "big") if win & VCD_ADLER32 else None
        data, inst, addr = r.take(dlen), r.take(ilen), r.take(alen)
        if comp & 1:
            data = decompress_section(data, secondary, streams, "data")
        if comp & 2:
            inst = decompress_section(inst, secondary, streams, "inst")
        if comp & 4:
            addr = decompress_section(addr, secondary, streams, "addr")
        target = decode_window(seg, tlen, data, inst, addr)
        if cksum is not None and zlib.adler32(target) & 0xFFFFFFFF != cksum:
            raise PatchError(f"checksum mismatch in window at output offset {len(out)} (wrong source file?)")
        out += target
    return bytes(out)


def decode_window(seg, tlen, data, inst, addr):
    near, same, nslot = [0] * NEAR, [0] * (SAME * 256), 0
    dr, ir, ar = Reader(data), Reader(inst), Reader(addr)
    t = bytearray()
    slen = len(seg)
    while ir.p < len(inst):
        code = CODE_TABLE[ir.byte()]
        for typ, size, mode in ((code[0], code[1], code[2]), (code[3], code[4], code[5])):
            if typ == NOOP:
                continue
            if size == 0:
                size = ir.varint()
            if typ == ADD:
                t += dr.take(size)
            elif typ == RUN:
                t += bytes([dr.byte()]) * size
            else:
                here = slen + len(t)
                if mode == 0:
                    a = ar.varint()
                elif mode == 1:
                    a = here - ar.varint()
                elif mode < 2 + NEAR:
                    a = near[mode - 2] + ar.varint()
                else:
                    a = same[(mode - 2 - NEAR) * 256 + ar.byte()]
                near[nslot] = a
                nslot = (nslot + 1) % NEAR
                same[a % (SAME * 256)] = a
                if a + size <= slen:
                    t += seg[a:a + size]
                else:
                    for i in range(size):  # may overlap the bytes being written
                        p = a + i
                        t.append(seg[p] if p < slen else t[p - slen])
    if len(t) != tlen:
        raise PatchError("window decoded to the wrong length")
    return t


def main(argv):
    if len(argv) != 4:
        print(__doc__)
        return 2
    with open(argv[1], "rb") as f:
        src = f.read()
    with open(argv[2], "rb") as f:
        patch = f.read()
    try:
        out = apply(src, patch)
    except PatchError as e:
        print(f"xdelta: {e}", file=sys.stderr)
        return 1
    with open(argv[3], "wb") as f:
        f.write(out)
    print(f"xdelta: wrote {len(out)} bytes")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
