#!/usr/bin/env python3
"""Minimal ISO9660 reader for a PS1 MODE2/2352 .bin (Form 1 user data). Standard library only.

    python iso9660.py DISC.bin              list every file (LBA, size, path)
    python iso9660.py DISC.bin PATH OUT     extract one file
"""
import sys

RAW, USER_OFF, USER = 2352, 24, 2048  # MODE2 Form 1: 12 sync + 4 header + 8 subheader


class Disc:
    def __init__(self, path):
        self.f = open(path, "rb")

    def sector(self, lba):
        self.f.seek(lba * RAW + USER_OFF)
        return self.f.read(USER)

    def read(self, lba, size):
        out = bytearray()
        while len(out) < size:
            out += self.sector(lba)
            lba += 1
        return bytes(out[:size])

    def pvd(self):
        s = self.sector(16)
        if s[1:6] != b"CD001":
            raise SystemExit("not an ISO9660 disc (no primary volume descriptor at sector 16)")
        return s

    def walk(self, lba=None, size=None, prefix=""):
        if lba is None:
            root = self.pvd()[156:156 + 34]
            lba, size = int.from_bytes(root[2:6], "little"), int.from_bytes(root[10:14], "little")
        data = self.read(lba, size)
        i = 0
        while i < len(data):
            n = data[i]
            if n == 0:
                i = (i // USER + 1) * USER
                continue
            rec = data[i:i + n]
            flba = int.from_bytes(rec[2:6], "little")
            fsize = int.from_bytes(rec[10:14], "little")
            flags = rec[25]
            name = rec[33:33 + rec[32]]
            i += n
            if name in (b"\x00", b"\x01"):
                continue
            nm = name.decode("ascii", "replace").split(";")[0]
            path = prefix + "/" + nm
            if flags & 2:
                yield from self.walk(flba, fsize, path)
            else:
                yield path, flba, fsize

    def find(self, path):
        want = path.upper().lstrip("/")
        for p, lba, size in self.walk():
            if p.upper().lstrip("/") == want:
                return lba, size
        raise SystemExit(f"{path}: not on the disc")


def main(argv):
    d = Disc(argv[1])
    if len(argv) == 2:
        for p, lba, size in d.walk():
            print(f"{lba:7d} {size:10d} {p}")
        return 0
    lba, size = d.find(argv[2])
    with open(argv[3], "wb") as f:
        f.write(d.read(lba, size))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
