"""Battle sprites: two different frames per demon, and a size that fits the battle screen.

The game shows an enemy picture as a cell centred on screen row 82 (0x800273E8): 100x98 cells start at row 33, the
256x128 boss cells at row 18. The HP bar ends at row ~53 and the FIGHT/TALK buttons start at row 123, so a figure must
stay between those rows. target() squeezes the tall ones and keeps the order of sizes.

Frame 1 is the approved artwork sprite; frame 2 is an AI edit of it (data/motion.json: one small movement per demon).
  frames.py <out dir> [index ...]     (run in the repository root)
Inputs in cache/artwork: final/ (approved sheets), native/, frames/in/<i>.png (frame 1 on magenta),
frames/out/<i>_s<seed>.png (AI frames), frames/meta.json (index -> sheet), data/frames_pick.json (index -> seed).
"""
import json, os, sys
import cv2, numpy as np
from PIL import Image
from scipy import ndimage as nd
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from shadow import shadow_mask

W = 'cache/artwork/frames'
DATA = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'data')
S = 9                                          # output scale
SMALL = dict(w=100, h=98, top=20, ground=90)   # cell; first row clear of the bar; row under the feet
BOSS = dict(w=256, h=128, top=35, ground=105)
KEY = np.array([255, 0, 255], np.float32)
# figures whose artwork already paints its own ground shadow, beyond what own_shadow() finds / finds wrongly
OWN = {9, 20, 28, 42, 46, 50, 96, 112, 118, 168, 177, 191, 209, 222, 233}
NOT_OWN = {136}
# the ground line touches the foot and shadow_mask() misses it: the sprite's last row, less n pixels at each end
LINE = {87: 0, 213: 0, 217: 0, 237: 0, 249: 16}
NOREG = {216, 217, 253, 264, 272}   # frame 2 was drawn on frame 1's own canvas (or keeps nothing of it): already in place
POOL = {8, 9, 96}     # frame 2 came with a bigger ground shadow: keep only frame 1's


def target(h):
    return h if h <= 50 else 50 + (h - 50) * 20 / 35


def cut(rgb):
    """magenta background -> straight-alpha RGBA, without the pink fringe"""
    a = rgb.astype(np.float32)
    bg = np.median(np.concatenate([a[:8].reshape(-1, 3), a[-8:].reshape(-1, 3)]), 0)
    al = np.clip((np.abs(a - bg).max(2) - 40) / 90, 0, 1)
    spill = np.clip(np.minimum(a[..., 0], a[..., 2]) - a[..., 1], 0, None)
    edge = nd.binary_dilation(al < .05, iterations=4) & (al > 0)
    a[..., 0] -= np.where(edge, spill, 0)
    a[..., 2] -= np.where(edge, spill, 0)
    lab, n = nd.label(al > .3)
    if n:
        sz = nd.sum(al > .3, lab, range(1, n + 1))
        keep = np.isin(lab, 1 + np.nonzero(sz >= max(60, .002 * sz.max()))[0])
        al *= nd.binary_dilation(keep, iterations=2)
    return np.dstack([np.clip(a, 0, 255), al * 255]).astype(np.uint8)


def register(f1, f2):
    """similarity transform that puts frame 2 on frame 1"""
    g = [cv2.cvtColor(f, cv2.COLOR_RGB2GRAY) for f in (f1, f2)]
    o = cv2.SIFT_create(4000)
    (k1, d1), (k2, d2) = (o.detectAndCompute(x, None) for x in g)
    m = [a for a, b in cv2.BFMatcher().knnMatch(d2, d1, k=2) if a.distance < .75 * b.distance]
    p2 = np.float32([k2[x.queryIdx].pt for x in m]); p1 = np.float32([k1[x.trainIdx].pt for x in m])
    if len(m) < 8: return np.float32([[1, 0, 0], [0, 1, 0]]), 1., 0, len(m)   # flames: nothing to hold on to
    M, inl = cv2.estimateAffinePartial2D(p2, p1, method=cv2.RANSAC, ransacReprojThreshold=4)
    if inl.sum() < 8: M = np.float32([[1, 0, 0], [0, 1, 0]])
    return M, float(np.hypot(M[0, 0], M[1, 0])), int(inl.sum()), len(m)


