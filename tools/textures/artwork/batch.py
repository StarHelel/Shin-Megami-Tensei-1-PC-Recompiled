"""T081 batch: replace each named character figure with its official artwork.
usage: batch.py <scale> <out_dir> [limit]   (ONLY=<file of sheet names> to limit the run)"""
import json, os, sys, time
from concurrent.futures import ProcessPoolExecutor
import cv2, numpy as np
from PIL import Image
HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(os.path.dirname(HERE)))
# work folder (out of git: game-derived and third-party images): native/ (the game's sheets, make_pack.py --dump),
# mw/ (official artwork from the Megami Tensei Wiki), manual/ (hand-edited artwork), base/ (the pack before T081)
ROOT = os.environ.get('ARTWORK_DIR', os.path.join(REPO, 'cache', 'artwork'))
DATA = os.path.join(HERE, 'data')
sys.path.insert(0, HERE)
import refart, replace as rp


def _names(env, default):
    """per-sheet switches: a list of sheet names, from the env var's file or data/<default>"""
    p = os.environ.get(env, os.path.join(DATA, default))
    return set(open(p).read().split()) if p and os.path.exists(p) else set()


def _json(env, default):
    p = os.environ.get(env, os.path.join(DATA, default))
    return json.load(open(p)) if p and os.path.exists(p) else {}


def at(p):
    """artwork paths in data/*.json are relative to the work folder"""
    return p if os.path.isabs(p) else os.path.join(ROOT, p)


BASE = os.environ.get('BASE_DIR', os.path.join(ROOT, 'base')) + '/'
GROUND = _names('GROUND', 'ground.txt')        # feet stand on the sprite's ground shadow
HMATCH = _names('HMATCH', 'hmatch.txt')        # keep the original sprite's height
RIMFIX = _names('RIMFIX', 'rimfix.txt')        # darken light rims left by the cut-out
KEEPTHIN = _names('KEEPTHIN', 'keepthin.txt')  # keep hair-thin lines (a violin bow)
NOSHADOW = _names('NOSHADOW', 'noshadow.txt')  # no ground shadow bar
NOFLIP = _names('NOFLIP', 'noflip.txt')        # never mirror the artwork
MODEL_B = _names('MODEL_B', 'model_b.txt')     # colours from the sprite, not the artwork
FULLBAR = _names('FULLBAR', 'fullbar.txt')     # shadow bar across the whole width of the sprite's ground row
FRAMES = {k: {f: at(p) for f, p in v.items()} for k, v in _json('FRAMES', 'frames.json').items()}
BASE_FALLBACK = os.path.join(REPO, 'textures', 'SLPS-03170', 'replacements') + '/'

_art_cache = {}
def art(p, like=None):
    """like: trim with the content box of that artwork instead (per-frame variants on the same canvas)"""
    key = (p, like)
    if key not in _art_cache:
        rgb, a = refart.load_art(p)
        # trim to content
        ys, xs = np.nonzero((refart.load_art(like)[1] if like else a) > 0.5)
        pad = 4
        y0, y1, x0, x1 = max(0, ys.min() - pad), ys.max() + pad, max(0, xs.min() - pad), xs.max() + pad
        _art_cache[key] = (np.ascontiguousarray(rgb[y0:y1, x0:x1]), np.ascontiguousarray(a[y0:y1, x0:x1]))
    return _art_cache[key]


def corr_best(tgt, m):
    T = np.fft.rfft2(tgt)
    num = np.fft.irfft2(T * np.conj(np.fft.rfft2(m)), s=tgt.shape)
    k = np.unravel_index(np.argmax(num), num.shape)
    dy = k[0] if k[0] <= tgt.shape[0] // 2 else k[0] - tgt.shape[0]
    dx = k[1] if k[1] <= tgt.shape[1] // 2 else k[1] - tgt.shape[1]
    inter = num[k]
    return inter / (tgt.sum() + m.sum() - inter + 1e-6), dx, dy


