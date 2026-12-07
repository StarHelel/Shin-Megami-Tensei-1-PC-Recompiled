#!/usr/bin/env python3
"""Recover the palettes the game builds at run time (dialogue text, menus) from a texture dump.

The pack names a 4/8-bit texture by its pixels AND its palette. The palettes stored in a TIM are known from the disc,
but the game draws its text with small palettes it makes in code (e.g. P0-2: transparent, letter, shadow), so those
draws never match. A dump (mods/state.toml dump = "true") names every drawn texture; for a dumped texture whose
pixels are on the disc but whose palette is not, this rebuilds the palette words from the dumped colours
(5-to-8-bit expansion is one-to-one; the STP bit is tried both ways) and keeps it only if it reproduces the
dumped palette hash. As in PSXRecomp's runtime (and the pinned DuckStation), a range Pmin-max hashes the FIRST
max-min+1 CLUT words, from index 0; words the dumped area does not show are tried from the TIM's own CLUT rows and 0. Result: tools/textures/runtime_palettes.json, read by extract.py.

    python tools/dev/find_palettes.py <disc .bin> <dumps folder> [more dumps folders...]
"""
import itertools
import json
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "tools", "textures"))
import extract  # noqa: E402
from xxh3 import xxh3_64  # noqa: E402

OUT = os.path.join(ROOT, "tools", "textures", "runtime_palettes.json")
INV5 = {extract.c5to8(c): c for c in range(32)}


def rgba(path):
    r = subprocess.run(["ffmpeg", "-v", "error", "-i", path, "-f", "rawvideo", "-pix_fmt", "rgba", "-"],
                       stdout=subprocess.PIPE, check=True)
    return r.stdout


def parse(name):
    """texupload-[ST]P4-<tex>-<pal>-<w>x<h>-<ox>-<oy>-<tw>x<th>-P<min>-<max> -> dict, or None for other kinds."""
    p = name.split("-")
    if len(p) != 10 or p[0] != "texupload" or p[1] not in ("P4", "P8", "STP4", "STP8"):
        return None
    tw, th = map(int, p[7].split("x"))
    lo, hi = int(p[8][1:]), int(p[9])
    return {"st": p[1].startswith("ST"), "depth": 0 if p[1].endswith("4") else 1, "tex": p[2], "pal": p[3],
            "ox": int(p[5]), "oy": int(p[6]), "tw": tw, "th": th, "lo": lo, "hi": hi}


def main(argv):
    if len(argv) < 3:
        print(__doc__)
        return 2
    disc = extract.Disc(argv[1])
    tims, known, rows = {}, set(), {}
    for _, found, _ in extract.disc_tims(disc):
        for _, (_, fl, clut, rect, pix) in found:
            h = f"{extract.xxh3_64(pix):016X}"
            tims.setdefault(h, (fl, rect, pix))
            if clut:
                n = 16 if (fl & 3) == 0 else 256
                cw = clut[2] * clut[3]
                words = [int.from_bytes(clut[4][2 * k:2 * k + 2], "little") for k in range(cw)]
                rows.setdefault(h, set()).update(tuple(words[k:k + n]) for k in range(0, cw - n + 1, n))
            for name, _ in extract.names_for(fl, clut, rect, pix):
                known.add(name.split("-")[3])
    table = []
    if os.path.exists(OUT):
        with open(OUT, encoding="utf-8") as f:
            table = json.load(f)["palettes"]
    have = {(e["texture"], e["min"], e["max"], tuple(e["words"])) for e in table}
    added = failed = 0
    for folder in argv[2:]:
        for fn in sorted(os.listdir(folder)):
            d = parse(fn[:-4]) if fn.endswith(".png") else None
            if not d or d["tex"] not in tims or d["pal"] in known:
                continue
            n = d["hi"] - d["lo"] + 1
            prefix = [r for r in rows.get(d["tex"], ())
                      if f"{xxh3_64(b''.join(v.to_bytes(2, 'little') for v in r[:n])):016X}" == d["pal"]]
            if prefix:
                # A TIM CLUT row seen through a reduced range. 8-bit surfaces (walls) keep the TIM's whole row in VRAM,
                # so the pack's full entry already serves them; 4-bit text/UI sit on a CLUT the game fills itself
                # (only its first colours are the TIM's), so they need this reduced-range entry.
                if d["depth"] == 1:
                    continue
                key = (d["tex"], d["lo"], d["hi"], tuple(prefix[0][:d["hi"] + 1]))
                if key not in have:
                    have.add(key)
                    table.append({"texture": d["tex"], "min": d["lo"], "max": d["hi"], "words": list(key[3])})
                    added += 1
                continue
            fl, rect, pix = tims[d["tex"]]
            w = rect[2]
            idx = extract.texels(pix, w, rect[3], fl & 3)
            texw = w * (4 if d["depth"] == 0 else 2)
            img = rgba(os.path.join(folder, fn))
            colours = {}
            for y in range(d["th"]):
                for x in range(d["tw"]):
                    i = idx[(d["oy"] + y) * texw + d["ox"] + x]
                    k = 4 * (y * d["tw"] + x)
                    colours.setdefault(i, tuple(img[k:k + 4]))
            def options(i):
                c = colours.get(i)
                if c is None:  # not drawn here: what the TIM's CLUT rows hold, or black/transparent
                    return tuple(sorted({0} | {r[i] for r in rows.get(d["tex"], ()) if i < len(r)}))
                r, g, b, a = c
                if a == 0 and not (d["st"] and (r or g or b)):
                    return (0,)
                base = INV5[r] | INV5[g] << 5 | INV5[b] << 10
                if d["st"]:
                    return (base | 0x8000,) if a <= 242 else (base,)
                return (base, base | 0x8000)

            hashed = d["hi"] - d["lo"] + 1
            choices = [options(i) for i in range(hashed)]
            ok = None
            if all(choices) and 1 <= len(list(itertools.islice(itertools.product(*choices), 4097))) <= 4096:
                for combo in itertools.product(*choices):
                    data = b"".join(v.to_bytes(2, "little") for v in combo)
                    if f"{xxh3_64(data):016X}" == d["pal"]:
                        ok = list(combo)
                        break
            if ok is not None:  # the drawn indices past the hashed words: their colours (STP bit as in the dump)
                for i in range(hashed, d["hi"] + 1):
                    if i not in colours:
                        ok = None
                        break
                    ok.append(options(i)[0])
            if ok is None:
                failed += 1
                print(f"  sem paleta: {fn} (índices sem cor no dump ou hash diferente)")
                continue
            key = (d["tex"], d["lo"], d["hi"], tuple(ok))
            if key not in have:
                have.add(key)
                table.append({"texture": d["tex"], "min": d["lo"], "max": d["hi"], "words": ok})
                added += 1
    table.sort(key=lambda e: (e["texture"], e["min"], e["max"], e["words"]))
    with open(OUT, "w", encoding="utf-8", newline="\n") as f:
        json.dump({"_comment": "Palettes the game builds in code (dialogue/menu text), recovered from texture dumps "
                               "by tools/dev/find_palettes.py; extract.py names the disc textures with them too.",
                   "palettes": table}, f, indent=1)
        f.write("\n")
    print(f"{added} paletas novas, {failed} sem solução, {len(table)} no total -> {OUT}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
