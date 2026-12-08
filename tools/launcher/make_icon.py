#!/usr/bin/env python3
"""Launcher icon (SMT1.exe): the game's cover art widened from 3:4 to 4:3, then packed into a Windows .ico.

The cover stays whole in the middle (pixel for pixel at the generation scale); the two side strips are drawn by the same
outpainting model as the movies (tools/fmv/outpaint.py: Wan 2.1 VACE 1.3B through ComfyUI). The .ico holds square
images (16..256 px) with the 4:3 picture centred on transparency.

    <ComfyUI>\\python_embeded\\python.exe -s make_icon.py <comfyui dir> <cover image> [--out tools/launcher]

Writes smt1_icon.png (4:3) and smt1.ico next to kongo.rc; build.sh embeds smt1.ico.
"""
import argparse
import os
import shutil
import sys

import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "fmv"))
import outpaint  # noqa: E402

PROMPT = ("very dark murky teal-green painting, mostly black shadows, faint carved occult relief and dim demonic shapes "
          "fading into darkness, low contrast, desaturated, painted cover art")
SIZES = (16, 20, 24, 32, 40, 48, 64, 96, 128, 256)


def main(argv):
    for stream in (sys.stdout, sys.stderr):
        stream.reconfigure(encoding="utf-8", errors="replace")
    ap = argparse.ArgumentParser()
    ap.add_argument("comfy")
    ap.add_argument("cover")
    ap.add_argument("--out", default=HERE)
    ap.add_argument("--port", type=int, default=8191)
    ap.add_argument("--seed", type=int, default=7, help="other seeds give other side paintings")
    ap.add_argument("--name", default="smt1", help="output names: <name>_icon.png and <name>.ico")
    a = ap.parse_args(argv[1:])
    root = os.path.normpath(os.path.join(HERE, "..", ".."))
    work = os.path.join(root, "build", "icon_work")
    os.makedirs(work, exist_ok=True)
    src = os.path.join(work, "cover.png")
    cover = Image.open(a.cover).convert("RGB")
    cover.save(src)
    w, h = cover.size
    gh = outpaint.GEN_H
    s = gh / h
    gw = int(np.ceil(gh * 4 / 3 / 16)) * 16                  # 4:3 generation canvas (640x480)
    graph = outpaint.graph
    outpaint.graph = lambda *g: graph(*g[:-1], g[-1] + a.seed)
    outpaint.NEGATIVE += ", bright colors, saturated green, neon, symmetric, mirrored, faces, text"
    comfy = outpaint.Comfy(a.comfy, work, a.port)
    try:
        gen = outpaint.outpaint_segment(comfy, [src], 0, 0, w, h, gw, gw, s, PROMPT, "icon")[0]
    finally:
        comfy.close()
    # Compose at the generation scale: the cover (scaled to 480 high) in the middle, the generated sides around it.
    cw = int(round(w * s))
    x0 = (gw - cw) // 2
    canvas = np.asarray(gen, np.float32).copy()
    mid = np.asarray(cover.resize((cw, gh), Image.LANCZOS), np.float32)
    outpaint.match_sides(canvas, mid, x0, cw)
    alpha = np.ones(cw, np.float32)
    f = 24                                                    # wide blend: the cover's edges are a flat tone
    ramp = (np.arange(f, dtype=np.float32) + 1) / (f + 1)
    alpha[:f], alpha[-f:] = ramp, ramp[::-1]
    region = canvas[:, x0:x0 + cw]
    canvas[:, x0:x0 + cw] = mid * alpha[None, :, None] + region * (1 - alpha[None, :, None])
    wide = Image.fromarray(np.clip(canvas + 0.5, 0, 255).astype(np.uint8))
    wide = wide.resize((gh * 4 // 3, gh), Image.LANCZOS)     # exactly 4:3
    wide.save(os.path.join(a.out, a.name + "_icon.png"))
    # .ico: square frames, the 4:3 picture centred on transparency.
    big = Image.new("RGBA", (256, 256), (0, 0, 0, 0))
    pic = wide.resize((256, 192), Image.LANCZOS).convert("RGBA")
    big.paste(pic, (0, 32))
    big.save(os.path.join(a.out, a.name + ".ico"), sizes=[(n, n) for n in SIZES])
    shutil.rmtree(work, ignore_errors=True)
    print(f"{a.name}_icon.png e {a.name}.ico gravados em " + a.out)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
