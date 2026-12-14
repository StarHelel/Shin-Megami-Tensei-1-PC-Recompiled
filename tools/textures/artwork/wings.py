"""wing layer of the Pixie artwork, for a wing-beat frame"""
import numpy as np, cv2
from PIL import Image


def wing_mask(rgba):
    h, w = rgba.shape[:2]
    r, g, b, a = [rgba[..., i].astype(np.int32) for i in range(4)]
    pale = (np.minimum(np.minimum(r, g), b) > 140) & (a > 0)
    skin = (r - b > 18)                     # warm skin / pink tones are not wing
    m = (pale & ~skin).astype(np.uint8)
    yy, xx = np.mgrid[0:h, 0:w]
    m[(yy > 0.62 * h) | (xx < 0.42 * w)] = 0   # wings live in the upper right of this artwork
    m = cv2.morphologyEx(m, cv2.MORPH_CLOSE, cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (15, 15)))
    n, lab, st, _ = cv2.connectedComponentsWithStats(m, connectivity=8)
    keep = np.zeros(n, bool); keep[1:] = st[1:, cv2.CC_STAT_AREA] > 0.02 * h * w * 0.1
    m = keep[lab]
    # wing veins and outlines are thin dark lines inside / along the pale membrane: take dark pixels
    # only close to it, never the suit (saturated blue) or skin
    blue = (b - r > 50) & (b > 90)
    dist = cv2.distanceTransform((~m).astype(np.uint8), cv2.DIST_L2, 3)
    inside = cv2.morphologyEx(m.astype(np.uint8), cv2.MORPH_CLOSE, cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (31, 31))) > 0
    ys_ = np.nonzero(m)[0]
    root_y = np.percentile(ys_, 85)           # below this the body (back, collar) starts
    near = (dist < 6) & (inside | (dist < 3)) & (a > 0) & ~blue
    out = (m & ~skin) | (near & (yy < root_y))
    out[(yy > 0.62 * h) | (xx < 0.42 * w)] = False
    # this artwork only: the shoulder/back sits below-left of the wing root (art px, 1664x2000 image)
    sx_, sy_ = w / 1664, h / 2000
    bodyc = ((skin | blue) & (a > 0)).astype(np.uint8)
    bodyc[yy < 720 * sy_] = 0
    bodyc = cv2.morphologyEx(bodyc, cv2.MORPH_CLOSE, cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (41, 41)))
    ff = bodyc.copy(); cv2.floodFill(ff, None, (0, 0), 1)
    shoulder = ((bodyc > 0) | (ff == 0)) & (xx < 1000 * sx_)
    out &= ~shoulder
    # catch the soft edge of thin tendrils so no ghost outline stays behind
    grow = cv2.dilate(out.astype(np.uint8), np.ones((5, 5), np.uint8)) > 0
    out = (out | (grow & ~skin & ~blue)) & (a > 0) & ~shoulder
    return out

def beat(rgba, sy=0.45, sx=0.85):
    """the same artwork with the wings folded down toward their root (shoulder)"""
    m = wing_mask(rgba)
    ys, xs = np.nonzero(m)
    root = (np.percentile(xs, 8), np.percentile(ys, 97))   # lower-left end of the wings = shoulder
    body = rgba.copy(); body[m, 3] = 0
    wing = np.zeros_like(rgba); wing[m] = rgba[m]
    M = np.array([[sx, 0, root[0] * (1 - sx)], [0, sy, root[1] * (1 - sy)]], np.float32)
    ww = cv2.warpAffine(wing, M, (rgba.shape[1], rgba.shape[0]), flags=cv2.INTER_AREA)
    wa = ww[..., 3:4].astype(np.float32) / 255
    out = body.astype(np.float32)
    ba = out[..., 3:4] / 255
    # wings go behind the body
    oa = ba + wa * (1 - ba)
    rgb = (out[..., :3] * ba + ww[..., :3] * wa * (1 - ba)) / np.maximum(oa, 1e-6)
    return np.dstack([rgb, oa * 255]).clip(0, 255).astype(np.uint8), m


if __name__ == '__main__':
    import sys
    a = np.array(Image.open(sys.argv[1]).convert('RGBA'))
    o, m = beat(a)
    Image.fromarray(o).save(sys.argv[2])
    Image.fromarray((m * 255).astype(np.uint8)).save(sys.argv[2].replace('.png', '_mask.png'))
