"""Pilot: rebuild a character sheet from the official art, aligned onto each sprite figure.
usage: refart.py native.png art.png base_upscaled.png scale out.png [debug_prefix]
"""
import os
import sys
import cv2
import numpy as np
from PIL import Image


def load_art(p):
    im = np.array(Image.open(p).convert("RGBA")).astype(np.float32) / 255
    rgb, a = im[..., :3], im[..., 3]
    if a.min() > 0.99:  # no alpha: flood the near-white background from the border
        g = (rgb.min(2) > 0.93).astype(np.uint8)
        n, lab = cv2.connectedComponents(g, connectivity=4)
        border = set(np.unique(np.r_[lab[0], lab[-1], lab[:, 0], lab[:, -1]])) - {0}
        bgm = np.isin(lab, list(border)) & (g > 0)
        a = (~bgm).astype(np.float32)
    return rgb, a


def figures(alpha):
    m = (alpha > 0.5).astype(np.uint8)
    d = cv2.dilate(m, np.ones((5, 5), np.uint8))
    n, lab, st, _ = cv2.connectedComponentsWithStats(d, connectivity=8)
    out = []
    for i in range(1, n):
        x, y, w, h, area = st[i]
        if h < 12 or w < 6:
            continue  # shadow strips, specks
        out.append(((lab == i) & (m > 0)))
    return out


def _warp_mask(a, s, asp, rot, cx, cy, size):
    """art mask -> size, scaled by s (x by s*asp), rotated rot deg about art centre placed at (cx,cy)"""
    h, w = a.shape
    R = cv2.getRotationMatrix2D((w / 2, h / 2), rot, 1.0)
    R = np.vstack([R, [0, 0, 1]])
    S = np.array([[s * asp, 0, cx - w / 2 * s * asp], [0, s, cy - h / 2 * s], [0, 0, 1]])
    M = (S @ R)[:2].astype(np.float32)
    return cv2.warpAffine(a, M, size, flags=cv2.INTER_AREA), M


def fit(art_a, spr_mask, W):
    """grid search (scale, aspect, rotation, flip) with FFT translation; returns (score, flip, M art->W-res)"""
    H, Wd = spr_mask.shape
    size = (Wd * W, H * W)
    tgt = cv2.resize(spr_mask.astype(np.float32), size, interpolation=cv2.INTER_NEAREST)
    ys, xs = np.nonzero(spr_mask)
    sh = (ys.max() + 1 - ys.min()) * W
    ccx, ccy = xs.mean() * W + W / 2, ys.mean() * W + W / 2
    ay, ax = np.nonzero(art_a > 0.5)
    red = min(1.0, 1.5 * sh / (ay.max() + 1 - ay.min()))
    art_a = cv2.resize(art_a.astype(np.float32), None, fx=red, fy=red, interpolation=cv2.INTER_AREA)
    ay, ax = np.nonzero(art_a > 0.5)
    s0 = sh / (ay.max() + 1 - ay.min())
    T = np.fft.rfft2(tgt)
    best = None
    for flip in (False, True):
        a = np.ascontiguousarray(art_a[:, ::-1] if flip else art_a).astype(np.float32)
        h, w = a.shape
        # art mask centroid offset relative to its centre
        my, mx = np.nonzero(a > 0.5)
        for ds in np.linspace(0.8, 1.2, 9):
            for asp in ([1.0] if os.environ.get('ASPECT1') else np.linspace(0.75, 1.25, 11)):
                for rot in range(-10, 11, 4):
                    s = s0 * ds
                    m, M = _warp_mask(a, s, asp, rot, size[0] / 2, size[1] / 2, size)
                    # correlation of m with tgt over translations
                    num = np.fft.irfft2(T * np.conj(np.fft.rfft2(m)), s=tgt.shape)
                    k = np.unravel_index(np.argmax(num), num.shape)
                    dy = k[0] if k[0] <= tgt.shape[0] // 2 else k[0] - tgt.shape[0]
                    dx = k[1] if k[1] <= tgt.shape[1] // 2 else k[1] - tgt.shape[1]
                    inter = num[k]
                    iou = inter / (tgt.sum() + m.sum() - inter + 1e-6)
                    if best is None or iou > best[0]:
                        M2 = M.copy(); M2[0, 2] += dx; M2[1, 2] += dy
                        best = (iou, flip, M2, (ds, asp, rot))
    print("  fit", round(float(best[0]), 3), best[3], "flip", best[1])
    M = best[2].copy(); M[:, :2] *= red
    return best[0], best[1], M


