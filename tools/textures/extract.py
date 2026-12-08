#!/usr/bin/env python3
"""T040: extract every TIM texture of the (translated) disc as PNG, named the way PSXRecomp's HD texture pack
matches it (DuckStation `texupload` names, docs/DUCKSTATION_TEXTURE_FORMAT.md). Standard library only.

The game uploads each TIM's pixel block to VRAM unchanged, so the runtime's upload hash equals XXH3-64 of the
TIM's pixel words (verified on the title screen: 8 of 8 dumps match). One PNG per image x palette of its own CLUT
block, full rectangle and full palette range (P0-15 / P0-255): the runtime clips a part to each draw and accepts
full-range names next to reduced captures.

Transparent texels (colour word 0) get alpha 0 and the RGB of their nearest opaque neighbour, so an AI upscaler does
not pull black halos into the edges.

    python extract.py <disc .bin> <out dir>       writes <out>/<name>.png and <out>/manifest.json
"""
import json
import os
import struct
import sys
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "disc"))
from xxh3 import xxh3_64  # noqa: E402
import battle_icons  # noqa: E402
from iso9660 import Disc  # noqa: E402

SOURCES = ["DATA.BIN"]  # disc files that hold the game's TIMs
# Palettes the game builds in code for text and menus (recovered from dumps by tools/dev/find_palettes.py)
RUNTIME_PALETTES = os.path.join(os.path.dirname(os.path.abspath(__file__)), "runtime_palettes.json")


PATCHED_FROM = {}  # pixel hash of a TIM patched by disc_tims -> stock pixel hash (runtime_palettes.json key)


def runtime_palettes(path=RUNTIME_PALETTES):
    """{texture hash: [(min, max, words)]} from runtime_palettes.json (empty if the file is missing)."""
    if not os.path.exists(path):
        return {}
    with open(path, encoding="utf-8") as f:
        out = {}
        for e in json.load(f)["palettes"]:
            out.setdefault(e["texture"], []).append((e["min"], e["max"], e["words"]))
        return out


def scan_tims(d):
    """Yield (offset, flags, clut (x, y, w, h, bytes) or None, (x, y, w, h), pixel bytes) for each TIM in d."""
    i, n = 0, len(d)
    while True:
        i = d.find(b"\x10\x00\x00\x00", i)
        if i < 0 or i + 20 > n:
            return
        if i % 4:
            i += 1
            continue
        fl = struct.unpack_from("<I", d, i + 4)[0]
        p, clut, ok = i + 8, None, False
        if fl in (0, 1, 2, 3, 8, 9):
            ok = True
            if fl & 8:
                bl, x, y, w, h = struct.unpack_from("<IHHHH", d, p)
                if bl == 12 + w * h * 2 and 0 < w <= 1024 and 0 < h <= 512 and p + bl <= n:
                    clut = (x, y, w, h, d[p + 12:p + bl])
                    p += bl
                else:
                    ok = False
            if ok and p + 12 <= n:
                bl, x, y, w, h = struct.unpack_from("<IHHHH", d, p)
                size = w * h * 2
                # The game ignores the pixel block's length word, and the translated disc has a TIM whose word is wrong
                # (the font: 0x800C for a 0x240C block). A valid CLUT header is evidence enough to trust w x h then.
                ok = (bl == 12 + size or clut is not None) and 0 < w <= 1024 and 0 < h <= 512                     and x < 1024 and y < 512 and p + 12 + size <= n
                if ok:
                    yield i, fl, clut, (x, y, w, h), d[p + 12:p + 12 + size]
                    i = p + 12 + size
                    continue
            else:
                ok = False
        i += 4


def rle_decode(d, o):
    """The game's RLE: u32 (decoded size + 1), escape byte, then bytes; 'escape value count' = value repeated count
    times. Returns the decoded bytes, or None when the stream breaks off before its declared size."""
    n = struct.unpack_from("<I", d, o)[0] - 1
    esc, i, out = d[o + 4], o + 5, bytearray()
    while len(out) < n:
        if i >= len(d):
            return None
        b = d[i]
        i += 1
        if b == esc:
            if i + 2 > len(d):
                return None
            out += bytes((d[i],)) * d[i + 1]
            i += 2
        else:
            out.append(b)
    return bytes(out) if len(out) == n else None


