"""The semitransparent (STP4) twin of every artwork sheet.

The game draws a sprite with semitransparency in some moments, and the runtime then takes the texupload-STP4 image
instead of the texupload-P4 one. Both must show the same picture. Run it after installing sheets:
  st.py <out dir>     (run in the repository root; reads textures/SLPS-03170/replacements, writes only <out dir>)
In an ST image alpha 143 is a semitransparent texel and exact RGBA zero is cut out (make_pack.py, st_rgba). At least
95% of every one of these sprites is semitransparent in the game, so the whole figure is.
"""
import glob, os, sys
import numpy as np
from PIL import Image
from concurrent.futures import ProcessPoolExecutor

R = 'textures/SLPS-03170/replacements'


def one(a):
    src, dst = a
    q = np.array(Image.open(src).convert('RGBA'))
    on = q[..., 3] >= 128
    q[..., 3] = 143
    q[~on] = 0
    Image.fromarray(q).save(dst)
    g = np.array(Image.open(dst))
    p = np.array(Image.open(src).convert('RGBA'))
    ok = np.array_equal(g[..., 3] == 143, on) and np.array_equal(g[on][:, :3], p[on][:, :3]) and not g[~on].any()
    return os.path.basename(dst), ok and on.any()


if __name__ == '__main__':
    out = sys.argv[1]; os.makedirs(out, exist_ok=True)
    jobs = []
    for f in sorted(glob.glob('cache/artwork/final/texupload-P4-*.png')):
        n = os.path.basename(f); s = n.replace('-P4-', '-STP4-', 1)
        if os.path.exists(f'{R}/{s}'): jobs.append((f'{R}/{n}', f'{out}/{s}'))
    with ProcessPoolExecutor(6) as ex: bad = [n for n, ok in ex.map(one, jobs) if not ok]
    print(f'{len(jobs)} sheets, {len(bad)} wrong', *bad)
    sys.exit(bool(bad))