def fast_fit(a_full, fm):
    """coarse-to-fine similarity fit (scale, rotation, flip, translation) of art mask onto figure mask.
    returns (iou, flip, M art->sprite-px)"""
    H, Wd = fm.shape
    ys, xs = np.nonzero(fm); sh = ys.max() + 1 - ys.min()
    best = None
    upright = os.environ.get('UPRIGHT', '1') == '1'
    for W, scales, rots, prev in ((2, np.linspace(0.75, 1.3, 12), [0] if upright else range(-12, 13, 4), None), (6, None, None, True)):
        size = (Wd * W, H * W)
        tgt = cv2.resize(fm.astype(np.float32), size, interpolation=cv2.INTER_NEAREST)
        ay, ax = np.nonzero(a_full > 0.5)
        red = min(1.0, 1.6 * sh * W / (ay.max() + 1 - ay.min()))
        a_red = cv2.resize(a_full.astype(np.float32), None, fx=red, fy=red, interpolation=cv2.INTER_AREA)
        ah = np.ptp(np.nonzero(a_red > 0.5)[0]) + 1
        s0 = sh * W / ah
        if prev:
            _, fl0, _, (ds0, rot0) = best
            combos = [(fl0, ds0 * d, rot0 + r) for d in np.linspace(0.96, 1.04, 5) for r in ((0,) if upright else (-2, -1, 0, 1, 2))]
        else:
            combos = [(f, d, r) for f in ((False,) if os.environ.get('NOFLIP_NOW') == '1' else (False, True)) for d in scales for r in rots]
        cur = None
        for fl, ds, rot in combos:
            a = np.ascontiguousarray(a_red[:, ::-1]) if fl else a_red
            m, M = refart._warp_mask(a, s0 * ds, 1.0, rot, size[0] / 2, size[1] / 2, size)
            iou, dx, dy = corr_best(tgt, m)
            if cur is None or iou > cur[0]:
                M2 = M.copy(); M2[0, 2] += dx; M2[1, 2] += dy
                cur = (iou, fl, M2, (ds, rot))
        # express M relative to the full-size art and sprite px: x_sprite = (M2 @ [red*x_art]) / W
        iou, fl, M2, prm = cur
        Mf = M2.copy(); Mf[:, :2] *= red; Mf /= W
        best = (iou, fl, Mf, prm)
    if os.environ.get('FITLOG'): print('fit', best[0], best[3], 'flip', best[1], flush=True)
    return best[0], best[1], best[2]