def rle_tims(d):
    """Yield (offset, decoded) for each RLE block on a CD sector boundary (0x800) that decodes to TIMs filling it
    exactly (the interface sheets: menus, HP bars, icons, spell effects)."""
    for o in range(0, len(d) - 16, 0x800):
        n = struct.unpack_from("<I", d, o)[0] - 1
        if not 40 <= n < (1 << 21):
            continue
        esc = d[o + 4]
        if d[o + 5] not in (0x10, esc):
            continue
        out = rle_decode(d, o)
        if not out or out[:4] != b"\x10\0\0\0":
            continue
        end = 0
        for off, fl, clut, rect, pix in scan_tims(out):
            if off != end:
                break
            end = off + 8 + (12 + len(clut[4]) if clut else 0) + 12 + len(pix)
        if end == len(out):
            yield o, out


def c5to8(c):
    return (c * 527 + 23) >> 6


def to_rgba(indices, w, h, pal):
    """indices: list of texel values (palette index, or a 16-bit colour when pal is None). Returns RGBA bytes."""
    rgb, alpha = [], []
    for v in indices:
        c = pal[v] if pal is not None else v
        if c == 0:
            rgb.append(None)
            alpha.append(0)
        else:
            rgb.append((c5to8(c & 31), c5to8((c >> 5) & 31), c5to8((c >> 10) & 31)))
            alpha.append(255)
    bleed(rgb, w, h)
    out = bytearray(w * h * 4)
    for k, (c, a) in enumerate(zip(rgb, alpha)):
        out[4 * k:4 * k + 4] = bytes((*c, a))
    return bytes(out)


def stp_classes(indices, pal):
    """PSX transparency class per texel for the pack's ST images: 0 = colour 0 (cutout), 143 = STP bit set
    (blends when the primitive is semitransparent), 255 = opaque. None when no texel has the STP bit."""
    out = bytearray(len(indices))
    stp = False
    for k, v in enumerate(indices):
        c = pal[v] if pal is not None else v
        if c == 0:
            continue
        if c & 0x8000:
            out[k] = 143
            stp = True
        else:
            out[k] = 255
    return bytes(out) if stp else None


def st_name(name):
    """The ST twin of an ordinary name: texupload-P4-... -> texupload-STP4-..."""
    kind, mode, rest = name.split("-", 2)
    return f"{kind}-ST{mode}-{rest}"


def bleed(rgb, w, h):
    """Give every transparent texel the colour of a nearest opaque one (breadth first); all-transparent -> black."""
    frontier = [k for k, c in enumerate(rgb) if c is not None]
    if not frontier:
        rgb[:] = [(0, 0, 0)] * len(rgb)
        return
    while frontier:
        nxt = []
        for k in frontier:
            x, y = k % w, k // w
            for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1)):
                nx, ny = x + dx, y + dy
                if 0 <= nx < w and 0 <= ny < h:
                    j = ny * w + nx
                    if rgb[j] is None:
                        rgb[j] = rgb[k]
                        nxt.append(j)
        frontier = nxt


def write_png(path, w, h, rgba):
    def chunk(t, b):
        return struct.pack(">I", len(b)) + t + b + struct.pack(">I", zlib.crc32(t + b) & 0xFFFFFFFF)
    raw = b"".join(b"\x00" + rgba[y * w * 4:(y + 1) * w * 4] for y in range(h))
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def texels(pix, w_words, h, depth):
    """Expand pixel words to texel values: depth 0 = 4-bit, 1 = 8-bit, 2 = 16-bit."""
    if depth == 2:
        return list(struct.unpack("<%dH" % (w_words * h), pix))
    if depth == 1:
        return list(pix)
    out = []
    for b in pix:
        out.append(b & 15)
        out.append(b >> 4)
    return out


