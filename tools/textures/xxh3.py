#!/usr/bin/env python3
"""Unseeded XXH3-64 (xxHash v0.8, stable output) in pure Python, standard library only.

PSXRecomp names HD texture replacements by XXH3-64 of native VRAM words (docs/DUCKSTATION_TEXTURE_FORMAT.md). The
installer cannot rely on a pip package, so this is a straight transcription of the reference algorithm
(runtime/third_party/xxhash.h, BSD-2-Clause, Yann Collet) for seed 0 and the default secret. Checked against the C
implementation by tests/test_textures.py.
"""
import struct

M = (1 << 64) - 1
P32_1, P32_2, P32_3 = 0x9E3779B1, 0x85EBCA77, 0xC2B2AE3D
P64_1, P64_2, P64_3 = 0x9E3779B185EBCA87, 0xC2B2AE3D27D4EB4F, 0x165667B19E3779F9
P64_4, P64_5 = 0x85EBCA77C2B2AE63, 0x27D4EB2F165667C5
MX1, MX2 = 0x165667919E3779F9, 0x9FB21C651E98DF25
SECRET = bytes.fromhex(
    "b8fe6c3923a44bbe7c01812cf721ad1cded46de9839097db7240a4a4b7b3671f"
    "cb79e64eccc0e578825ad07dccff7221b8084674f743248ee03590e6813a264c"
    "3c2852bb91c300cb88d0658b1b532ea371644897a20df94e3819ef46a9deacd8"
    "a8fa763fe39c343ff9dcbbc7c70b4f1d8a51e04bcdb45931c89f7ec9d9787364"
    "eac5ac8334d3ebc3c581a0fffa1363eb170ddd51b7f0da49d316552629d4689e"
    "2b16be587d47a1fc8ff8b8d17ad031ce45cb3a8f95160428afd7fbcabb4b407e")
SK = struct.unpack("<24Q", SECRET)  # secret as aligned 64-bit words (offsets 0, 8, ... 184)


def _u64(b, o):
    return struct.unpack_from("<Q", b, o)[0]


def _fold(a, b):
    p = a * b
    return (p & M) ^ (p >> 64)


def _avalanche(h):
    h ^= h >> 37
    h = (h * MX1) & M
    return h ^ (h >> 32)


def _mix16(b, o, so):
    return _fold(_u64(b, o) ^ _u64(SECRET, so), _u64(b, o + 8) ^ _u64(SECRET, so + 8))


def _rotl(x, r):
    return ((x << r) | (x >> (64 - r))) & M


def _long(b):
    n = len(b)
    acc = [P32_3, P64_1, P64_2, P64_3, P64_4, P32_2, P64_5, P32_1]
    stripes_per_block = (len(SECRET) - 64) // 8  # 16
    block = 64 * stripes_per_block
    nb_blocks = (n - 1) // block
    keys = [SK[i:i + 8] for i in range(stripes_per_block)]  # secret + 8*stripe, all 8-aligned
    scr = SK[16:24]  # secret + 192 - 64
    unpack = struct.Struct("<8Q").unpack_from

    def stripe(o, k):
        d = unpack(b, o)
        for i in range(8):
            v = d[i]
            x = v ^ k[i]
            acc[i ^ 1] += v
            acc[i] += (x & 0xFFFFFFFF) * (x >> 32)

    for blk in range(nb_blocks):
        base = blk * block
        for s in range(stripes_per_block):
            stripe(base + 64 * s, keys[s])
        for i in range(8):
            a = acc[i] & M
            a ^= a >> 47
            acc[i] = ((a ^ scr[i]) * P32_1) & M
    base = nb_blocks * block
    for s in range(((n - 1) - base) // 64):
        stripe(base + 64 * s, keys[s])
    last = struct.unpack_from("<8Q", SECRET, len(SECRET) - 64 - 7)  # unaligned final key
    stripe(n - 64, last)
    acc = [a & M for a in acc]
    r = (n * P64_1) & M
    for i in range(4):
        r += _fold(acc[2 * i] ^ _u64(SECRET, 11 + 16 * i), acc[2 * i + 1] ^ _u64(SECRET, 19 + 16 * i))
    return _avalanche(r & M)


def xxh3_64(b):
    """XXH3_64bits(b) with seed 0."""
    b = bytes(b)
    n = len(b)
    if n == 0:
        h = _u64(SECRET, 56) ^ _u64(SECRET, 64)
        h ^= h >> 33
        h = (h * P64_2) & M
        h ^= h >> 29
        h = (h * P64_3) & M
        return h ^ (h >> 32)
    if n <= 3:
        c = (b[0] << 16) | (b[n >> 1] << 24) | b[n - 1] | (n << 8)
        h = c ^ (struct.unpack_from("<I", SECRET, 0)[0] ^ struct.unpack_from("<I", SECRET, 4)[0])
        h ^= h >> 33
        h = (h * P64_2) & M
        h ^= h >> 29
        h = (h * P64_3) & M
        return h ^ (h >> 32)
    if n <= 8:
        i1 = struct.unpack_from("<I", b, 0)[0]
        i2 = struct.unpack_from("<I", b, n - 4)[0]
        h = ((i2 + (i1 << 32)) & M) ^ (_u64(SECRET, 8) ^ _u64(SECRET, 16))
        h ^= _rotl(h, 49) ^ _rotl(h, 24)
        h = (h * MX2) & M
        h ^= (h >> 35) + n
        h = (h * MX2) & M
        return h ^ (h >> 28)
    if n <= 16:
        lo = _u64(b, 0) ^ (_u64(SECRET, 24) ^ _u64(SECRET, 32))
        hi = _u64(b, n - 8) ^ (_u64(SECRET, 40) ^ _u64(SECRET, 48))
        swapped = int.from_bytes(lo.to_bytes(8, "little"), "big")
        return _avalanche((n + swapped + hi + _fold(lo, hi)) & M)
    if n <= 128:
        acc = (n * P64_1) & M
        if n > 32:
            if n > 64:
                if n > 96:
                    acc += _mix16(b, 48, 96) + _mix16(b, n - 64, 112)
                acc += _mix16(b, 32, 64) + _mix16(b, n - 48, 80)
            acc += _mix16(b, 16, 32) + _mix16(b, n - 32, 48)
        acc += _mix16(b, 0, 0) + _mix16(b, n - 16, 16)
        return _avalanche(acc & M)
    if n <= 240:
        acc = (n * P64_1) & M
        for i in range(8):
            acc += _mix16(b, 16 * i, 16 * i)
        end = _mix16(b, n - 16, 136 - 17)
        acc = _avalanche(acc & M)
        for i in range(8, n // 16):
            end += _mix16(b, 16 * i, 16 * (i - 8) + 3)
        return _avalanche((acc + end) & M)
    return _long(b)


if __name__ == "__main__":
    import sys
    data = open(sys.argv[1], "rb").read()
    o = int(sys.argv[2], 0) if len(sys.argv) > 2 else 0
    n = int(sys.argv[3], 0) if len(sys.argv) > 3 else len(data) - o
    print(f"{xxh3_64(data[o:o + n]):016X}")