def place(nat, figs, k, fm, rgb_full, a_full, flip, M, base, scale, mode='art', fixed=False, colour_src=None, ground=False, hmatch=False, keepthin=False):
    HMATCH_ON = hmatch
    """put the art for figure k (M: art->sprite px) into base (scale x), recoloured; returns new base"""
    H, Wd = nat.shape[:2]
    rgb = rgb_full[:, ::-1] if flip else rgb_full
    a = a_full[:, ::-1] if flip else a_full
    F2 = None
    s_eff = None
    boxes = []
    for f in figs:
        yy, xx = np.nonzero(f); boxes.append((xx.min(), xx.max() + 1, yy.min(), yy.max() + 1))
    x0, x1, y0, y1 = boxes[k]
    # slot: halfway to neighbouring figures that overlap vertically
    others = [b for i, b in enumerate(boxes) if i != k and not (b[3] <= y0 or b[2] >= y1)]
    left = max([b[1] for b in others if b[1] <= x0] + [None], key=lambda v: -1 if v is None else v)
    right = min([b[0] for b in others if b[0] >= x1] + [None], key=lambda v: 10 ** 9 if v is None else v)
    lo = 0 if left is None else (x0 + left) // 2
    hi = Wd if right is None else (x1 + right + 1) // 2
    others_v = [b for i, b in enumerate(boxes) if i != k and (b[3] <= y0 or b[2] >= y1) and not (b[1] <= x0 or b[0] >= x1)]
    top = max([b[3] for b in others_v if b[3] <= y0] + [None], key=lambda v: -1 if v is None else v)
    bot = min([b[2] for b in others_v if b[2] >= y1] + [None], key=lambda v: 10 ** 9 if v is None else v)
    to = 0 if top is None else (y0 + top) // 2
    bo = H if bot is None else (y1 + bot + 1) // 2
    slot = np.zeros((H * scale, Wd * scale), np.float32); slot[to * scale:bo * scale, lo * scale:hi * scale] = 1
    # keep the whole artwork inside this figure's space: shrink (anchored at the feet) and shift if needed
    # (fixed: M was already settled on another animation frame and must be reused as is)
    ys_, xs_ = np.nonzero(a > 0.5)
    pts = np.array([[xs_.min(), ys_.min()], [xs_.max() + 1, ys_.min()], [xs_.min(), ys_.max() + 1], [xs_.max() + 1, ys_.max() + 1]], np.float64)
    q = pts @ M[:, :2].T + M[:, 2]
    bx0, by0 = q.min(0); bx1, by1 = q.max(0)
    m_ = 1.0 if fixed else 0.5
    f = 1.0 if fixed else min(1.0, (hi - lo - 2 * m_) / max(1e-6, bx1 - bx0), (bo - to - 2 * m_) / max(1e-6, by1 - by0))
    cx = (bx0 + bx1) / 2
    S = np.array([[f, 0, cx - f * cx], [0, f, by1 - f * by1], [0, 0, 1]])
    M = (S @ np.vstack([M, [0, 0, 1]]))[:2]
    q = pts @ M[:, :2].T + M[:, 2]
    bx0, by0 = q.min(0); bx1, by1 = q.max(0)
    dx = (lo + m_ - bx0) if bx0 < lo + m_ else ((hi - m_ - bx1) if bx1 > hi - m_ else 0)
    dy = (to + m_ - by0) if by0 < to + m_ else ((bo - m_ - by1) if by1 > bo - m_ else 0)
    M = M.copy(); M[0, 2] += dx; M[1, 2] += dy
    shrink = f
    if ground and not fixed:
        # feet on the ground: the artwork's lowest point goes where the sprite's feet are (above its shadow)
        from shadow import shadow_mask
        body = fm & ~shadow_mask(nat)
        if body.any():
            q = pts @ M[:, :2].T + M[:, 2]
            sm = shadow_mask(nat).copy(); sm[:, :lo] = False; sm[:, hi:] = False
            tgt = (np.nonzero(sm)[0].mean() + 0.5) if sm.any() else (np.nonzero(body)[0].max() + 1)
            M = M.copy(); M[1, 2] += tgt - q[:, 1].max()
            # moved down onto the shadow: if the head now leaves the figure's space, shrink about the feet
            q = pts @ M[:, :2].T + M[:, 2]
            top_lim = float(np.nonzero(body)[0].min()) if HMATCH_ON else to + m_
            if q[:, 1].min() < top_lim:
                g2 = (tgt - top_lim) / max(1e-6, tgt - q[:, 1].min())
                fx = (q[:, 0].min() + q[:, 0].max()) / 2
                S2 = np.array([[g2, 0, fx - g2 * fx], [0, g2, tgt - g2 * tgt], [0, 0, 1]])
                M = (S2 @ np.vstack([M, [0, 0, 1]]))[:2]; shrink *= g2
    F2 = M * scale
    s_eff = np.sqrt(abs(np.linalg.det(F2[:, :2])))
    pre = 0.5 / s_eff
    rgbp = cv2.GaussianBlur(rgb, (0, 0), pre) if pre > 0.3 else rgb
    ap = cv2.GaussianBlur(a, (0, 0), pre) if pre > 0.3 else a
    size = (Wd * scale, H * scale)
    warp = cv2.warpAffine(rgbp, F2, size, flags=cv2.INTER_AREA if s_eff < 1 else cv2.INTER_CUBIC)
    wa = np.clip(cv2.warpAffine(ap, F2, size, flags=cv2.INTER_LINEAR), 0, 1)
    art_lo = cv2.resize(warp, (Wd, H), interpolation=cv2.INTER_AREA)
    wa_lo = cv2.resize(wa, (Wd, H), interpolation=cv2.INTER_AREA)
    cnat, cfm = colour_src if colour_src is not None else (nat, fm)
    both = (wa_lo > 0.9) & cfm
    if both.sum() < 20:
        return None, (1.0, 1.0, M)
    rec = rp.sharpen(rp.colour_map(art_lo, cnat[..., :3], both, warp, mode=mode), scale)
    fig_hi = cv2.resize(fm.astype(np.float32), size, interpolation=cv2.INTER_NEAREST) > 0.5
    out = base.copy()
    # remove the old figure including the soft fringe the upscaler left around it
    rad = max(1, int(round(1.5 * scale)))
    fig_wide = cv2.dilate(fig_hi.astype(np.uint8), cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (2 * rad + 1, 2 * rad + 1))) > 0
    out[fig_wide & (slot > 0), 3] = 0
    am = ((wa * slot) > 0.5).astype(np.uint8)
    n_, lab_, st_, _ = cv2.connectedComponentsWithStats(am, connectivity=8)
    # drop stray specks and the dotted/faint outlines of the artwork: keep only pieces that are
    # sizeable relative to the main body, then open away hair-thin lines
    areas = st_[1:, cv2.CC_STAT_AREA] if n_ > 1 else np.array([0])
    keep_min = max((1.5 * scale) ** 2, 0.03 * float(areas.max()))
    big = np.zeros(n_, bool); big[1:] = areas >= keep_min
    am = big[lab_].astype(np.uint8)
    ker = max(3, int(round(0.6 * scale)) | 1)
    am2 = am.copy() if keepthin else cv2.morphologyEx(am, cv2.MORPH_OPEN, cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (ker, ker)))
    n2, lab2, st2, _ = cv2.connectedComponentsWithStats(am2, connectivity=8)
    if n2 > 1:
        a2 = st2[1:, cv2.CC_STAT_AREA]; k2 = np.zeros(n2, bool); k2[1:] = a2 >= max((1.5 * scale) ** 2, 0.03 * float(a2.max()))
        am = k2[lab2].astype(np.uint8)
    aa = am.astype(bool)
    out[aa, :3] = rec[aa]
    out[aa, 3] = 1
    cut = float(wa.sum() - (wa * slot).sum()) / max(1.0, float(wa.sum()))
    return out, (cut, shrink, M)


