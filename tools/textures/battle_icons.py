#!/usr/bin/env python3
"""T070: new humanoid battle icons (user 2026-12-07).

The interface sheet (DATA.BIN TIM at VRAM 704,256, 4-bit, CLUT row 480) holds the status icons the battle screen and
the party panel draw (sprite ids 0..0x17, 16x16, picked by 0x80024F04 from the combatant's status flags). Every icon
with a human figure is redrawn with the new horned figure in the same pose idea, outline and colour ramp as the
original, so the colours stay the game's own palette entries; its effects (shake marks, heart, ropes) are kept.

Kongo applies the icons at run time (port/Kongo/src/kongo_battle_ui.c patches the sheet in guest RAM right before
the game's LoadImage), and extract.py applies the same patch, so the HD pack is built from the new icons and its
names match what the game uploads.

    python battle_icons.py header <disc .bin> <out .h>     C table for the runtime hook
    python battle_icons.py preview <disc .bin> <out .ppm>  originals (top) over the new icons (bottom)
"""
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))

POSES = {
    "flex": """
................
................
.....#....#.....
.....#....#.....
..##.######.##..
..##.######.##..
..#..######..#..
..##...##...##..
...##########...
.....######.....
.....######.....
.....######.....
.....######.....
....##....##....
..####....####..
................""",
    "flex1": """
................
................
.....#....#.....
.....#....#.....
..##.######.....
..##.######.....
..#..######.....
..##...##.......
...##########...
.....######.##..
.....######..#..
.....######.##..
.....######.....
....##....##....
..####....####..
................""",
    "stand": """
................
................
.....#....#.....
.....#....#.....
.....######.....
.....######.....
.....######.....
.......##.......
...##########...
...#.######.#...
...#.######.#...
...#.######.#...
...#.######.#...
.....##..##.....
....###..###....
................""",
    "up": """
................
..#..........#..
..##.#....#.##..
...#.#....#.#...
...#.######.#...
...#.######.#...
...########.#...
....#..##..#....
....########....
.....######.....
.....######.....
.....######.....
.....######.....
....##....##....
...###....###...
................""",
    "crouch": """
................
................
................
................
................
................
.....#....#.....
.....######.....
.....######.....
..###..##..###..
..#.########.#..
..#..######..#..
..##.######.##..
....##....##....
..####....####..
................""",
    "lie": """
................
................
................
................
................
................
................
................
................
.##..###........
..######.######.
..############..
..######.######.
.##..###........
................
................""",
    "flat": """
................
................
................
................
................
................
................
....#......#....
..############..
.##############.
.#..########..#.
................
................
................
................
................""",
}

# icon id -> (pose, palette indices light..darkest of the original icon's own ramp, effect indices copied from the
# original: shake marks, heart, ropes). Only the humanoid icons (user 2026-12-07); cross, frog, bat, hit flashes stay.
ICONS = {
    0x00: ("flex", (2, 3, 4, 5), ()),            # normal
    0x03: ("flex", (1, 1, 1, 1), ()),            # black silhouette of the normal icon
    0x02: ("crouch", (2, 3, 4, 5), ()),          # HP under a quarter
    0x10: ("crouch", (10, 11, 12, 13), ()),      # status 0x0800 (purple)
    0x04: ("stand", (2, 3, 4, 5), ()),           # status 0x2000 (stone grey)
    0x05: ("stand", (6, 7, 8, 9), (6,)),         # status 0x1000, green with shake marks
    0x0A: ("stand", (10, 11, 12, 13), (10,)),    # status 0x0010, blue with shake marks
    0x0D: ("stand", (6, 7, 8, 9), (6,)),         # status 0x0020, yellow with shake marks
    0x11: ("stand", (2, 3, 4, 5), (15,)),        # status 0x0004, red ropes
    0x12: ("stand", (1, 1, 1, 1), ()),           # status 0x0100, shadow with purple rim
    0x0B: ("up", (6, 7, 8, 9), ()),              # status 0x0008, arms up (yellow)
    0x13: ("up", (2, 3, 4, 5), ()),              # arms up (grey)
    0x0C: ("lie", (2, 3, 4, 5), ()),             # status 0x0040, lying
    0x06: ("flat", (2, 3, 4, 5), ()),            # status 0x0400, flattened
    0x09: ("flex1", (2, 3, 4, 5), (15,)),        # status 0x0080, pink with heart
    0x0E: ("flex1", (10, 11, 12, 13), ()),       # status 0x0002, blue
    0x0F: ("flex1", (6, 7, 8, 9), ()),           # status 0x0001, yellow
}
SHEET_RECT = (704, 256, 64, 256)  # VRAM rectangle of the interface sheet (halfwords), 4-bit, 256 x 256 texels


