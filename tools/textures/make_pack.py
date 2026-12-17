#!/usr/bin/env python3
"""T041: build Kongo's 9x AI texture pack on the player's PC (the game's art is never shipped).

    python make_pack.py <Kongo root> [--only N] [--keep] [--scale N] [--kinds k1,k2]

1. extract.py: every TIM of the translated disc's DATA.BIN -> native PNG named for PSXRecomp's HD texture pack.
2. Split by kind (user choice 2026-12-07): drawn art (sprites, faces, font, interface, automap) goes through
   Real-ESRGAN `realesrgan-x4plus-anime`, backgrounds and 3D surfaces (walls, doors, floors, battle backdrops,
   effects) through `realesrgan-x4plus`. The kind comes from where the TIM sits in DATA.BIN (DRAWN_RANGES, read off
   the disc in order: the game stores each kind in its own block).
   Demons, characters and NPCs (CHARACTER_START onwards; T081, user 2026-12-14: the anime model turned their faces
   into black blots) get their own recipe: the cut-out (PSX colour 0, black) is first filled with the nearest
   sprite colours so no black bleeds into the AI, then two ESRGAN models made for sprites run on it, 4x-Rebout
   (faithful colours and faces) and 4x-SGI (sharp outlines, 90s sprites), and the result is Rebout's colours plus
   SGI's fine detail (Rebout blurred + SGI minus SGI blurred, gaussian sigma 3 at 4x); the cut-out comes from the
   native alpha through xBR. The models are downloaded from their authors' links and converted to ncnn by
   esrgan_ncnn.py at install time (tools/deps_dev.json "models").
   Text and interface pixel art (fonts, HUD sheet, icons, digits: PIXEL_RANGES) skips the AI, which bent glyphs
   and shifted colours (2026-12-07): it goes through xBR 3x twice (= 9x), which keeps each glyph's exact shape and
   smooths its outline; the alpha goes through the same xBR so the cut-out edge follows the smoothed outline.
3. 4x -> 9x with ffmpeg lanczos (9x = 4K: 2160 / 240 lines; PSXRecomp's cache is raised for it by
   tools/upstream/patch_hd_texture_budget.py).
4. Every result is checked against its original (shrunk back to native size, mean RGBA difference): Real-ESRGAN on
   the GPU can silently write blank images partway through a long batch (seen 2026-12-07: 482 textures). A bad one
   is redone alone; if it still fails, it gets a plain lanczos enlargement of the original and is listed in the log
   and in kongo_pack.json. Nothing unchecked reaches the pack.
5. Textures with semitransparent texels (PSX STP bit: HUD boxes, effects) also get the pack's ST image (STP4/STP8
   names), used for semitransparent draws: the AI colours with the native class mask enlarged by nearest (alpha 143 =
   blends, 255 = opaque, RGBA 0 = cutout where the AI image is). Without it the runtime draws those texels opaque.
   Checked against the original the same way.
6. The pack appears at <root>/textures/SLPS-03170/replacements only when complete (built in replacements.tmp, then
   renamed), so the launcher never offers a half-built pack.

Needs third_party/realesrgan (tools/deps_dev.json) and ffmpeg (third_party/ffmpeg or PATH). Fails loudly otherwise.
"""
import argparse
import concurrent.futures
import json
import os
import shutil
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import extract  # noqa: E402