def frame_offset(nat, fa, fb):
    """sprite-px shift that maps frame a onto frame b: bbox offset, refined by matching colours"""
    ya, xa = np.nonzero(fa); yb, xb = np.nonzero(fb)
    bx = int(round(np.median(xb) - np.median(xa))); by = int(yb.max() - ya.max())
    H, W = fa.shape
    rgb = nat[..., :3]; al = nat[..., 3] > 0.5
    best = (1e9, bx, by)
    for dy in range(by - 3, by + 4):
        for dx in range(bx - 3, bx + 4):
            ys, xs = ya + dy, xa + dx
            ok = (ys >= 0) & (ys < H) & (xs >= 0) & (xs < W)
            ys, xs, y0, x0 = ys[ok], xs[ok], ya[ok], xa[ok]
            m = al[ys, xs] & fb[ys, xs]
            if m.sum() < 0.3 * len(ya):
                continue
            d = np.abs(rgb[y0[m], x0[m]] - rgb[ys[m], xs[m]]).mean() + 0.5 * (1 - m.mean())
            if d < best[0]:
                best = (d, dx, dy)
    return float(best[1]), float(best[2])


def full_bar(out, nat, nfig, s):
    """fill the ground-shadow row under the feet across the sprite's own ground row, one span per frame
    (the artwork's foot can cover part of the bar where the sprite's foot was not)"""
    W = nat.shape[1]; y = np.nonzero(nat[..., 3].any(1))[0].max()
    for i in range(max(1, nfig)):
        xs = np.nonzero(nat[y, i * W // nfig:(i + 1) * W // nfig, 3])[0] + i * W // nfig
        if not len(xs):
            continue
        for r in range(y * s, (y + 1) * s):
            seg = out[r, xs.min() * s:(xs.max() + 1) * s]
            dark = (seg[:, 3] > 200) & (seg[:, :3].max(1) < 60)
            col = seg[dark].mean(0).astype(np.uint8) if dark.any() else np.array([20, 16, 18, 255], np.uint8)
            seg[seg[:, 3] < 10] = col


def job(args):
    name, info, scale, out_dir = args
    t = time.time()
    os.environ['NOFLIP_NOW'] = '1' if name in NOFLIP else '0'
    nat = np.array(Image.open(os.path.join(ROOT, 'native', name + '.png')).convert('RGBA')).astype(np.float32) / 255
    H, Wd = nat.shape[:2]
    base = np.array(Image.open(BASE + name + '.png' if os.path.exists(BASE + name + '.png') else BASE_FALLBACK + name + '.png').convert('RGBA').resize((Wd * scale, H * scale), Image.LANCZOS)).astype(np.float32) / 255
    figs = refart.figures(nat[..., 3])
    base0 = base.copy()
    rep = []
    fits = {}
    for k, fm in enumerate(figs):
        best = None
        for p in info['art']:
            rgb, a = art(p)
            iou, fl, M = fast_fit(a, fm)
            if best is None or iou > best[0]:
                best = (iou, fl, M, p)
        if best is not None:
            fits[k] = best
    # animation frames: figures drawn with the same art share one fit (the best one), moved by the
    # frame-to-frame offset of the original sprite, so the animation does not jump between poses
    groups = {}
    for k, v in fits.items():
        groups.setdefault(v[3], []).append(k)
    order = []
    shared = {}
    for p, ks in groups.items():
        ref = max(ks, key=lambda k: int(figs[k].sum()))
        order.append(ref)
        for j in ks:
            if j != ref:
                shared[j] = (ref, frame_offset(nat, figs[ref], figs[j]))
                order.append(j)
    finalM = {}
    for k in order:
        fm = figs[k]
        iou, fl, M, p = fits[k]
        fixed = False
        if k in shared:
            ref, (tx, ty) = shared[k]
            if ref not in finalM:
                continue
            iou, fl, M0 = fits[ref][0], fits[ref][1], finalM[ref]
            M = M0.copy(); M[0, 2] += tx; M[1, 2] += ty
            fixed = True
        if fits[k if k not in shared else shared[k][0]][0] < float(os.environ.get('MIN_IOU', '0')):
            rep.append({'fig': k, 'art': os.path.basename(p), 'iou': round(float(iou), 3), 'used': False})
            continue
        rgb, a = art(p)
        # per-frame artwork (same canvas as p, so the shared fit still applies), e.g. a wingless frame
        ov = FRAMES.get(name, {}).get(str(k))
        if ov:
            rgb, a = art(ov, like=p)
        import re as _re
        norm = lambda t: _re.sub(r'[^a-z0-9]', '', t.lower())
        an = norm(_re.sub(r'^SMT1_(PS_|SFC_)?', '', os.path.splitext(os.path.basename(p))[0]).replace('_Artwork', ''))
        own = an in {norm(x) for x in info['names']} or any(len(norm(x)) > 3 and norm(_re.sub(r'_(Boss|\d+)$', '', x)) in an for x in info['names'])
        mode = ('art' if own else 'spatial') if name in MODEL_B else os.environ.get('CMAP', 'art')
        csrc = None
        if k in shared:
            # colours come from the reference frame moved onto this one, so every frame matches
            tx, ty = shared[k][1]
            T = np.float32([[1, 0, tx], [0, 1, ty]])
            Hn, Wn = nat.shape[:2]
            csrc = (cv2.warpAffine(nat, T, (Wn, Hn), flags=cv2.INTER_NEAREST),
                    cv2.warpAffine(figs[shared[k][0]].astype(np.uint8), T, (Wn, Hn), flags=cv2.INTER_NEAREST) > 0)
        nb, cs = place(nat, figs, k, fm, rgb, a, fl, M, base, scale, mode, fixed=fixed, colour_src=csrc, ground=name in GROUND, hmatch=name in HMATCH, keepthin=name in KEEPTHIN)
        cut, shrink, Mf = cs if isinstance(cs, tuple) and len(cs) == 3 else (1.0, 1.0, M)
        used = nb is not None and cut < 0.15
        if used:
            base = nb
            finalM[k] = Mf
        rep.append({'fig': k, 'art': os.path.basename(p), 'iou': round(float(iou), 3), 'cut': round(float(cut), 3), 'shrink': round(float(shrink), 3), 'used': bool(used), 'colours': 'arte' if mode == 'art' else 'sprite', 'rot': round(float(np.degrees(np.arctan2(M[1, 0], M[0, 0]))), 1), 'frame_of': shared[k][0] if k in shared else None})
    rep.sort(key=lambda r: r['fig'])
    # the ground shadow of the original sprite goes back under the artwork when the old figure's
    # removal took it away (shadow touching the feet)
    from shadow import shadow_mask
    sm = shadow_mask(nat)
    if sm.any() and name not in NOSHADOW and not os.environ.get('NOBAR'):  # NOBAR: figures only (frames.py draws the shadow)
        # one clean ground shadow per figure: the sprite's shadow fragments are merged into a single flat bar,
        # widened to reach under the new artwork's feet; old shadow pixels are never copied back
        grp = cv2.dilate(sm.astype(np.uint8), np.ones((1, 25), np.uint8))
        ng, lg = cv2.connectedComponents(grp, connectivity=8)
        sel = base0[..., 3] > 0.5
        smh_all = cv2.resize(sm.astype(np.uint8), (Wd * scale, H * scale), interpolation=cv2.INTER_NEAREST) > 0
        col = base0[..., :3][smh_all & sel].mean(0) if (smh_all & sel).any() else np.array([0.07, 0.07, 0.09])
        bar = np.zeros((H * scale, Wd * scale), np.float32)
        for g in range(1, ng):
            ys, xs = np.nonzero((lg == g) & sm)
            if not len(ys):
                continue
            y0s, y1s = ys.min(), ys.max() + 1
            xa, xb = xs.min(), xs.max() + 1
            feet = base[max(0, (y0s - 3) * scale):y1s * scale, xa * scale - 3 * scale if xa >= 3 else 0:min(Wd, xb + 3) * scale, 3] > 0.5
            if feet.any():
                fx = np.nonzero(feet.any(0))[0] + (xa * scale - 3 * scale if xa >= 3 else 0)
                xa = min(xa, max(0, int(fx.min() // scale) - 1)); xb = max(xb, min(Wd, int(fx.max() // scale) + 2))
            X0, X1, Y0, Y1 = xa * scale, xb * scale, y0s * scale, y1s * scale
            xx = np.arange(X1 - X0, dtype=np.float32)
            taper = np.clip(np.minimum(xx + 0.5, (X1 - X0) - xx - 0.5) / max(1.0, scale * 1.0), 0, 1)
            bar[Y0:Y1, X0:X1] = np.maximum(bar[Y0:Y1, X0:X1], taper[None, :])
        sh = np.concatenate([np.broadcast_to(col, bar.shape + (3,)), bar[..., None]], 2)
        sa = sh[..., 3:4]; ca = base[..., 3:4]
        oa = ca + sa * (1 - ca)
        base = np.concatenate([(base[..., :3] * ca + sh[..., :3] * sa * (1 - ca)) / np.maximum(oa, 1e-6), oa], 2)
    if name in NOSHADOW:
        # figures cut at the hips: nothing below the original sprite's bottom row
        yb = np.nonzero(nat[..., 3].any(1))[0]
        if len(yb): base[(yb.max() + 1) * scale:, :, 3] = 0
        nk, lk, sk, _ = cv2.connectedComponentsWithStats((base[..., 3] > 0.05).astype(np.uint8), connectivity=8)
        for i in range(1, nk):
            if sk[i, cv2.CC_STAT_AREA] < (2 * scale) ** 2: base[lk == i, 3] = 0
    if name in NOSHADOW or name in RIMFIX:
        # light rim on dark hair (sharpening halo / white background left in the art): take the dark neighbour colour
        for _ in range(2):
            m = base[..., 3] > 0.5
            rim = m & ~(cv2.erode(m.astype(np.uint8), np.ones((3, 3), np.uint8)) > 0)
            lum = base[..., :3] @ np.array([0.3, 0.55, 0.15], np.float32)
            lm = np.where(m, lum, 9.0).astype(np.float32)
            mn = cv2.erode(lm, np.ones((3, 3), np.uint8))
            fix = rim & (mn < 0.3) & (lum > mn + 0.12)
            if not fix.any(): break
            ys, xs = np.nonzero(fix)
            for y, x in zip(ys, xs):
                y0, x0 = max(0, y - 1), max(0, x - 1)
                win = lm[y0:y + 2, x0:x + 2]; j = np.unravel_index(np.argmin(win), win.shape)
                base[y, x, :3] = base[y0 + j[0], x0 + j[1], :3]
    # sides where the original sprite is empty stay empty (no art touching the texture edge)
    na = nat[..., 3] > 0.01
    if not na[0].any(): base[:scale, :, 3] = 0
    if not na[-1].any(): base[-scale:, :, 3] = 0
    if not na[:, 0].any(): base[:, :scale, 3] = 0
    if not na[:, -1].any(): base[:, -scale:, 3] = 0
    out = (np.clip(base, 0, 1) * 255).astype(np.uint8)
    if name in FULLBAR:
        full_bar(out, (nat * 255).astype(np.uint8), len(figs), scale)
    Image.fromarray(out, 'RGBA').save(os.path.join(out_dir, name + '.png'))
    return name, info['names'], rep, round(time.time() - t, 1)


if __name__ == '__main__':
    scale = int(sys.argv[1]); out_dir = sys.argv[2]; lim = int(sys.argv[3]) if len(sys.argv) > 3 else None
    os.makedirs(out_dir, exist_ok=True)
    plan = _json('PLAN', 'plan.json')['plan']
    only = set(open(os.environ['ONLY']).read().split()) if os.environ.get('ONLY') else None
    manual = _json('MANUAL', 'manual.json')
    for n, arts in manual.items():
        plan.setdefault(n, {'names': [], 'art': []})['art'] = arts
    for v in plan.values():
        v['art'] = [at(p.replace('\\', '/')) for p in v['art']]
    items = [(n, v, scale, out_dir) for n, v in plan.items() if v['art'] and (only is None or n in only)][:lim]
    report = {}
    with ProcessPoolExecutor(max(1, (os.cpu_count() or 4) - 2)) as ex:
        for i, (n, names, rep, dt) in enumerate(ex.map(job, items, chunksize=1)):
            report[n] = {'names': names, 'figs': rep}
            print(f"{i + 1}/{len(items)} {dt:5.1f}s {','.join(names)[:40]:40s} " + ' '.join(f"{r['iou']:.2f}{'' if r['used'] else 'x'}" for r in rep), flush=True)
    json.dump(report, open(os.path.join(out_dir, 'report.json'), 'w'), indent=1)
