"""Unit tests for tools/disc/xdelta.py without game data (Constitution art. V.1)."""
import lzma
import os
import sys
import unittest
import zlib

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "tools", "disc"))
import xdelta  # noqa: E402


def varint(n):
    out = [n & 0x7F]
    n >>= 7
    while n:
        out.append(0x80 | (n & 0x7F))
        n >>= 7
    return bytes(reversed(out))


def window(source_len, target, data, inst, addr, comp=0, adler=True):
    w = bytes([0x01 | (0x04 if adler else 0)]) + varint(source_len) + varint(0)
    body = varint(len(target)) + bytes([comp]) + varint(len(data)) + varint(len(inst)) + varint(len(addr))
    if adler:
        body += zlib.adler32(target).to_bytes(4, "big")
    body += data + inst + addr
    return w + varint(len(body)) + body


class XdeltaTest(unittest.TestCase):
    SRC = b"HELLO WORLD, THIS IS THE SOURCE"

    def test_add_copy_run(self):
        target = b"HELLO" + b"!!" + b"zzzz" + b"WORLD"
        t = xdelta.CODE_TABLE  # instruction codes are looked up, not hard-coded
        copy5 = t.index((xdelta.COPY, 5, 0, xdelta.NOOP, 0, 0))
        add2 = t.index((xdelta.ADD, 2, 0, xdelta.NOOP, 0, 0))
        run = 0
        inst = bytes([copy5, add2, run]) + varint(4) + bytes([copy5])
        data = b"!!" + b"z"
        addr = varint(0) + varint(6)
        patch = b"\xD6\xC3\xC4\x00\x00" + window(len(self.SRC), target, data, inst, addr)
        self.assertEqual(xdelta.apply(self.SRC, patch), target)

    def test_overlapping_copy_from_target(self):
        target = b"ab" * 5
        t = xdelta.CODE_TABLE
        add2 = t.index((xdelta.ADD, 2, 0, xdelta.NOOP, 0, 0))
        copy8 = t.index((xdelta.COPY, 8, 0, xdelta.NOOP, 0, 0))
        inst = bytes([add2, copy8])
        patch = b"\xD6\xC3\xC4\x00\x00" + window(len(self.SRC), target, b"ab", inst, varint(len(self.SRC)))
        self.assertEqual(xdelta.apply(self.SRC, patch), target)

    def test_lzma_secondary(self):
        target = b"Q" * 40
        add0 = xdelta.CODE_TABLE.index((xdelta.ADD, 0, 0, xdelta.NOOP, 0, 0))
        inst = bytes([add0]) + varint(40)
        raw = b"Q" * 40
        comp = varint(len(raw)) + lzma.compress(raw, format=lzma.FORMAT_XZ, check=lzma.CHECK_NONE)
        patch = b"\xD6\xC3\xC4\x00\x01\x02" + window(len(self.SRC), target, comp, inst, b"", comp=1)
        self.assertEqual(xdelta.apply(self.SRC, patch), target)

    def test_bad_checksum_fails_loudly(self):
        add0 = xdelta.CODE_TABLE.index((xdelta.ADD, 0, 0, xdelta.NOOP, 0, 0))
        w = bytearray(window(len(self.SRC), b"abc", b"abc", bytes([add0]) + varint(3), b""))
        w[-(3 + 2 + 4)] ^= 0xFF  # corrupt the Adler-32
        with self.assertRaises(xdelta.PatchError):
            xdelta.apply(self.SRC, b"\xD6\xC3\xC4\x00\x00" + bytes(w))

    def test_not_vcdiff(self):
        with self.assertRaises(xdelta.PatchError):
            xdelta.apply(b"", b"PK\x03\x04")


if __name__ == "__main__":
    unittest.main()
