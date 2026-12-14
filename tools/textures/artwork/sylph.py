"""Sylph = Pixie texture recoloured: blue suit -> green, red-brown hair -> blonde (soft masks in LCh)"""
import sys, numpy as np, cv2
from PIL import Image


def lch(x):
    l = cv2.cvtColor(x.astype(np.float32), cv2.COLOR_RGB2Lab)
    return l[..., 0], np.hypot(l[..., 1], l[..., 2]), np.degrees(np.arctan2(l[..., 2], l[..., 1])) % 360


def hue_w(h, c, centre, width, cmin):
    d = np.abs((h - centre + 180) % 360 - 180)
    return np.clip(1 - (d - width) / 15, 0, 1) * np.clip((c - cmin) / 8, 0, 1)


def recolour(t):
    L, C, H = lch(t[..., :3])
    suit = hue_w(H, C, 285, 35, 12)                       # blue / violet-blue
    hair = hue_w(H, C, 35, 25, 10) * np.clip((52 - L) / 8, 0, 1)   # dark red-brown (skin is lighter)
    # targets from the Sylph palette: green suit (h~130), golden-blonde hair (h~85, much lighter)
    nL = L.copy(); nC = C.copy(); nH = H.copy()
    nH = np.where(suit > 0, 128, nH); nC = np.where(suit > 0, C * 0.95, nC); nL = np.where(suit > 0, L + 6, nL)
    hL = np.clip(L * 0.9 + 38, 0, 96)
    out_suit = (nL, nC, nH)
    def tolab(L_, C_, H_):
        r = np.radians(H_)
        return np.dstack([L_, C_ * np.cos(r), C_ * np.sin(r)]).astype(np.float32)
    base = tolab(L, C, H)
    s_lab = tolab(L + 6, C * 0.95, np.full_like(H, 128))
    h_lab = tolab(hL, np.maximum(C * 1.6, 45), np.full_like(H, 85))
    lab = base * (1 - suit - hair)[..., None] + s_lab * suit[..., None] + h_lab * hair[..., None]
    rgb = cv2.cvtColor(lab, cv2.COLOR_Lab2RGB).clip(0, 1)
    return np.dstack([rgb, t[..., 3]])


if __name__ == '__main__':
    t = np.array(Image.open(sys.argv[1]).convert('RGBA')).astype(np.float32) / 255
    Image.fromarray((recolour(t) * 255 + 0.5).astype(np.uint8), 'RGBA').save(sys.argv[2])