def rigid_field(flow, m, scale, step=6, sig=5.0):
    """as-rigid-as-possible version of a flow: weighted rotation+translation fits on overlapping
    patches (sigma `sig` sprite px), blended smoothly, so parts move and turn but never stretch."""
    Hh, Ww = flow.shape[:2]
    H, Wd = m.shape
    # fit on a reduced grid (1 sample per sprite px)
    fl = cv2.resize(flow, (Wd, H), interpolation=cv2.INTER_AREA)
    ys, xs = np.mgrid[0:H, 0:Wd].astype(np.float32)
    sx, sy = (xs + 0.5) * scale, (ys + 0.5) * scale
    dx, dy = sx + fl[..., 0], sy + fl[..., 1]
    gx, gy = np.meshgrid(np.arange(Ww, dtype=np.float32) + 0.5, np.arange(Hh, dtype=np.float32) + 0.5)
    accx = np.zeros((Hh, Ww), np.float32); accy = np.zeros_like(accx); accw = np.full_like(accx, 1e-6)
    mm = m > 0
    for cy in range(0, H + step, step):
        for cx in range(0, Wd + step, step):
            w = np.exp(-((xs - cx) ** 2 + (ys - cy) ** 2) / (2 * sig * sig)) * mm
            W = w.sum()
            if W < 3:
                continue
            msx, msy = (w * sx).sum() / W, (w * sy).sum() / W
            mdx, mdy = (w * dx).sum() / W, (w * dy).sum() / W
            ax, ay = sx - msx, sy - msy
            bx, by = dx - mdx, dy - mdy
            th = np.arctan2((w * (ax * by - ay * bx)).sum(), (w * (ax * bx + ay * by)).sum())
            th = float(np.clip(th, -0.35, 0.35))
            c, s_ = np.cos(th), np.sin(th)
            wh = np.exp(-((gx / scale - cx) ** 2 + (gy / scale - cy) ** 2) / (2 * sig * sig)).astype(np.float32)
            px, py = gx - msx, gy - msy
            accx += wh * (c * px - s_ * py + mdx)
            accy += wh * (s_ * px + c * py + mdy)
            accw += wh
    mx, my = accx / accw - 0.5, accy / accw - 0.5
    # outside every patch: identity
    far = accw < 1e-3
    mx[far] = gx[far] - 0.5; my[far] = gy[far] - 0.5
    return mx.astype(np.float32), my.astype(np.float32)


def recolour(warp, spr, m, scale):
    """local linear colour transfer (guided-filter style) of the aligned art onto the sprite's palette"""
    H, Wd = spr.shape[:2]
    art_lo = cv2.resize(warp, (Wd, H), interpolation=cv2.INTER_AREA)
    g = lambda x: cv2.GaussianBlur(x, (0, 0), 2.5)
    wm = g(m) + 1e-4
    mu_a = g(art_lo * m[..., None]) / wm[..., None]
    mu_s = g(spr * m[..., None]) / wm[..., None]
    va = g(art_lo ** 2 * m[..., None]) / wm[..., None] - mu_a ** 2
    cov = g(art_lo * spr * m[..., None]) / wm[..., None] - mu_a * mu_s
    aa = np.clip(cov / (va + 0.004), 0.0, 3.0)
    bb = mu_s - aa * mu_a
    up = lambda x: cv2.resize(x, (Wd * scale, H * scale), interpolation=cv2.INTER_CUBIC)
    return np.clip(up(aa) * warp + up(bb), 0, 1)


