"""Shift the coloured parts of a cut-out (hue, brightness, saturation); grey and white parts stay.

  python recolour.py <in.png> <out.png> [--hue H] [--value 1.0] [--sat 1.0]

H is OpenCV's hue (0-179: 0 red, 60 green, 120 blue). Used for the phantoms: the AI Red Phantom was
brightened to the sprite's red (--value 1.5 --sat 1.15) and the Blue Phantom is the same art turned blue
(--hue 120 --value 1.12 --sat 1.05).
"""
import argparse
import numpy as np
import cv2
from PIL import Image

ap = argparse.ArgumentParser()
ap.add_argument('src'); ap.add_argument('dst')
ap.add_argument('--hue', type=float); ap.add_argument('--value', type=float, default=1.0); ap.add_argument('--sat', type=float, default=1.0)
o = ap.parse_args()
a = np.array(Image.open(o.src).convert('RGBA'))
hsv = cv2.cvtColor(a[..., :3], cv2.COLOR_RGB2HSV).astype(np.float32)
w = np.clip((hsv[..., 1] - 40) / 60, 0, 1)          # only saturated pixels: the skull and claws stay grey
if o.hue is not None:
    hsv[..., 0] = hsv[..., 0] * (1 - w) + o.hue * w
hsv[..., 2] = np.clip(hsv[..., 2] * (1 + (o.value - 1) * w), 0, 255)
hsv[..., 1] = np.clip(hsv[..., 1] * (1 + (o.sat - 1) * w), 0, 255)
rgb = cv2.cvtColor(hsv.astype(np.uint8), cv2.COLOR_HSV2RGB)
Image.fromarray(np.dstack([rgb, a[..., 3]]), 'RGBA').save(o.dst)
