#!/usr/bin/env python3
"""Find RAM values that move like a motion variable across a per-step RAM sequence (KONGO_RAM_SEQ). Dev tool (T022).

For every aligned 16-bit (and 32-bit) value, the per-step deltas are computed; candidates change on many steps with a
small set of step sizes (a fixed speed). Prints address, the distinct deltas and the delta sequence.
    python ram_diff.py <dir with seq_NNN.bin> [--min-moves N] [--max-distinct K] [--range LO-HI]
"""
import argparse
import glob
import os
import struct
from collections import Counter


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("dir")
    ap.add_argument("--min-moves", type=int, default=20)
    ap.add_argument("--max-distinct", type=int, default=4)
    ap.add_argument("--range", default="80010000-80200000")
    ap.add_argument("--width", type=int, default=2, choices=(2, 4))
    a = ap.parse_args()
    files = sorted(glob.glob(os.path.join(a.dir, "seq_*.bin")))
    lo, hi = (int(x, 16) & 0x1FFFFF for x in a.range.split("-"))
    hi = hi or 0x200000
    fmt = "<%d%s" % ((hi - lo) // a.width, "h" if a.width == 2 else "i")
    mod = 1 << (8 * a.width)
    frames = [struct.unpack_from(fmt, open(f, "rb").read(), lo) for f in files]
    n = len(frames[0])
    rows = []
    for i in range(n):
        seq = [fr[i] for fr in frames]
        d = []
        for x, y in zip(seq, seq[1:]):
            v = (y - x) % mod
            d.append(v - mod if v >= mod // 2 else v)
        moves = sum(1 for v in d if v)
        if moves < a.min_moves:
            continue
        c = Counter(v for v in d if v)
        if len(c) > a.max_distinct:
            continue
        rows.append((moves, 0x80000000 + lo + i * a.width, c, d))
    rows.sort(key=lambda r: -r[0])
    for moves, addr, c, d in rows[:60]:
        print(f"{addr:08X} moves {moves:3d} deltas {dict(c)}  seq {' '.join(str(v) for v in d[:40])}")
    print(f"{len(rows)} candidates, {len(files)} steps")


if __name__ == "__main__":
    main()
