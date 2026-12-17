#!/usr/bin/env python3
"""Run the game's own fusion code (MIPS, in Unicorn) and compare it with engine.js.

    python validate.py DISC.bin DATA.json [TRIPLES]     needs `pip install unicorn` and node on PATH
"""
import json
import pathlib
import random
import struct
import subprocess
import sys

from unicorn import UC_ARCH_MIPS, UC_HOOK_CODE, UC_MODE_LITTLE_ENDIAN, UC_MODE_MIPS32, Uc
from unicorn.mips_const import UC_MIPS_REG_29, UC_MIPS_REG_2, UC_MIPS_REG_28, UC_MIPS_REG_31, UC_MIPS_REG_4
from unicorn.mips_const import UC_MIPS_REG_PC

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "disc"))
from iso9660 import Disc  # noqa: E402

FLAGS = [28, 71, 119, 197, 201, 202, 208]
TWO, THREE, RAND, FLAG = 0x8011CE7C, 0x8011D68C, 0x8004E780, 0x8004C06C
ARR, STACK, STOP = 0x801F0000, 0x801FF000, 0x801E0000


class Game:
    def __init__(self, disc):
        d = Disc(disc)
        f = {p.rsplit("/", 1)[-1]: (a, n) for p, a, n in d.walk()}
        exe, data = d.read(*f["SLPS_031.70"]), d.read(*f["DATA.BIN"])
        self.u = u = Uc(UC_ARCH_MIPS, UC_MODE_MIPS32 | UC_MODE_LITTLE_ENDIAN)
        u.mem_map(0, 0x200000)                  # KSEG0 is physical memory + 0x80000000
        u.mem_write(0x10000, exe[0x800:])
        u.mem_write(0x117790, data[0x18000:0x20800])
        self.gp = 0x80110000                         # any free spot: the code only reads the demon table's pointer
        u.mem_write(0x110000 + 0x644, struct.pack("<I", 0x800A5EDC))
        self.rand, self.have = [0], 0
        u.hook_add(UC_HOOK_CODE, self.on_rand, begin=RAND, end=RAND)
        u.hook_add(UC_HOOK_CODE, self.on_flag, begin=FLAG, end=FLAG)

    def ret(self, v):
        self.u.reg_write(UC_MIPS_REG_2, v)
        self.u.reg_write(UC_MIPS_REG_PC, self.u.reg_read(UC_MIPS_REG_31))

    def on_rand(self, *_):
        self.ret(self.rand[self.i % len(self.rand)])
        self.i += 1

    def on_flag(self, *_):
        f = self.u.reg_read(UC_MIPS_REG_4)
        self.ret(1 if f in FLAGS and self.have >> FLAGS.index(f) & 1 else 0)

    def fuse(self, ids, rand=(0,), have=0x7F):
        self.rand, self.have, self.i = rand, have, 0
        u = self.u
        u.mem_write(ARR & 0x1FFFFF, struct.pack("<3i", *(list(ids) + [-1])[:3]) + bytes(12))
        for r, v in ((UC_MIPS_REG_4, ARR), (UC_MIPS_REG_29, STACK), (UC_MIPS_REG_28, self.gp), (UC_MIPS_REG_31, STOP)):
            u.reg_write(r, v)
        u.emu_start(TWO if len(ids) == 2 else THREE, STOP)
        return struct.unpack("<i", u.mem_read((ARR & 0x1FFFFF) + 16, 4))[0]


NODE = r"""
const fs=require("fs"),{makeEngine}=require(process.argv[1]);
const E=makeEngine(JSON.parse(fs.readFileSync(process.argv[2],"utf8")));
const out=JSON.parse(fs.readFileSync(0,"utf8")).map(([ids,rand,have])=>{
  let i=0; const opt={have,rand:()=>rand[i++%rand.length]};
  return ids.length===2?E.two(ids[0],ids[1],opt):E.three(ids[0],ids[1],ids[2],opt)});
process.stdout.write(JSON.stringify(out));
"""


def main(disc, data, triples=200000):
    g = Game(disc)
    dem = {e["id"]: e for e in json.loads(pathlib.Path(data).read_text(encoding="utf8"))["demons"]}
    ids = [i for i, e in dem.items() if i < 255]
    rnd = random.Random(1)
    cases = [([a, b], [rnd.randrange(256)], 0x7F) for a in ids for b in ids if a != b]
    cases += [([a, b], [rnd.randrange(256)], rnd.randrange(128)) for a in ids for b in ids if a != b]
    cases += [([308, a], [0], 0x7F) for a in ids]
    n2 = len(cases)
    el = list(range(62, 70))
    cases += [([a, b, c], [0], 0x7F) for a in el for b in el for c in el if len({a, b, c}) == 3]
    cases += [([a, b, c], [0], 0x7F) for a in el for b in el if a != b for c in ids if c not in (a, b)]
    cases += [([35, 36, 37], [0], h) for h in range(128)]
    undead = [i for i in ids if dem[i]["race"] == 33]
    cases += [([a, b, c], [0], 0x7F) for a in undead for b in undead for c in undead if len({a, b, c}) == 3]
    dark = [i for i in ids if dem[i]["race"] >= 25]             # equal levels: the pick order decides
    for a in dark:
        for b in dark:
            if a != b and dem[a]["lvl"] == dem[b]["lvl"]:
                cases += [(t, [0], 0x7F) for e in el for t in ([a, b, e], [a, e, b], [e, a, b])]
    for _ in range(int(triples)):
        pool = rnd.choice((ids, ids, ids, [i for i in ids if dem[i]["race"] < 22]))
        t = rnd.sample(pool, 3)
        cases.append((t, [rnd.randrange(256) for _ in range(7)] + [100], rnd.choice((0x7F, 0x7F, rnd.randrange(128)))))
    js = json.loads(subprocess.run(["node", "-e", NODE, str(HERE / "engine.js"), str(pathlib.Path(data).resolve())],
                                   input=json.dumps(cases), capture_output=True, text=True, check=True).stdout)
    bad = []
    for c, r in zip(cases, js):
        try:
            q = g.fuse(*c)
        except Exception as e:  # noqa: BLE001
            q = f"{e} at {g.u.reg_read(UC_MIPS_REG_PC):08x}"
        if q != r:
            bad.append((c, q, r))
    for (i, rand, have), q, r in bad[:25]:
        print("DIFF", [f"{dem[x]['game'] if x in dem else x}/{dem[x]['race'] if x in dem else ''}/{dem[x]['lvl'] if x in dem else ''}"
                       for x in i], i, f"have={have:#x} rand={rand} game={q} engine={r}")
    print(f"{n2} pairs and {len(cases) - n2} triples checked against the game's code: {len(bad)} differences")
    return 1 if bad else 0


if __name__ == "__main__":
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    sys.exit(main(*sys.argv[1:]))