def names_for(fl, clut, rect, pix, extra=None):
    """Yield (name, palette words or None) for one TIM; extra = runtime_palettes() for the game-built palettes."""
    x, y, w, h = rect
    depth = fl & 3
    src = xxh3_64(pix)
    if depth >= 2:
        if depth == 2:
            yield f"texupload-C16-{src:016X}-{w}x{h}-0-0-{w}x{h}", None
        return
    if clut is None:
        return
    size = 16 if depth == 0 else 256
    cx, cy, cw, ch, cdata = clut
    words = struct.unpack("<%dH" % (cw * ch), cdata)
    mode, tw = ("P4", w * 4) if depth == 0 else ("P8", w * 2)
    for k in range(0, cw * ch - size + 1, size):
        row, col = divmod(k, cw)
        if cx + col + size > 1024:
            print(f"  skipped palette crossing VRAM's right edge (CLUT x {cx + col})", file=sys.stderr)
            continue
        pal = words[k:k + size]
        pal_hash = xxh3_64(cdata[2 * k:2 * (k + size)])
        yield f"texupload-{mode}-{src:016X}-{pal_hash:016X}-{w}x{h}-0-0-{tw}x{h}-P0-{size - 1}", pal
    # a TIM Kongo patches at run time keeps the game-built palettes recorded for its stock pixels
    for lo, hi, words in (extra or {}).get(f"{src:016X}", (extra or {}).get(PATCHED_FROM.get(src, ""), ())):
        # Pmin-max hashes the first max-min+1 CLUT words (from index 0), as PSXRecomp's runtime does
        pal = tuple(words) + (0,) * (size - len(words))
        pal_hash = xxh3_64(b"".join(v.to_bytes(2, "little") for v in pal[:hi - lo + 1]))
        yield f"texupload-{mode}-{src:016X}-{pal_hash:016X}-{w}x{h}-0-0-{tw}x{h}-P{lo}-{hi}", pal


def disc_tims(disc, patch=True):
    """Yield (file, [(offset, tim)], RLE block count) per SOURCES file; offset = the TIM's, or its RLE block's.
    patch: TIMs Kongo changes at run time come out changed (battle_icons.py: the new battle icons), as uploaded."""
    for src in SOURCES:
        lba, size = disc.find(src)
        data = disc.read(lba, size)
        found = [(t[0], t) for t in scan_tims(data)]
        packed = 0
        for block, decoded in rle_tims(data):
            packed += 1
            found += [(block, t) for t in scan_tims(decoded)]
        if patch:
            out = []
            for o, t in found:
                pix = battle_icons.patch_sheet(t[3], t[4])
                if pix != t[4]:
                    PATCHED_FROM[xxh3_64(pix)] = f"{xxh3_64(t[4]):016X}"
                out.append((o, t[:4] + (pix,)))
            found = out
        yield src, found, packed


def main(argv):
    if len(argv) != 3:
        print(__doc__)
        return 2
    disc, out = Disc(argv[1]), argv[2]
    os.makedirs(out, exist_ok=True)
    manifest, seen = [], set()
    extra = runtime_palettes()
    for src, found, packed in disc_tims(disc):
        count = 0
        for off, (_, fl, clut, rect, pix) in found:
            count += 1
            x, y, w, h = rect
            depth = fl & 3
            for name, pal in names_for(fl, clut, rect, pix, extra):
                if name in seen:
                    continue
                seen.add(name)
                tw = w * (4 if depth == 0 else 2 if depth == 1 else 1)
                idx = texels(pix, w, h, depth)
                write_png(os.path.join(out, name + ".png"), tw, h, to_rgba(idx, tw, h, pal))
                entry = {"name": name, "file": src, "offset": off, "vram": [x, y], "size": [tw, h]}
                classes = stp_classes(idx, pal)
                if classes:  # semitransparent texels: make_pack also builds the ST image from this class mask
                    write_png(os.path.join(out, name + ".stp.png"), tw, h,
                              bytes(b for c in classes for b in (c, c, c, 255)))
                    entry["stp"] = True
                manifest.append(entry)
        print(f"{src}: {count} TIMs ({packed} blocos RLE)")
    with open(os.path.join(out, "manifest.json"), "w", encoding="utf-8") as f:
        json.dump(manifest, f, indent=0)
    print(f"{len(manifest)} textures -> {out}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
