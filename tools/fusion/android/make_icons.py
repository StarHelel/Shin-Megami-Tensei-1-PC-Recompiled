#!/usr/bin/env python3
"""Launcher icons from tools/fusion/fusion.ico:  python make_icons.py OUT_RES_DIR"""
import pathlib
import sys

from PIL import Image

ico = Image.open(pathlib.Path(__file__).resolve().parents[1] / "fusion.ico").convert("RGBA")
art = ico.crop((28, 28, 228, 228))  # the three circles, without the rounded square (its colour is the background layer)
back = art.getpixel((2, 2))
art.putdata([(0, 0, 0, 0) if max(abs(a - b) for a, b in zip(p, back)) < 6 else p for p in art.getdata()])
for name, k in (("mdpi", 1), ("hdpi", 1.5), ("xhdpi", 2), ("xxhdpi", 3), ("xxxhdpi", 4)):
    d = pathlib.Path(sys.argv[1]) / f"mipmap-{name}"
    d.mkdir(parents=True, exist_ok=True)
    ico.resize((int(48 * k),) * 2, Image.LANCZOS).save(d / "icon.png")
    front, n = Image.new("RGBA", (int(108 * k),) * 2), int(62 * k)  # adaptive icon: 108 dp, the art inside the safe 66 dp
    front.paste(art.resize((n, n), Image.LANCZOS), ((front.width - n) // 2,) * 2)
    front.save(d / "icon_front.png")