def match_colour(q1, q2):
    """frame 2 takes frame 1's tones, measured where nothing moved: no flicker between frames"""
    st = (q1[..., 3] > 250) & (q2[..., 3] > 250) & (np.abs(q1[..., :3].astype(int) - q2[..., :3]).max(2) < 30)
    if st.sum() < 2000: return q2
    r = q2[..., :3].astype(np.float32)
    for k in range(3):
        x, y = r[..., k][st], q1[..., k][st].astype(np.float32)
        g = np.clip(((x - x.mean()) * (y - y.mean())).mean() / max(x.var(), 1), .9, 1.1) if x.std() > 8 else 1
        r[..., k] = (r[..., k] - x.mean()) * g + y.mean()
    return np.dstack([np.clip(r, 0, 255), q2[..., 3]]).astype(np.uint8)


def own_shadow(q):
    y, x = np.nonzero(q[..., 3] > 100)
    b, h, w = y.max() + 1, y.max() + 1 - y.min(), x.max() - x.min()
    d = (q[..., 3] > 100) & (q[..., :3].max(2) < 55)
    lab, n = nd.label(nd.binary_opening(d[int(b - .14 * h):b], np.ones((3, 15))))
    return n > 0 and max(s[1].stop - s[1].start for s in nd.find_objects(lab)) > .3 * w


def box(q):
    y, x = np.nonzero(q[..., 3] > 128)
    return x.min(), y.min(), x.max() + 1, y.max() + 1


def layout(figs, body, shadow, own, cell, boss=False):
    """figs: RGBA frames on one canvas; body/shadow: the original first cell's masks -> cells at S, info"""
    cw, ch, top, ground = cell['w'], cell['h'], cell['top'], cell['ground']
    ys = np.nonzero(body.any(1))[0]; xs = np.nonzero(body.any(0))[0]
    t0, b0 = ys.min(), ys.max() + 1
    b = [box(q) for q in figs]
    U = min(x[0] for x in b), min(x[1] for x in b), max(x[2] for x in b), max(x[3] for x in b)
    h1 = b[0][3] - b[0][1]
    floats = not boss and not own and b0 < ground - 3
    want = ground - top if boss else target((b0 if floats else ground) - t0)
    bot = min(max(b0, top + want), ground - 4) if floats else ground
    z = min(want / h1, (bot - top) / (b[0][3] - U[1]), (cw - 3) / (U[2] - U[0]))
    tx = (xs.min() + xs.max() + 1) / 2 - z * (b[0][0] + b[0][2]) / 2
    tx += max(0, 1.5 - (z * U[0] + tx)); tx -= max(0, z * U[2] + tx - (cw - 1.5))
    ty = bot - z * b[0][3]
    if z * U[3] + ty > ground + 1: ty -= z * U[3] + ty - ground - 1
    bar = np.zeros((ch * S, cw * S), np.float32); sx = np.nonzero(shadow.any(0))[0]
    if len(sx) and not own:                    # one clean ground line, as the original
        wd = (sx.max() + 1 - sx.min()) * min(1, z * h1 / max(1, b0 - t0)); mx = (sx.max() + 1 + sx.min()) / 2
        l, r = mx - wd / 2, mx + wd / 2
        fw = z * (b[0][2] - b[0][0]); fx = tx + z * (b[0][0] + b[0][2]) / 2
        if not floats:                         # the original shows only the part its figure did not hide: reach the feet
            ft = np.nonzero((figs[0][int(b[0][3] - .04 * h1):b[0][3], :, 3] > 128).any(0))[0]
            l, r = min(l, tx + z * ft.min() - 2), max(r, tx + z * ft.max() + 2)
        if r - l < .4 * fw: l, r = fx - .25 * fw, fx + .25 * fw
        l, r = int(max(0, l) * S), int(min(cw, r) * S); t = np.arange(r - l) + .5
        bar[(ground - 1) * S:ground * S, l:r] = np.clip(np.minimum(t, r - l - t) / S, 0, 1)
    out = []
    for q in figs:
        q = q.astype(np.float32) / 255; q[..., :3] *= q[..., 3:]
        if z * S < .75: q = cv2.GaussianBlur(q, (0, 0), .45 / (z * S))
        A = np.float32([[z * S, 0, tx * S + z * S / 2 - .5], [0, z * S, ty * S + z * S / 2 - .5]])
        w = np.clip(cv2.warpAffine(q, A, (cw * S, ch * S), flags=cv2.INTER_CUBIC), 0, 1)
        al = w[..., 3:]; under = bar[..., None] * (1 - al); o = al + under
        rgb = np.minimum(w[..., :3], al) + np.array([.07, .07, .09]) * under
        out.append((np.clip(np.dstack([np.where(o > 1e-4, rgb / np.maximum(o, 1e-4), 0), o]), 0, 1) * 255 + .5).astype(np.uint8))
    return out, dict(antes=[int(t0), int(b0)], topo=round(float(z * U[1] + ty), 1), base=round(float(z * U[3] + ty), 1), altura=round(float(z * h1), 1), sombra='arte' if own else 'linha' if len(sx) else '-')


