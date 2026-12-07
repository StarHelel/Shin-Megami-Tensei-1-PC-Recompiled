#!/usr/bin/env python3
"""Compare how fast RAM counters move at 30 and at 60 FPS (T022). Dev tool.

Takes two per-pass RAM sequences (KONGO_RAM_SEQ, see port/Kongo/src/kongo_fps.c) of the same scene: one recorded with
KONGO_FPS=30 (one pass = one game step, 30 per second) and one with the 60 mode (60 passes per second). For every
aligned 16-bit value that drifts in one direction (counters, angles, animation frames), the speed per second is
median non-zero step x share of passes that move x passes per second. Values whose speed differs between the two
recordings (a counter still counting game steps in a converted scene runs at 2x) are printed. Wraps are ignored by
the median; values that only flip back and forth (double-buffer indices) are skipped. With --osc, values that swing
back and forth over several passes (pulsing glows, blinking) are compared by direction reversals per second instead.
    python ram_speed.py <seq dir @30> <seq dir @60> [--range LO-HI] [--min-share 0.25]
"""
import argparse
import glob
import os
import struct
from statistics import median


def load(d, lo, hi):
    files = sorted(glob.glob(os.path.join(d, "seq_*.bin")))
    fmt = "<%dh" % ((hi - lo) // 2)
    return [struct.unpack_from(fmt, open(f, "rb").read(), lo) for f in files]


def reversals(frames, rate, min_share):
    out = {}
    n = len(frames[0])
    passes = len(frames) - 1
    for i in range(n):
        nz = []
        for a, b in zip(frames, frames[1:]):
            v = (b[i] - a[i]) & 0xFFFF
            v = v - 0x10000 if v >= 0x8000 else v
            if v:
                nz.append(v)
        if len(nz) < max(3, min_share * passes):
            continue
        rev = sum(1 for x, y in zip(nz, nz[1:]) if (x > 0) != (y > 0))
        if rev < 2 or rev >= len(nz) - 1:
            continue  # drifting, or flipping on every change (buffer index)
        out[i] = (rev / passes * rate, len(nz) / passes)
    return out


def speeds(frames, rate, min_share):
    out = {}
    n = len(frames[0])
    passes = len(frames) - 1
    for i in range(n):
        d = []
        for a, b in zip(frames, frames[1:]):
            v = (b[i] - a[i]) & 0xFFFF
            d.append(v - 0x10000 if v >= 0x8000 else v)
        nz = [v for v in d if v]
        if len(nz) < max(3, min_share * passes):
            continue
        pos = sum(1 for v in nz if v > 0)
        if max(pos, len(nz) - pos) < 0.75 * len(nz):
            continue  # flips back and forth: not a drifting counter
        m = median(nz)
        out[i] = (m * len(nz) / passes * rate, m, len(nz) / passes)
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("seq30")
    ap.add_argument("seq60")
    ap.add_argument("--range", default="80010000-80200000")
    ap.add_argument("--min-share", type=float, default=0.25)
    ap.add_argument("--osc", action="store_true")
    a = ap.parse_args()
    lo, hi = (int(x, 16) & 0x1FFFFF for x in a.range.split("-"))
    hi = hi or 0x200000
    if a.osc:
        f30, f60 = load(a.seq30, lo, hi), load(a.seq60, lo, hi)
        r30, r60 = reversals(f30, 30, a.min_share), reversals(f60, 60, a.min_share)
        bad = 0
        for i in sorted(set(r30) | set(r60)):
            v30, v60 = r30.get(i), r60.get(i)
            if v30 and v60 and 0.7 <= v60[0] / v30[0] <= 1.4:
                continue
            bad += 1
            fmt = lambda v: "-" if not v else f"{v[0]:6.1f} reversals/s (moves {v[1]:.2f})"
            print(f"{0x80000000 + lo + 2 * i:08X}  @30 {fmt(v30):32s}  @60 {fmt(v60)}")
        print(f"{bad} oscillating values differ ({len(r30)} @30, {len(r60)} @60)")
        return
    s30 = speeds(load(a.seq30, lo, hi), 30, a.min_share)
    s60 = speeds(load(a.seq60, lo, hi), 60, a.min_share)
    bad = 0
    for i in sorted(set(s30) | set(s60)):
        v30, v60 = s30.get(i), s60.get(i)
        sp30 = v30[0] if v30 else 0.0
        sp60 = v60[0] if v60 else 0.0
        if sp30 and sp60 and 0.8 <= sp60 / sp30 <= 1.25:
            continue
        bad += 1
        fmt = lambda v: "-" if not v else f"{v[0]:9.1f}/s (step {v[1]:g}, moves {v[2]:.2f})"
        print(f"{0x80000000 + lo + 2 * i:08X}  @30 {fmt(v30):38s}  @60 {fmt(v60)}")
    print(f"{bad} values move at a different speed ({len(s30)} drifting @30, {len(s60)} @60)")


if __name__ == "__main__":
    main()
