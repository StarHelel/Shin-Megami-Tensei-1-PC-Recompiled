"""Full replacement: official art (own silhouette, no deformation) placed over each sprite figure,
recoloured to the sprite's palette with a global soft colour mapping learned from the overlap.
usage: replace.py native.png art.png base.png scale out.png"""
import os, sys
import cv2
import numpy as np
from PIL import Image
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
os.environ["ASPECT1"] = "1"
import refart


def colour_map(art_lo, spr, both, art_hi, k=14, mode=None):
    mode = mode or os.environ.get("CMAP", "lab")
    if mode == "lab":
        return colour_map_lab(art_lo, spr, both, art_hi, k)
    if mode == "art":
        return np.clip(art_hi, 0, 1)
    if mode == "spatial":
        return colour_spatial(spr, both, art_hi)
    return colour_map_off(art_lo, spr, both, art_hi, k)


def colour_map_lab(art_lo, spr, both, art_hi, k=14):
    """per colour group, match median and spread in Lab (lightness and chroma), soft-blended; ink stays ink"""
    lab = lambda x: cv2.cvtColor(np.ascontiguousarray(x, np.float32), cv2.COLOR_RGB2Lab)
    X = lab(art_lo)[both].reshape(-1, 3); Y = lab(spr)[both].reshape(-1, 3)
    k = min(k, max(2, len(X) // 20))
    _, labl, cen = cv2.kmeans(X, k, None, (cv2.TERM_CRITERIA_EPS | cv2.TERM_CRITERIA_MAX_ITER, 50, 1e-3), 4, cv2.KMEANS_PP_CENTERS)
    labl = labl.ravel()
    gx, gy, ga = [], [], []
    for i in range(k):
        sel = labl == i
        if sel.sum() < 3:
            gx.append(cen[i]); gy.append(cen[i]); ga.append(np.ones(3, np.float32)); continue
        mx, my = np.median(X[sel], 0), np.median(Y[sel], 0)
        sx = np.median(np.abs(X[sel] - mx), 0) + 1.0; sy = np.median(np.abs(Y[sel] - my), 0) + 1.0
        gx.append(mx); gy.append(my); ga.append(np.clip(sy / sx, 0.6, 1.6))
    gx, gy, ga = map(lambda v: np.array(v, np.float32), (gx, gy, ga))
    P = lab(art_hi).reshape(-1, 3)
    d = (((P[:, None, :] - cen[None]) / np.array([1.0, 1.0, 1.0], np.float32)) ** 2).sum(2)
    w = np.exp(-(d - d.min(1, keepdims=True)) / (2 * 12.0 ** 2)); w /= w.sum(1, keepdims=True)
    Q = np.einsum('nk,nkc->nc', w, gy[None] + (P[:, None, :] - gx[None]) * ga[None])
    keep_dark = np.clip((P[:, :1] - 10) / 18, 0, 1)
    Q = keep_dark * Q + (1 - keep_dark) * P
    out = cv2.cvtColor(Q.reshape(art_hi.shape).astype(np.float32), cv2.COLOR_Lab2RGB)
    return np.clip(out, 0, 1)


def colour_spatial(spr, both, art_hi):
    """colour taken from the sprite at the same place (extrapolated outside it), detail and shading from the art"""
    lab = lambda x: cv2.cvtColor(np.ascontiguousarray(x, np.float32), cv2.COLOR_RGB2Lab)
    Hh, Ww = art_hi.shape[:2]; H, W = spr.shape[:2]; sc = Ww / W
    m = cv2.resize(both.astype(np.float32), (Ww, Hh), interpolation=cv2.INTER_NEAREST)
    S = lab(cv2.resize(spr, (Ww, Hh), interpolation=cv2.INTER_NEAREST))
    A = lab(art_hi)
    def g(x, s):
        return cv2.GaussianBlur(x, (0, 0), s * sc)
    def nconv(x, s):
        w = g(m, s) + 1e-5
        return g(x * (m[..., None] if x.ndim == 3 else m), s) / (w[..., None] if x.ndim == 3 else w)
    # extrapolate sprite colour field: fine where known, coarser further away
    fine, coarse = nconv(S, 1.2), nconv(S, 6.0)
    wf = np.clip(g(m, 1.2) * 3, 0, 1)[..., None]
    Sf = wf * fine + (1 - wf) * coarse
    am = np.ones_like(m)
    ga = lambda x, s: cv2.GaussianBlur(x, (0, 0), s * sc)
    muA = ga(A, 2.0)
    sdA = np.sqrt(np.maximum(ga(A[..., 0] ** 2, 2.0) - muA[..., 0] ** 2, 1.0))
    muS = Sf
    sdS = np.sqrt(np.maximum(nconv(S[..., 0] ** 2, 2.0) - nconv(S, 2.0)[..., 0] ** 2, 1.0))
    sdS = wf[..., 0] * sdS + (1 - wf[..., 0]) * np.median(sdS)
    L = muS[..., 0] + (A[..., 0] - muA[..., 0]) * np.clip(sdS / sdA, 0.6, 1.8)
    ab = muS[..., 1:] + 0.35 * (A[..., 1:] - muA[..., 1:])
    Q = np.dstack([np.clip(L, 0, 100), ab]).astype(np.float32)
    ink = np.clip((A[..., :1] - 10) / 18, 0, 1)
    Q = ink * Q + (1 - ink) * A
    return np.clip(cv2.cvtColor(Q, cv2.COLOR_Lab2RGB), 0, 1)


def sharpen(img, scale, amount=None):
    # 480p previews get a stronger push; at 4K the art is already downscaled from a larger
    # original, so a milder unsharp mask keeps it crisp without halos
    if amount is None:
        amount = 0.7 if scale <= 2 else 0.4
    s = max(0.7, 0.18 * scale)
    return np.clip(img + amount * (img - cv2.GaussianBlur(img, (0, 0), s)), 0, 1)


def colour_map_off(art_lo, spr, both, art_hi, k=14):
    """soft k-means mapping art colour -> sprite colour, applied as an offset (keeps the art's detail)"""
    X = art_lo[both].reshape(-1, 3).astype(np.float32)
    Y = spr[both].reshape(-1, 3).astype(np.float32)
    k = min(k, max(2, len(X) // 20))
    _, lab, cen = cv2.kmeans(X, k, None, (cv2.TERM_CRITERIA_EPS | cv2.TERM_CRITERIA_MAX_ITER, 50, 1e-4), 4, cv2.KMEANS_PP_CENTERS)
    lab = lab.ravel()
    off = np.array([(np.median(Y[lab == i], 0) - np.median(X[lab == i], 0)) if (lab == i).sum() > 2 else np.zeros(3) for i in range(k)], np.float32)
    P = art_hi.reshape(-1, 3)
    d = ((P[:, None, :] - cen[None]) ** 2).sum(2)
    w = np.exp(-(d - d.min(1, keepdims=True)) / (2 * 0.06 ** 2))
    w /= w.sum(1, keepdims=True)
    lum = P.mean(1, keepdims=True)
    keep_dark = np.clip((lum - 0.08) / 0.17, 0, 1)  # ink lines stay ink
    return np.clip(P + keep_dark * (w @ off), 0, 1).reshape(art_hi.shape)


def main():
    nat_p, art_p, base_p, scale, out_p = sys.argv[1:6]
    scale = int(scale)
    nat = np.array(Image.open(nat_p).convert("RGBA")).astype(np.float32) / 255
    H, Wd = nat.shape[:2]
    base = np.array(Image.open(base_p).convert("RGBA").resize((Wd * scale, H * scale), Image.LANCZOS)).astype(np.float32) / 255
    art_rgb, art_a = refart.load_art(art_p)
    out = base.copy()
    figs = refart.figures(nat[..., 3])
    boxes = []
    for fm in figs:
        ys, xs = np.nonzero(fm); boxes.append((xs.min(), xs.max() + 1))
    W = 8
    for k, fm in enumerate(figs):
        iou, flip, F = refart.fit(art_a, fm, W)
        rgb = art_rgb[:, ::-1] if flip else art_rgb
        a = art_a[:, ::-1] if flip else art_a
        F2 = F.copy(); F2 *= scale / W
        s_eff = np.sqrt(abs(np.linalg.det(F2[:, :2])))
        pre = 0.5 / s_eff
        rgbp = cv2.GaussianBlur(rgb, (0, 0), pre) if pre > 0.3 else rgb
        ap = cv2.GaussianBlur(a, (0, 0), pre) if pre > 0.3 else a
        size = (Wd * scale, H * scale)
        warp = cv2.warpAffine(rgbp, F2, size, flags=cv2.INTER_AREA if s_eff < 1 else cv2.INTER_CUBIC)
        wa = np.clip(cv2.warpAffine(ap, F2, size, flags=cv2.INTER_LINEAR), 0, 1)
        # this figure's horizontal slot: halfway to its neighbours (or the sheet edge)
        x0, x1 = boxes[k]
        left = max([b[1] for b in boxes if b[1] <= x0] + [0]); right = min([b[0] for b in boxes if b[0] >= x1] + [Wd])
        lo, hi = (x0 + left) // 2 if left else 0, (x1 + right + 1) // 2 if right < Wd else Wd
        slot = np.zeros((H * scale, Wd * scale), np.float32); slot[:, lo * scale:hi * scale] = 1
        # colours
        art_lo = cv2.resize(warp, (Wd, H), interpolation=cv2.INTER_AREA)
        wa_lo = cv2.resize(wa, (Wd, H), interpolation=cv2.INTER_AREA)
        both = (wa_lo > 0.9) & fm
        rec = colour_map(art_lo, nat[..., :3], both, warp)
        fig_hi = cv2.resize(fm.astype(np.float32), size, interpolation=cv2.INTER_NEAREST) > 0.5
        # remove the sprite figure, put the art
        out[fig_hi, 3] = 0
        am = ((wa * slot) > 0.5).astype(np.uint8)
        n_, lab_, st_, _ = cv2.connectedComponentsWithStats(am, connectivity=8)
        big = np.zeros(n_, bool); big[1:] = st_[1:, cv2.CC_STAT_AREA] >= (1.5 * scale) ** 2
        am = big[lab_].astype(np.uint8)
        am = cv2.morphologyEx(am, cv2.MORPH_OPEN, cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (3, 3)))
        aa = am.astype(np.float32)[..., None]
        out[..., :3] = np.where(aa > 0, rec, out[..., :3])
        out[..., 3] = np.maximum(out[..., 3], aa[..., 0])
        cut = float(wa[:, :lo * scale].sum() + wa[:, hi * scale:].sum()) / max(1.0, float(wa.sum()))
        print(f"figure {k}: iou {iou:.3f}, art cut by slot {cut*100:.1f}%")
    Image.fromarray((np.clip(out, 0, 1) * 255).astype(np.uint8), "RGBA").save(out_p)


if __name__ == "__main__":
    main()