GAME_ID = "SLPS-03170"
SCALE = 9
PACK_VERSION = 9  # bump when the recipe changes: an older pack is rebuilt (8: new battle icons, T070; 9: T081)
# 4-bit TIMs inside these DATA.BIN byte ranges are drawn art (anime model); every other texture is a background.
DRAWN_RANGES = [
    (0x000000, 0x0A2B80),   # fonts, interface sheets (some RLE-packed), effects, title screen: logo, side panels
    (0x0AC380, 0x809000),   # interface pieces
    (0xB0880C, 0xF74380),   # automap tiles
]
CHARACTER_START = 0x159A824  # 4-bit TIMs from here on: demons, characters, NPCs, objects (character recipe)
CHARACTER_MODELS = ("4x-Rebout", "4x-SGI")
CHARACTER_SIGMA = 3
CHUNK = 64        # textures per Real-ESRGAN call: a GPU fault then costs one chunk, not the rest of the batch
MAX_DIFF = 20.0   # mean |RGBA| difference (0-255) between the original and the result shrunk to native size
RETRIES = 2
# TIMs (offset in DATA.BIN, 4- or 8-bit) that are text or interface pixel art: xBR instead of AI.
PIXEL_RANGES = [
    (0x000000, 0x05C000),   # fonts (incl. the translated one), small icons, the RLE-packed HUD sheet
    (0x0B4800, 0x0B4804),   # red digits
    (0x809000, 0x809004),   # menu font (COMP/MAGIC/FIGHT...) + city map tiles; it sits just past DRAWN_RANGES' end
]
MODELS = {"drawn": "realesrgan-x4plus-anime", "background": "realesrgan-x4plus"}


def fail(msg):
    print(f"make_pack: {msg}", file=sys.stderr)
    sys.exit(1)


def kind_of(entry):
    mode = entry["name"].split("-")[1]
    if mode in ("P4", "P8") and any(lo <= entry["offset"] < hi for lo, hi in PIXEL_RANGES):
        return "pixel"
    if mode != "P4":
        return "background"
    off = entry["offset"]
    if off >= CHARACTER_START:
        return "character"
    return "drawn" if any(lo <= off < hi for lo, hi in DRAWN_RANGES) else "background"


