"""Cut an AI edit (edits.py output, figure on a white background) out to a transparent PNG.

  python cutout.py <in.png> <out.png> [--floor 0.9] [--holes 0.0015] [--no-defringe]

- Background: neutral white connected to the border. Robes and cloth are warm cream, so a chroma test
  keeps them even when they touch the background.
- --floor: painted floor shadow (neutral grey touching the background below this fraction of the height)
  goes too; batch.py draws the one clean ground shadow.
- --holes: also remove enclosed pure-white blobs larger than this fraction of the image (background seen
  between the legs or between an arm and the body). 0 keeps them (default).
- Defringe (on by default): the 1-2 px rim of an AI edge is blended with the white background and shows
  as a white outline once the sheet is resampled. The rim is dropped and every transparent pixel takes the
  colour of the nearest solid one, so resampling never mixes white into the edge.
"""
import argparse
import numpy as np
import cv2
from PIL import Image
from scipy.ndimage import distance_transform_edt


def border_bg(m):
    n, lab = cv2.connectedComponents(m.astype(np.uint8))
    b = set(np.unique(np.concatenate([lab[0], lab[-1], lab[:, 0], lab[:, -1]]))) - {0}
    return np.isin(lab, list(b)) & m


def cut(a, floor=0.9, holes=0.0):
    a = a.astype(np.int16)
    mn, ch = a.min(2), a.max(2) - a.min(2)
    h, w = mn.shape
    bg = border_bg((mn > 238) & (ch < 9))
    sh = (ch < 12) & (mn > 150)
    sh[: int(floor * h)] = False
    bg |= border_bg(bg | sh) & ~bg
    if holes:
        n, lab, st, _ = cv2.connectedComponentsWithStats(((mn > 244) & (ch < 7) & ~bg).astype(np.uint8))
        for i in range(1, n):
            if st[i, 4] > holes * h * w:
                bg |= lab == i
    fg = cv2.morphologyEx((~bg).astype(np.uint8), cv2.MORPH_OPEN, np.ones((3, 3), np.uint8))
    k, l2, st, _ = cv2.connectedComponentsWithStats(fg)
    keep = np.zeros_like(fg)
    for i in range(1, k):
        if st[i, 4] > 0.002 * h * w:
            keep[l2 == i] = 1
    alpha = cv2.GaussianBlur(keep.astype(np.float32), (3, 3), 0.8)
    return np.dstack([a.astype(np.uint8), (alpha * 255).astype(np.uint8)])


def defringe(a):
    m = (a[..., 3] > 128).astype(np.uint8)
    core = cv2.erode(m, np.ones((5, 5), np.uint8))
    _, idx = distance_transform_edt(core == 0, return_indices=True)
    rgb = a[..., :3][idx[0], idx[1]]
    alpha = cv2.GaussianBlur(cv2.erode(m, np.ones((3, 3), np.uint8)).astype(np.float32), (3, 3), 0.7)
    return np.dstack([rgb, (alpha * 255).astype(np.uint8)])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('src'); ap.add_argument('dst')
    ap.add_argument('--floor', type=float, default=0.9)
    ap.add_argument('--holes', type=float, default=0.0)
    ap.add_argument('--no-defringe', action='store_true')
    o = ap.parse_args()
    im = Image.fromarray(cut(np.array(Image.open(o.src).convert('RGB')), o.floor, o.holes), 'RGBA')
    a = np.array(im.crop(im.getbbox()))
    if not o.no_defringe:
        a = defringe(a)
    Image.fromarray(a, 'RGBA').save(o.dst)


if __name__ == '__main__':
    main()
