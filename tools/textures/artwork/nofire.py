"""Celuluk frame without flames (Choronzon art): remove the fire and the dark strokes inside it"""
import sys, numpy as np, cv2
from PIL import Image

src, dst = sys.argv[1:3]
a = np.array(Image.open(src).convert('RGBA'))
h, w = a.shape[:2]
lab = cv2.cvtColor(a[..., :3], cv2.COLOR_RGB2Lab).astype(np.float32)
L = lab[..., 0] * 100 / 255; A, B = lab[..., 1] - 128, lab[..., 2] - 128
C = np.hypot(A, B); H = np.degrees(np.arctan2(B, A)) % 360
yy, xx = np.mgrid[0:h, 0:w]
op = a[..., 3] > 0
warm = (C > 35) & (H > 15) & (H < 100) & op & (yy > 0.4 * h)
m = cv2.morphologyEx(warm.astype(np.uint8), cv2.MORPH_CLOSE, cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (21, 21)))
n, lab_, st, _ = cv2.connectedComponentsWithStats(m, connectivity=8)
keep = np.zeros(n, bool); keep[1:] = st[1:, cv2.CC_STAT_AREA] > 2000
fire = keep[lab_]
body = (H > 260) & (C > 12) & op                     # purple body and its shading
# dark strokes enclosed by the flames (not the body's outline): close the fire region wide
region = cv2.morphologyEx(fire.astype(np.uint8), cv2.MORPH_CLOSE, cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (61, 61))) > 0
dark = (L < 30) & op & region & (yy > 0.62 * h)
bodyz = cv2.dilate(body.astype(np.uint8), np.ones((9, 9), np.uint8)) > 0
rm = (fire | (dark & ~bodyz)) & ~body
rm = cv2.dilate(rm.astype(np.uint8), np.ones((3, 3), np.uint8)) > 0
rm &= ~body
out = a.copy(); out[rm, 3] = 0
# drop specks left behind
al = (out[..., 3] > 0).astype(np.uint8)
n2, l2, s2, _ = cv2.connectedComponentsWithStats(al, connectivity=8)
big = np.zeros(n2, bool); big[1 + int(np.argmax(s2[1:, cv2.CC_STAT_AREA]))] = True   # keep only the demon itself
out[~big[l2], 3] = 0
Image.fromarray(out).save(dst)