def fill_cutout(rgba, w, h):
    """RGB bytes where every cut-out texel (alpha < 128) takes the mean colour of its nearest sprite texels, grown
    outwards ring by ring; an image with no sprite texel stays black."""
    n = w * h
    rgb = [[rgba[4 * i], rgba[4 * i + 1], rgba[4 * i + 2]] for i in range(n)]
    done = bytearray(1 if rgba[4 * i + 3] >= 128 else 0 for i in range(n))
    nbrs = ((-1, -1), (0, -1), (1, -1), (-1, 0), (1, 0), (-1, 1), (0, 1), (1, 1))
    ring = [i for i in range(n) if not done[i] and any(
        0 <= i % w + dx < w and 0 <= i // w + dy < h and done[i + dy * w + dx] for dx, dy in nbrs)]
    while ring:
        new = []
        for i in ring:
            x, y = i % w, i // w
            r = g = b = c = 0
            for dx, dy in nbrs:
                if 0 <= x + dx < w and 0 <= y + dy < h:
                    j = i + dy * w + dx
                    if done[j]:
                        p = rgb[j]
                        r += p[0]; g += p[1]; b += p[2]; c += 1
            new.append((i, [r // c, g // c, b // c]))
        for i, p in new:
            rgb[i] = p
            done[i] = 1
        nxt = set()
        for i, _ in new:
            x, y = i % w, i // w
            for dx, dy in nbrs:
                if 0 <= x + dx < w and 0 <= y + dy < h and not done[i + dy * w + dx]:
                    nxt.add(i + dy * w + dx)
        ring = sorted(nxt)
    return bytes(v for p in rgb for v in p)


def _prepare_character(job):
    """Process-pool job: native PNG -> cut-out-filled RGB PNG (AI input)."""
    ffmpeg, src, dst, w, h = job
    rgba = subprocess.run([ffmpeg, "-v", "error", "-i", src, "-f", "rawvideo", "-pix_fmt", "rgba", "-"],
                          stdout=subprocess.PIPE, check=True).stdout
    subprocess.run([ffmpeg, "-v", "error", "-y", "-f", "rawvideo", "-pix_fmt", "rgb24", "-s", f"{w}x{h}", "-i", "-",
                    dst], input=fill_cutout(rgba, w, h), check=True)


def xbr_chain(scale):
    """ffmpeg xBR steps (each 2x, 3x or 4x) for `scale`: an exact product when there is one (9 = 3x3, the pack's
    own recipe since 2026-12-07), else the smallest overshoot, which the caller scales down to size."""
    def exact(n):
        if n == 1:
            return []
        for k in (3, 4, 2):
            if n % k == 0:
                rest = exact(n // k)
                if rest is not None:
                    return [k] + rest
        return None
    steps = exact(scale)
    if steps is None:
        steps, f = [], 1
        while f < scale:
            steps.append(4 if f * 4 <= scale * 2 else 2)
            f *= steps[-1]
    return ",".join(f"xbr={k}" for k in steps) or "null"


def find_ffmpeg(root):
    for base, _, files in os.walk(os.path.join(root, "third_party", "ffmpeg")):
        if "ffmpeg.exe" in files:
            return os.path.join(base, "ffmpeg.exe")
    exe = shutil.which("ffmpeg")
    if not exe:
        fail("ffmpeg não encontrado (third_party\\ffmpeg ou PATH).")
    return exe


def run(cmd):
    r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace")
    if r.returncode:
        fail(f"{os.path.basename(cmd[0])} falhou ({r.returncode}):\n{r.stdout[-2000:]}")
    return r.stdout


def mean_abs_diff(a, b):
    """Mean absolute difference per channel of two equal-length RGBA byte strings (inf if they differ in size)."""
    if not a or len(a) != len(b):
        return float("inf")
    return sum(abs(x - y) for x, y in zip(a, b)) / len(a)


def premultiplied(rgba):
    """RGBA bytes with the colour scaled by alpha: what is seen. A cut-out texel's hidden colour (the original keeps
    palette colour 0 there, the character recipe the filled sprite colour) then counts for nothing, while a blank or
    wrong result still differs in alpha and in every visible colour."""
    out = bytearray(rgba)
    for i in range(0, len(out) - 3, 4):
        al = out[i + 3]
        if al != 255:
            out[i] = out[i] * al // 255
            out[i + 1] = out[i + 1] * al // 255
            out[i + 2] = out[i + 2] * al // 255
    return bytes(out)


def st_rgba(rgba, mask):
    """ST image bytes from an ordinary RGBA image and a same-size class mask (one byte per pixel: 0 / 143 / 255).
    Cutout where either says so (alpha < 128 or class 0), and a cutout pixel is exact RGBA zero: in ST images
    alpha 0 with colour would be a semitransparent texel."""
    n = len(mask)
    if len(rgba) != 4 * n:
        raise ValueError("ST: image and mask sizes differ")
    occupied = rgba[3::4].translate(bytes(0 if v < 128 else 255 for v in range(256)))
    alpha = (int.from_bytes(occupied, "little") & int.from_bytes(mask, "little")).to_bytes(n, "little")
    keep = bytearray(4 * n)
    on = alpha.translate(bytes([0] + [255] * 255))
    keep[0::4] = on
    keep[1::4] = on
    keep[2::4] = on
    out = bytearray((int.from_bytes(rgba, "little") & int.from_bytes(keep, "little")).to_bytes(4 * n, "little"))
    out[3::4] = alpha
    return bytes(out)


def native_rgba(ffmpeg, path, w, h):
    r = subprocess.run([ffmpeg, "-v", "error", "-i", path, "-vf", f"scale={w}:{h}:flags=area", "-f", "rawvideo",
                        "-pix_fmt", "rgba", "-"], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
    return r.stdout if r.returncode == 0 else b""


def main(argv):
    ap = argparse.ArgumentParser()
    ap.add_argument("root")
    ap.add_argument("--only", type=int, default=0, help="first N textures only (test)")
    ap.add_argument("--keep", action="store_true", help="keep the intermediate folders")
    ap.add_argument("--scale", type=int, default=SCALE, help="test at another scale (2 = 480p); never published")
    ap.add_argument("--kinds", default="", help="test only these kinds (pixel,drawn,background,character)")
    a = ap.parse_args(argv[1:])
    scale = a.scale
    test = bool(a.only or a.kinds or scale != SCALE)
    root = os.path.abspath(a.root)
    disc = os.path.join(root, "disc", "smt1_en.bin")
    esrgan = os.path.join(root, "third_party", "realesrgan", "realesrgan-ncnn-vulkan.exe")
    models_dir = os.path.join(root, "third_party", "realesrgan", "models")
    for p in [disc, esrgan] + [os.path.join(models_dir, m + ".bin") for m in CHARACTER_MODELS]:
        if not os.path.exists(p):
            fail(f"{p} não existe.")
    ffmpeg = find_ffmpeg(root)
    pack = os.path.join(root, "textures", GAME_ID)
    final = os.path.join(pack, "replacements")
    stamp = os.path.join(pack, "kongo_pack.json")
    if os.path.isdir(final) and os.path.exists(stamp) and not test:
        with open(stamp, encoding="utf-8") as f:
            if json.load(f).get("version") == PACK_VERSION:
                print("make_pack: pacote já pronto")
                return 0
    work = os.path.join(root, "build", "textures")
    t0 = time.time()

    # 1. extract
    native = os.path.join(work, "native")
    shutil.rmtree(work, ignore_errors=True)
    if extract.main(["extract.py", disc, native]):
        fail("extração falhou")
    with open(os.path.join(native, "manifest.json"), encoding="utf-8") as f:
        manifest = json.load(f)
    if a.kinds:
        manifest = [e for e in manifest if kind_of(e) in a.kinds.split(",")]
    if a.only:
        manifest = manifest[:a.only]

    # 2. AI 4x per kind
    groups = {}
    for e in manifest:
        groups.setdefault(kind_of(e), []).append(e)
    up4 = os.path.join(work, "x4")
    os.makedirs(up4)
    char_up4 = {m: os.path.join(work, "x4_" + m) for m in CHARACTER_MODELS}
    for d in char_up4.values():
        os.makedirs(d)
    filled = os.path.join(work, "filled")  # character inputs with the cut-out filled
    os.makedirs(filled)

    def ai(kind, entries, tag):
        src = os.path.join(work, f"in_{tag}")
        shutil.rmtree(src, ignore_errors=True)
        os.makedirs(src)
        for e in entries:
            base = filled if kind == "character" else native
            shutil.copyfile(os.path.join(base, e["name"] + ".png"), os.path.join(src, e["name"] + ".png"))
        if kind == "character":
            for m in CHARACTER_MODELS:
                run([esrgan, "-i", src, "-o", char_up4[m], "-m", models_dir, "-n", m, "-s", "4", "-f", "png"])
        else:
            run([esrgan, "-i", src, "-o", up4, "-n", MODELS[kind], "-s", "4", "-f", "png"])
        shutil.rmtree(src, ignore_errors=True)

    def ai_outputs(e):
        if kind_of(e) == "character":
            return [os.path.join(char_up4[m], e["name"] + ".png") for m in CHARACTER_MODELS]
        return [os.path.join(up4, e["name"] + ".png")]

    chars = groups.get("character", [])
    if chars:
        t = time.time()
        print(f"personagens: preenchendo o recorte de {len(chars)} texturas...", flush=True)
        jobs = [(ffmpeg, os.path.join(native, e["name"] + ".png"), os.path.join(filled, e["name"] + ".png"),
                 e["size"][0], e["size"][1]) for e in chars]
        with concurrent.futures.ProcessPoolExecutor(max(2, (os.cpu_count() or 4) - 1)) as ex:
            list(ex.map(_prepare_character, jobs, chunksize=8))
        print(f"  {time.time() - t:.0f} s", flush=True)

    for kind, entries in groups.items():
        if kind == "pixel":
            continue
        t = time.time()
        label = " + ".join(CHARACTER_MODELS) if kind == "character" else MODELS[kind]
        print(f"IA 4x ({label}): {len(entries)} texturas...", flush=True)
        for i in range(0, len(entries), CHUNK):
            ai(kind, entries[i:i + CHUNK], f"{kind}_{i}")
        print(f"  {time.time() - t:.0f} s", flush=True)
    missing = [e["name"] for e in manifest if kind_of(e) != "pixel" and not all(map(os.path.exists, ai_outputs(e)))]
    if missing:
        fail(f"{len(missing)} texturas sem saída da IA (ex.: {missing[0]})")

    # 3. 4x -> 9x (lanczos), into replacements.tmp
    tmp = final + ".tmp"
    shutil.rmtree(tmp, ignore_errors=True)
    os.makedirs(tmp)

    xbr = xbr_chain(scale)
    xbr_pixel = (f"split[i][j];[i]alphaextract,format=rgb32,{xbr},format=gray,lut=y='if(gte(val,128),255,0)',"
                 f"scale={{W}}:{{H}}:flags=neighbor[a];[j]format=rgb32,{xbr},scale={{W}}:{{H}}:flags=neighbor[c];"
                 "[c][a]alphamerge")
    # Rebout's colours + SGI's detail at 4x, then to the pack size; the cut-out from the native alpha through xBR
    # (ffmpeg's blend does not clamp: an expression below 0 wraps to 255, which left green and purple fringes on
    # dark edges in the 480p test 2026-12-14, hence clip())
    char_graph = (f"[0]format=gbrp,gblur=sigma={CHARACTER_SIGMA}[rb];[1]format=gbrp,split[g1][g2];"
                  f"[g2]gblur=sigma={CHARACTER_SIGMA}[gb];[g1][gb]blend=all_expr='clip(A-B+128,0,255)'[d];"
                  "[rb][d]blend=all_expr='clip(A+B-128,0,255)',scale={W}:{H}:flags=lanczos,format=rgba[c];"
                  f"[2]alphaextract,format=rgb32,{xbr},format=gray,scale={{W}}:{{H}}:flags=bicubic,"
                  "lut=y='if(gte(val,128),255,0)'[a];[c][a]alphamerge")

    def resize(e, source=None):
        w, h = e["size"]
        W, H = w * scale, h * scale
        out = os.path.join(tmp, e["name"] + ".png")
        nat = os.path.join(native, e["name"] + ".png")
        if source is None and kind_of(e) == "pixel":
            run([ffmpeg, "-v", "error", "-y", "-i", nat, "-filter_complex", xbr_pixel.format(W=W, H=H),
                 "-pix_fmt", "rgba", out])
            return
        if source is None and kind_of(e) == "character":
            r4, s4 = ai_outputs(e)
            run([ffmpeg, "-v", "error", "-y", "-i", r4, "-i", s4, "-i", nat, "-filter_complex",
                 char_graph.format(W=W, H=H), "-pix_fmt", "rgba", out])
            return
        run([ffmpeg, "-v", "error", "-y", "-i", source or os.path.join(up4, e["name"] + ".png"),
             "-vf", f"scale={W}:{H}:flags=lanczos", "-pix_fmt", "rgba", out])

    def diff(e):
        w, h = e["size"]
        return mean_abs_diff(premultiplied(native_rgba(ffmpeg, os.path.join(native, e["name"] + ".png"), w, h)),
                             premultiplied(native_rgba(ffmpeg, os.path.join(tmp, e["name"] + ".png"), w, h)))

    workers = max(2, (os.cpu_count() or 4) - 1)
    t = time.time()
    print(f"ampliando para {scale}x: {len(manifest)} texturas...", flush=True)
    with concurrent.futures.ThreadPoolExecutor(workers) as ex:
        for i, _ in enumerate(ex.map(resize, manifest), 1):
            if i % 200 == 0:
                print(f"  {i}/{len(manifest)}", flush=True)
    print(f"  {time.time() - t:.0f} s", flush=True)

    # 4. check every result against its original; redo the bad ones
    t = time.time()
    print(f"conferindo {len(manifest)} texturas contra o original...", flush=True)
    with concurrent.futures.ThreadPoolExecutor(workers) as ex:
        diffs = dict(zip((e["name"] for e in manifest), ex.map(diff, manifest)))
    bad = [e for e in manifest if diffs[e["name"]] > MAX_DIFF]
    first_bad = len(bad)
    for attempt in range(RETRIES):
        if not bad:
            break
        print(f"  {len(bad)} fora do original: refazendo (tentativa {attempt + 1})", flush=True)
        for e in bad:
            if kind_of(e) != "pixel":
                for o in ai_outputs(e):
                    os.remove(o)
                ai(kind_of(e), [e], "retry")
            resize(e)
            diffs[e["name"]] = diff(e)
        bad = [e for e in bad if diffs[e["name"]] > MAX_DIFF]
    fallback = []
    for e in bad:
        resize(e, os.path.join(native, e["name"] + ".png"))
        diffs[e["name"]] = diff(e)
        if diffs[e["name"]] > MAX_DIFF:
            fail(f"{e['name']}: nem a ampliação simples confere com o original (diferença {diffs[e['name']]:.1f})")
        print(f"  AVISO: {e['name']} sem IA (a IA não reproduziu o original); usada ampliação simples", flush=True)
        fallback.append(e["name"])
    worst = max(diffs.values()) if diffs else 0.0
    print(f"  ok: {len(manifest)} conferidas, {first_bad} refeitas, {len(fallback)} sem IA, "
          f"maior diferença {worst:.1f} ({time.time() - t:.0f} s)", flush=True)

    # 5. ST images for semitransparent texels, from the checked ordinary image
    stp = [e for e in manifest if e.get("stp")]

    def make_st(e):
        w, h = e["size"]
        W, H = w * scale, h * scale
        img = os.path.join(tmp, e["name"] + ".png")
        rgba = subprocess.run([ffmpeg, "-v", "error", "-i", img, "-f", "rawvideo", "-pix_fmt", "rgba", "-"],
                              stdout=subprocess.PIPE, check=True).stdout
        mask = subprocess.run([ffmpeg, "-v", "error", "-i", os.path.join(native, e["name"] + ".stp.png"), "-vf",
                               f"scale={W}:{H}:flags=neighbor", "-f", "rawvideo", "-pix_fmt", "rgba", "-"],
                              stdout=subprocess.PIPE, check=True).stdout[0::4]  # rgba: gray would remap 143/255
        out = os.path.join(tmp, extract.st_name(e["name"]) + ".png")
        subprocess.run([ffmpeg, "-v", "error", "-y", "-f", "rawvideo", "-pix_fmt", "rgba", "-s", f"{W}x{H}", "-i", "-",
                        out], input=st_rgba(rgba, mask), check=True)
        # check: the ST image shrunk back must match the native colours where texels are occupied, and its class
        # (alpha) must match the native class mask
        got = native_rgba(ffmpeg, out, w, h)
        ref = native_rgba(ffmpeg, os.path.join(native, e["name"] + ".png"), w, h)
        cls = native_rgba(ffmpeg, os.path.join(native, e["name"] + ".stp.png"), w, h)
        if not got or not ref or not cls:
            return float("inf")
        ref = st_rgba(ref, cls[0::4])  # the native ST image: cutout texels are RGBA zero there too
        return mean_abs_diff(got, ref)

    if stp:
        t = time.time()
        print(f"imagens ST (texels semitransparentes): {len(stp)} texturas...", flush=True)
        with concurrent.futures.ThreadPoolExecutor(workers) as ex:
            st_diffs = list(ex.map(make_st, stp))
        bad_st = [(e["name"], d) for e, d in zip(stp, st_diffs) if d > MAX_DIFF]
        if bad_st:
            fail(f"{len(bad_st)} imagens ST não conferem com o original (ex.: {bad_st[0][0]}, diferença {bad_st[0][1]:.1f})")
        print(f"  ok: maior diferença {max(st_diffs):.1f} ({time.time() - t:.0f} s)", flush=True)

    # 6. publish
    if not test:
        shutil.rmtree(final, ignore_errors=True)
        os.replace(tmp, final)
        with open(stamp, "w", encoding="utf-8") as f:
            json.dump({"version": PACK_VERSION, "scale": SCALE, "textures": len(manifest), "st_images": len(stp),
                       "models": MODELS, "pixel_art": "xBR 3x + 3x (ffmpeg)",
                       "characters": {"models": list(CHARACTER_MODELS), "detail_sigma": CHARACTER_SIGMA,
                                      "from_offset": CHARACTER_START},
                       "check": {"max_diff": MAX_DIFF, "redone": first_bad, "worst": round(worst, 2),
                                 "without_ai": fallback}}, f, indent=1)
    size = sum(os.path.getsize(os.path.join(dp, n)) for dp, _, fs in os.walk(final if not test else tmp) for n in fs)
    if not a.keep:
        shutil.rmtree(work, ignore_errors=True)
    print(f"pacote {scale}x: {len(manifest)} texturas, {size / 2**30:.2f} GB, {time.time() - t0:.0f} s"
          + ("" if not test else f" (teste em {tmp})"))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