def uv(icon_id):
    """Texel position of a status icon in the sheet (sprite table 0x8009FC70: ids 0..0x17 in rows of 8)."""
    return (icon_id & 7) * 16, (icon_id >> 3) * 16


def mask(pose):
    rows = POSES[pose].strip("\n").split("\n")
    assert len(rows) == 16 and all(len(r) == 16 for r in rows), pose
    return [[c == "#" for c in r] for r in rows]


def build(icon_id, orig):
    """orig: 16 rows of 16 palette indices of the original icon -> the same for the new icon."""
    pose, ramp, fx = ICONS[icon_id]
    m = mask(pose)
    g = [[0] * 16 for _ in range(16)]
    xs = [x for y in range(16) for x in range(16) if m[y][x]]
    cx = (min(xs) + max(xs) + 1) / 2

    def on(x, y):
        return 0 <= x < 16 and 0 <= y < 16 and m[y][x]
    for y in range(16):
        for x in range(16):
            if m[y][x]:  # light from the upper left, like the originals
                lvl = 0 if x + 0.5 < cx else 1
                if not on(x + 1, y):
                    lvl = 2
                if not on(x + 1, y) and not on(x, y + 1):
                    lvl = 3
                if not on(x - 1, y) and not on(x, y - 1):
                    lvl = 0
                g[y][x] = ramp[lvl]
            elif any(on(x + dx, y + dy) for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1))):
                g[y][x] = 1
    if icon_id == 0x12:  # shadow figure: purple rim on the sides and eyes, like the original
        for y in range(16):
            for x in range(16):
                if m[y][x] and (not on(x - 1, y) or not on(x + 1, y)) and 8 <= y <= 12:
                    g[y][x] = 11
                if m[y][x] and y == 5 and x in (6, 9):
                    g[y][x] = 11
    for y in range(16):
        for x in range(16):
            if orig[y][x] in fx:
                g[y][x] = orig[y][x]
                for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1)):  # keep the heart / rope outline
                    nx, ny = x + dx, y + dy
                    if icon_id in (0x09, 0x11) and 0 <= nx < 16 and 0 <= ny < 16 and orig[ny][nx] == 1 \
                            and g[ny][nx] not in fx:
                        g[ny][nx] = 1
    return g


