#!/usr/bin/env python3
"""List the game's task list from a main-RAM dump (KONGO_RAM_DUMP, see port/Kongo/src/kongo_fps.c). Dev tool (T022).

Task objects are 0x40 bytes in a pool at 0x800B7510 (128 slots). The executor (0x8001847C) walks the list from
*(*($gp+0x764)) following +0x14 until an object whose +0x14 is -1, and calls +0x08 when +0x20 == 1, else +0x00.
+0x28: 2 = being deleted; +0x38/+0x3C/+0x34: draw type / draw enabled / draw data.
    python ram_tasks.py dump.bin [dump2.bin ...]     (several dumps: tasks are compared side by side)
"""
import struct
import sys

GP = 0x800B6C5C          # $gp of SLPS_031.70 (set at 0x8001405C)
POOL, SLOTS = 0x800B7510, 128


class Ram:
    def __init__(self, path):
        self.b = open(path, "rb").read()
        if len(self.b) != 0x200000:
            raise SystemExit(f"{path}: expected 2 MiB, got {len(self.b)} bytes")

    def w(self, a):
        return struct.unpack_from("<I", self.b, a & 0x1FFFFC)[0]

    def h(self, a):
        return struct.unpack_from("<h", self.b, a & 0x1FFFFE)[0]


def tasks(ram):
    out = []
    t = ram.w(ram.w(GP + 0x764))
    for _ in range(SLOTS + 2):
        nxt = ram.w(t + 0x14)
        if nxt == 0xFFFFFFFF:
            break
        fn = ram.w(t + 0x08) if ram.w(t + 0x20) == 1 else ram.w(t + 0x00)
        out.append(dict(addr=t, fn=fn, f0=ram.w(t), f8=ram.w(t + 8), mode=ram.w(t + 0x20), state=ram.w(t + 0x28),
                        dtype=ram.w(t + 0x38), dact=ram.h(t + 0x3C), data=ram.w(t + 0x34)))
        t = nxt
    return out


def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 1
    for path in argv[1:]:
        ram = Ram(path)
        lst = tasks(ram)
        print(f"== {path}: {len(lst)} tasks")
        for k in lst:
            draw = f"draw type {k['dtype']} data {k['data']:08X}" if k["dact"] > 0 else ""
            print(f"  {k['addr']:08X} fn {k['fn']:08X} (+0 {k['f0']:08X} +8 {k['f8']:08X} mode {k['mode']}) "
                  f"state {k['state']} {draw}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
