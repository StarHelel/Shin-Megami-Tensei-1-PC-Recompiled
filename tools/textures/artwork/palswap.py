"""recolour a finished texture for a palette variant: same pixel data, different CLUT.
Each colour of the source's palette is paired with the variant's colour at the same pixels; every
art pixel moves by the (Lab) difference of the palette colours it is closest to (soft weights)."""
import sys, numpy as np, cv2
from PIL import Image


def lab(x):
    return cv2.cvtColor(x.astype(np.float32), cv2.COLOR_RGB2Lab)


def palswap(src_tex, nat_src, nat_dst, sigma=16.0):
    a = (nat_src[..., 3] > 0.5) & (nat_dst[..., 3] > 0.5)
    pairs = np.unique(np.concatenate([nat_src[a][:, :3], nat_dst[a][:, :3]], 1), axis=0)
    P = lab(pairs[None, :, :3])[0]; Q = lab(pairs[None, :, 3:])[0]
    t = lab(src_tex[..., :3])
    # match on colour (a,b) far more than on lightness: the artwork is shaded differently than the sprite
    wv = np.array([0.35, 1.0, 1.0], np.float32)
    d2 = (((t[:, :, None, :] - P[None, None]) * wv) ** 2).sum(-1)
    w = np.exp(-(d2 - d2.min(-1, keepdims=True)) / (2 * sigma ** 2))
    w /= w.sum(-1, keepdims=True)
    # per palette colour: lightness shift, hue rotation and chroma ratio (LCh), blended by weight
    Cp = np.hypot(P[:, 1], P[:, 2]); Cq = np.hypot(Q[:, 1], Q[:, 2])
    hp = np.arctan2(P[:, 2], P[:, 1]); hq = np.arctan2(Q[:, 2], Q[:, 1])
    rot = np.where((Cp > 6) & (Cq > 6), hq - hp, 0.0)
    ratio = np.where(Cp > 6, np.clip(Cq / np.maximum(Cp, 1e-3), 0.3, 3.0), 1.0)
    dL = (w * (Q[:, 0] - P[:, 0])).sum(-1)
    cr = (w * np.cos(rot)).sum(-1); sr = (w * np.sin(rot)).sum(-1)
    k = (w * ratio).sum(-1)
    neut_add = (w[..., None] * np.where(((Cp <= 6) | (Cq <= 6))[:, None], (Q - P)[:, 1:], 0)).sum(2)
    L = np.clip(t[..., 0] + dL, 0, 100)
    A = (t[..., 1] * cr - t[..., 2] * sr) * k + neut_add[..., 0]
    B = (t[..., 1] * sr + t[..., 2] * cr) * k + neut_add[..., 1]
    out = cv2.cvtColor(np.dstack([L, A, B]).astype(np.float32), cv2.COLOR_Lab2RGB).clip(0, 1)
    return np.dstack([out, src_tex[..., 3]])

if __name__ == '__main__':
    tex, ns, nd, outp = sys.argv[1:5]
    L = lambda p: np.array(Image.open(p).convert('RGBA')).astype(np.float32) / 255
    T = L(tex); r = np.empty_like(T)
    for y in range(0, T.shape[0], 256):   # in strips to keep memory low at 4K
        r[y:y + 256] = palswap(T[y:y + 256], L(ns), L(nd))
    Image.fromarray((r * 255 + 0.5).astype(np.uint8), 'RGBA').save(outp)
