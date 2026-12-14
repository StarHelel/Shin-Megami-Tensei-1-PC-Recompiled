"""ground shadow of a sprite sheet: the flat near-black strip under each figure"""
import numpy as np


def shadow_mask(nat):
    """nat: float RGBA (0..1) at native size -> bool mask of shadow texels"""
    a = nat[..., 3] > 0.5
    dark = a & (nat[..., :3].max(2) < 0.2)
    H, W = a.shape
    m = np.zeros_like(a)
    for y in range(H - 1, max(-1, H - 30), -1):
        row = dark[y]
        if not row.any():
            continue
        # a shadow row is a wide dark run with nothing but shadow below it
        xs = np.nonzero(row)[0]
        runs = np.split(xs, np.nonzero(np.diff(xs) > 1)[0] + 1)
        for r in runs:
            if len(r) >= 8 and not (a[y + 1:, r[0]:r[-1] + 1] & ~m[y + 1:, r[0]:r[-1] + 1]).any():
                m[y, r[0]:r[-1] + 1] = True
    return m