def native(name):
    return np.array(Image.open(f'cache/artwork/native/{name}.png').convert('RGBA')).astype(np.float32) / 255


def assemble(i, name, seed):
    f1, f2 = (np.array(Image.open(p).convert('RGB')) for p in (f'{W}/in/{i}.png', f'{W}/out/{i}_s{seed}.png'))
    M, s, inl, n = register(f1, f2) if i not in NOREG else (np.float32([[1, 0, 0], [0, 1, 0]]), 1., 0, 0)
    f2 = cv2.warpAffine(f2, M, f1.shape[1::-1], flags=cv2.INTER_CUBIC, borderValue=[int(v) for v in f2[2, 2]])
    a, b = cut(f1), cut(f2)
    b = match_colour(a, b)
    if i in POOL:
        y1 = box(a)[3]; h = y1 - box(a)[1]; r = np.zeros(a.shape[:2], bool); r[int(y1 - .12 * h):] = True
        b[r & (a[..., 3] < 128) & (b[..., :3].max(2) < 60)] = 0
    nat = native(name); sm = shadow_mask(nat)
    if i in LINE:
        y = np.nonzero((nat[..., 3] > .5).any(1))[0].max(); sm = np.zeros_like(sm); sm[y] = nat[y, :, 3] > .5
        x = np.nonzero(sm[y, :SMALL['w']])[0]; sm[y, :x.min() + LINE[i]] = 0; sm[y, x.max() + 1 - LINE[i]:] = 0
    body = (nat[..., 3] > .5) & ~sm
    boss = nat.shape[0] == 256; c = BOSS if boss else SMALL
    own = (own_shadow(a) or i in OWN) and i not in NOT_OWN
    out, info = layout([a, b], body[:c['h'], :c['w']], sm[:c['h'], :c['w']], own, c, boss)
    p = [x.astype(np.float32) * (x[..., 3:] / 255.) for x in out]
    ch = np.abs(p[0] - p[1]).max(2) > 48
    info.update(escala=round(s, 3), pontos=f'{inl}/{n}', mudou=round(float(ch.sum() / (out[0][..., 3] > 128).sum()), 3))
    return np.concatenate(out, 0 if boss else 1), info


def run(a):
    i, name, seed, dst = a
    try:
        q, info = assemble(i, name, seed)
        Image.fromarray(q).save(f'{dst}/{name}.png'); return i, info
    except Exception as e: return i, dict(erro=repr(e))


if __name__ == '__main__':
    from concurrent.futures import ProcessPoolExecutor
    dst = sys.argv[1]; os.makedirs(dst, exist_ok=True)
    meta = json.load(open(f'{W}/meta.json')); p = f'{DATA}/frames_pick.json'
    pick = json.load(open(p)) if os.path.exists(p) else {}
    FLAMES = {49, 151}                        # frame 1 fire, frame 2 the demon: by design
    ids = [int(x) for x in sys.argv[2:]] or range(len(meta))
    jobs = [(i, meta[str(i)]['name'], pick.get(str(i), 1), dst) for i in ids]
    jobs = [j for j in jobs if j[0] not in FLAMES and os.path.exists(f'{W}/out/{j[0]}_s{j[2]}.png')]
    lp = f'{dst}/../info_{os.path.basename(dst)}.json'
    log = json.load(open(lp)) if os.path.exists(lp) else {}
    with ProcessPoolExecutor(6) as ex:
        for i, info in ex.map(run, jobs): log[str(i)] = info; print(i, info)
    json.dump(log, open(lp, 'w'), indent=0)
