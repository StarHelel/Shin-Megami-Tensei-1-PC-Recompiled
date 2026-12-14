"""match the named wiki PS sprites against every character texture (masked SSD template match)"""
import glob, json, os, sys
import cv2, numpy as np
from PIL import Image
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE)); import make_pack  # noqa: E402
os.chdir(os.environ.get('ARTWORK_DIR', os.path.join(HERE, '..', '..', '..', 'cache', 'artwork')))
man = [e for e in json.load(open('native/manifest.json')) if make_pack.kind_of(e) == 'character']
sheets = {}
for e in man:
    a = np.array(Image.open('native/' + e['name'] + '.png').convert('RGBA')).astype(np.float32)
    rgb = a[..., :3] * (a[..., 3:] > 127)
    sheets[e['name']] = rgb
res = {}
for f in sorted(glob.glob('mw/*/sprites/*.png')):
    s = np.array(Image.open(f).convert('RGBA')).astype(np.float32)
    m = (s[..., 3] > 127)
    if m.sum() < 30: continue
    ys, xs = np.nonzero(m); s = s[ys.min():ys.max() + 1, xs.min():xs.max() + 1]; m = m[ys.min():ys.max() + 1, xs.min():xs.max() + 1]
    t = s[..., :3] * m[..., None]; mask = np.repeat(m[..., None], 3, 2).astype(np.float32)
    best = []
    for n, rgb in sheets.items():
        if rgb.shape[0] < t.shape[0] or rgb.shape[1] < t.shape[1]: continue
        r = cv2.matchTemplate(rgb, t, cv2.TM_SQDIFF, mask=mask)
        v, _, loc, _ = cv2.minMaxLoc(r)
        rms = (v / (m.sum() * 3)) ** 0.5
        if rms < 12: best.append((round(rms, 2), n, loc))
    name = os.path.basename(f)[8:-11]
    res[f] = sorted(best)
    print(f"{name:30s} {len(best):3d} {best[:1]}", flush=True)
json.dump({k: v for k, v in res.items()}, open('ref/match.json', 'w'), indent=0)