def _get(pix, u, v):
    b = pix[v * 128 + u // 2]
    return b >> 4 if u & 1 else b & 15


def _put(pix, u, v, val):
    o = v * 128 + u // 2
    pix[o] = (pix[o] & 0x0F) | (val << 4) if u & 1 else (pix[o] & 0xF0) | val


def icons(pix):
    """{id: (u, v, original 16x16, new 16x16)} from the sheet's 4-bit pixel bytes (128 bytes per row)."""
    out = {}
    for i in sorted(ICONS):
        u, v = uv(i)
        orig = [[_get(pix, u + x, v + y) for x in range(16)] for y in range(16)]
        out[i] = (u, v, orig, build(i, orig))
    return out


def patch_sheet(rect, pix):
    """extract.py: the pixel bytes of a TIM, with the new icons when it is the interface sheet (same bytes as the
    game uploads once Kongo's LoadImage hook has patched them, so the HD pack hash matches)."""
    if tuple(rect) != SHEET_RECT or len(pix) != 128 * 256:
        return pix
    out = bytearray(pix)
    for i, (u, v, orig, new) in icons(pix).items():
        for y in range(16):
            for x in range(16):
                _put(out, u + x, v + y, new[y][x])
    return bytes(out)


def halfwords(g):
    return [[sum(g[y][hx * 4 + k] << (4 * k) for k in range(4)) for hx in range(4)] for y in range(16)]


def header(pix, path):
    lines = ["/* Generated by tools/textures/battle_icons.py -- do not edit. New humanoid battle icons for the interface",
             " * sheet (VRAM 704,256, 4-bit): per icon its texel position and 16 rows x 4 halfwords, original and new. */",
             "#pragma once", "#include <stdint.h>", "",
             "typedef struct KongoIcon { uint8_t u, v; uint16_t orig[16][4]; uint16_t repl[16][4]; } KongoIcon;",
             "#define KONGO_SHEET_X %d" % SHEET_RECT[0], "#define KONGO_SHEET_Y %d" % SHEET_RECT[1],
             "static const KongoIcon k_kongo_icons[] = {"]

    def rows(g):
        return "{" + ",".join("{" + ",".join("0x%04X" % h for h in r) + "}" for r in halfwords(g)) + "}"
    for i, (u, v, orig, new) in icons(pix).items():
        lines.append("    {%d, %d, /* id 0x%02X */\n     %s,\n     %s}," % (u, v, i, rows(orig), rows(new)))
    lines += ["};", "#define KONGO_N_ICONS ((int)(sizeof k_kongo_icons / sizeof k_kongo_icons[0]))", ""]
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines))


def sheet_pixels(disc_path):
    sys.path.insert(0, os.path.join(HERE, "..", "disc"))
    import extract
    from iso9660 import Disc
    for src, found, n in extract.disc_tims(Disc(disc_path), patch=False):
        for off, t in found:
            if t[3] == SHEET_RECT:
                return t[4]
    raise SystemExit("folha de interface não encontrada no disco")


def preview(pix, clut, path):
    """Originals over new icons, 10x, with each icon's own palette (CLUT row 480, palette per sprite table)."""
    pal_of = {0x08: 2, 0x09: 2, 0x0B: 2, 0x0D: 2, 0x0F: 2, 0x10: 2, 0x12: 2}
    S, ids = 10, sorted(ICONS)
    W, H = len(ids) * 17 * S, 2 * 17 * S
    img = bytearray([24, 32, 64] * W * H)
    for k, (i, (u, v, orig, new)) in enumerate(icons(pix).items()):
        p = pal_of.get(i, 1)
        for row, g in enumerate((orig, new)):
            for y in range(16):
                for x in range(16):
                    if g[y][x]:
                        c = struct.unpack_from("<H", clut, (p * 16 + g[y][x]) * 2)[0]
                        rgb = bytes(((c & 31) * 255 // 31, (c >> 5 & 31) * 255 // 31, (c >> 10 & 31) * 255 // 31))
                        for yy in range(S):
                            o = (((row * 17 + y) * S + yy) * W + (k * 17 + x) * S) * 3
                            img[o:o + S * 3] = rgb * S
    with open(path, "wb") as f:
        f.write(b"P6 %d %d 255\n" % (W, H) + img)


def main(argv):
    if len(argv) != 4 or argv[1] not in ("header", "preview"):
        print(__doc__)
        return 2
    pix = sheet_pixels(argv[2])
    if argv[1] == "header":
        header(pix, argv[3])
    else:
        sys.path.insert(0, os.path.join(HERE, "..", "disc"))
        import extract
        from iso9660 import Disc
        clut = next(t[2][4] for s, f, n in extract.disc_tims(Disc(argv[2]), patch=False) for o, t in f
                    if t[3] == SHEET_RECT)
        preview(pix, clut, argv[3])
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