def main():
    nat_p, art_p, base_p, scale, out_p = sys.argv[1:6]
    dbg = sys.argv[6] if len(sys.argv) > 6 else None
    scale = int(scale)
    nat = np.array(Image.open(nat_p).convert("RGBA")).astype(np.float32) / 255
    H, Wd = nat.shape[:2]
    base = np.array(Image.open(base_p).convert("RGBA").resize((Wd * scale, H * scale), Image.LANCZOS)).astype(np.float32) / 255
    art_rgb, art_a = load_art(art_p)
    out = base.copy()
    W = max(scale, 8)  # fitting resolution
    cache = {}
    for k, fm in enumerate(figures(nat[..., 3])):
        key = fm.tobytes()
        r = cache.get(key) or fit(art_a, fm, W)
        cache[key] = r
        if r is None:
            print("figure", k, "no fit"); continue
        cc, flip, F = r
        print(f"figure {k}: ecc {cc:.3f} flip {flip}")
        rgb = art_rgb[:, ::-1] if flip else art_rgb
        a = art_a[:, ::-1] if flip else art_a
        F2 = F.copy(); F2[:, :] *= scale / W  # to output resolution
        s_eff = np.sqrt(abs(np.linalg.det(F2[:, :2])))
        pre = max(0.0, 0.5 / s_eff)
        rgbp = cv2.GaussianBlur(rgb, (0, 0), pre) if pre > 0.3 else rgb
        warp = cv2.warpAffine(rgbp, F2, (Wd * scale, H * scale), flags=cv2.INTER_AREA if s_eff < 1 else cv2.INTER_CUBIC)
        wa = cv2.warpAffine(a, F2, (Wd * scale, H * scale), flags=cv2.INTER_LINEAR)
        spr = nat[..., :3]
        m = fm.astype(np.float32)
        rec0 = recolour(warp, spr, m, scale)
        # local refinement: dense flow from the sprite to the recoloured art, heavily smoothed
        sp_hi = cv2.resize(spr * m[..., None], (Wd * scale, H * scale), interpolation=cv2.INTER_NEAREST)
        sp_hi = cv2.GaussianBlur(sp_hi, (0, 0), 0.6 * scale)
        rc = cv2.GaussianBlur(rec0 * np.clip(wa, 0, 1)[..., None], (0, 0), 0.6 * scale)
        gray = lambda x: (np.clip(x.mean(2), 0, 1) * 255).astype(np.uint8)
        dis = cv2.DISOpticalFlow_create(cv2.DISOPTICAL_FLOW_PRESET_MEDIUM)
        flow = dis.calc(gray(sp_hi), gray(rc), None)
        flow = cv2.GaussianBlur(flow, (0, 0), 1.0 * scale)
        lim = 4.0 * scale
        flow = np.clip(flow, -lim, lim)
        if os.environ.get('NOFLOW'): flow[:] = 0
        mx, my = rigid_field(flow, m, scale)
        warp = cv2.remap(warp, mx, my, cv2.INTER_CUBIC, borderMode=cv2.BORDER_REPLICATE)
        wa = cv2.remap(wa, mx, my, cv2.INTER_LINEAR)
        print(f"  flow mean {float(np.abs(flow).mean() / scale):.2f} sprite px")
        rec = recolour(warp, spr, m, scale)
        up = lambda x: cv2.resize(x, (Wd * scale, H * scale), interpolation=cv2.INTER_CUBIC)
        if False:
            pass
        # agreement: where the recoloured art (at sprite res) disagrees with the sprite, keep the base
        rec_lo = cv2.resize(rec, (Wd, H), interpolation=cv2.INTER_AREA)
        err = np.abs(rec_lo - spr).mean(2)
        err = cv2.GaussianBlur(err, (0, 0), 1.0)
        trust = np.clip(1.0 - (err - 0.16) / 0.14, 0, 1) * m
        # close small holes (eyes, mouth: dark sprite texels vs coloured art detail)
        trust = cv2.GaussianBlur(cv2.morphologyEx(trust, cv2.MORPH_CLOSE, cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (7, 7))), (0, 0), 0.7) * m
        trust = np.clip(up(trust) * np.clip(wa * 1.5, 0, 1), 0, 1)[..., None]
        fig_hi = cv2.resize(fm.astype(np.float32), (Wd * scale, H * scale), interpolation=cv2.INTER_LINEAR)[..., None] > 0.2
        out[..., :3] = np.where(fig_hi, trust * rec + (1 - trust) * base[..., :3], out[..., :3])
        print(f"  mean trust {float(trust[fig_hi[...,0]].mean()):.2f}  lo err {float(err[fm].mean()):.3f}")
        if dbg:
            Image.fromarray((np.clip(rec, 0, 1) * 255).astype(np.uint8)).save(f"{dbg}_rec{k}.png")
            Image.fromarray((trust[..., 0] * 255).astype(np.uint8)).save(f"{dbg}_trust{k}.png")
    Image.fromarray((np.clip(out, 0, 1) * 255).astype(np.uint8), "RGBA").save(out_p)


if __name__ == "__main__":
    main()
