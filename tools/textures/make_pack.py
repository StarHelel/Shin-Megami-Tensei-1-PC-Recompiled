#!/usr/bin/env python3
"""T041: build Kongo's 9x AI texture pack on the player's PC (the game's art is never shipped).

    python make_pack.py <Kongo root> [--only N] [--keep]

1. extract.py: every TIM of the translated disc's DATA.BIN -> native PNG named for PSXRecomp's HD texture pack.
2. Split by kind (user choice 2026-12-07): drawn art (sprites, faces, font, interface, automap) goes through
   Real-ESRGAN `realesrgan-x4plus-anime`, backgrounds and 3D surfaces (walls, doors, floors, battle backdrops,
   effects) through `realesrgan-x4plus`. The kind comes from where the TIM sits in DATA.BIN (DRAWN_RANGES, read off
   the disc in order: the game stores each kind in its own block).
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

Needs third_party/realesrgan (tools/deps.json) and ffmpeg (third_party/ffmpeg or PATH). Fails loudly otherwise.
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
PACK_VERSION = 8  # bump when the recipe changes: an older pack is rebuilt (8: new battle icons, T070)
# 4-bit TIMs inside these DATA.BIN byte ranges are drawn art (anime model); every other texture is a background.
DRAWN_RANGES = [
    (0x000000, 0x0A2B80),   # fonts, interface sheets (some RLE-packed), effects, title screen: logo, side panels
    (0x0AC380, 0x809000),   # interface pieces
    (0xB0880C, 0xF74380),   # automap tiles
    (0x159A824, 1 << 32),   # demons, characters, NPCs, objects
]
CHUNK = 64        # textures per Real-ESRGAN call: a GPU fault then costs one chunk, not the rest of the batch
MAX_DIFF = 20.0   # mean |RGBA| difference (0-255) between the original and the result shrunk to native size
RETRIES = 2
# TIMs (offset in DATA.BIN, 4- or 8-bit) that are text or interface pixel art: xBR instead of AI.
PIXEL_RANGES = [
    (0x000000, 0x05C000),   # fonts (incl. the translated one), small icons, the RLE-packed HUD sheet
    (0x0B4800, 0x0B4804),   # red digits
    (0x809000, 0x809004),   # menu font (COMP/MAGIC/FIGHT...) + city map tiles; it sits just past DRAWN_RANGES' end
]
XBR_9X = ("split[i][j];[i]alphaextract,format=rgb32,xbr=3,xbr=3,format=gray,lut=y='if(gte(val,128),255,0)'[a];"
          "[j]format=rgb32,xbr=3,xbr=3[c];[c][a]alphamerge")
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
    return "drawn" if any(lo <= off < hi for lo, hi in DRAWN_RANGES) else "background"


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
    a = ap.parse_args(argv[1:])
    root = os.path.abspath(a.root)
    disc = os.path.join(root, "disc", "smt1_en.bin")
    esrgan = os.path.join(root, "third_party", "realesrgan", "realesrgan-ncnn-vulkan.exe")
    for p in (disc, esrgan):
        if not os.path.exists(p):
            fail(f"{p} não existe.")
    ffmpeg = find_ffmpeg(root)
    pack = os.path.join(root, "textures", GAME_ID)
    final = os.path.join(pack, "replacements")
    stamp = os.path.join(pack, "kongo_pack.json")
    if os.path.isdir(final) and os.path.exists(stamp) and not a.only:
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
    if a.only:
        manifest = manifest[:a.only]

    # 2. AI 4x per kind
    groups = {}
    for e in manifest:
        groups.setdefault(kind_of(e), []).append(e)
    up4 = os.path.join(work, "x4")
    os.makedirs(up4)
    def ai(kind, entries, tag):
        src = os.path.join(work, f"in_{tag}")
        shutil.rmtree(src, ignore_errors=True)
        os.makedirs(src)
        for e in entries:
            shutil.copyfile(os.path.join(native, e["name"] + ".png"), os.path.join(src, e["name"] + ".png"))
        run([esrgan, "-i", src, "-o", up4, "-n", MODELS[kind], "-s", "4", "-f", "png"])
        shutil.rmtree(src, ignore_errors=True)

    for kind, entries in groups.items():
        if kind == "pixel":
            continue
        t = time.time()
        print(f"IA 4x ({MODELS[kind]}): {len(entries)} texturas...", flush=True)
        for i in range(0, len(entries), CHUNK):
            ai(kind, entries[i:i + CHUNK], f"{kind}_{i}")
        print(f"  {time.time() - t:.0f} s", flush=True)
    missing = [e["name"] for e in manifest if kind_of(e) != "pixel" and not os.path.exists(os.path.join(up4, e["name"] + ".png"))]
    if missing:
        fail(f"{len(missing)} texturas sem saída da IA (ex.: {missing[0]})")

    # 3. 4x -> 9x (lanczos), into replacements.tmp
    tmp = final + ".tmp"
    shutil.rmtree(tmp, ignore_errors=True)
    os.makedirs(tmp)

    def resize(e, source=None):
        w, h = e["size"]
        if source is None and kind_of(e) == "pixel":
            run([ffmpeg, "-v", "error", "-y", "-i", os.path.join(native, e["name"] + ".png"), "-filter_complex", XBR_9X,
                 "-pix_fmt", "rgba", os.path.join(tmp, e["name"] + ".png")])
            return
        run([ffmpeg, "-v", "error", "-y", "-i", source or os.path.join(up4, e["name"] + ".png"),
             "-vf", f"scale={w * SCALE}:{h * SCALE}:flags=lanczos", "-pix_fmt", "rgba",
             os.path.join(tmp, e["name"] + ".png")])

    def diff(e):
        w, h = e["size"]
        return mean_abs_diff(native_rgba(ffmpeg, os.path.join(native, e["name"] + ".png"), w, h),
                             native_rgba(ffmpeg, os.path.join(tmp, e["name"] + ".png"), w, h))

    workers = max(2, (os.cpu_count() or 4) - 1)
    t = time.time()
    print(f"ampliando para {SCALE}x: {len(manifest)} texturas...", flush=True)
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
                os.remove(os.path.join(up4, e["name"] + ".png"))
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
        W, H = w * SCALE, h * SCALE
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
    if not a.only:
        shutil.rmtree(final, ignore_errors=True)
        os.replace(tmp, final)
        with open(stamp, "w", encoding="utf-8") as f:
            json.dump({"version": PACK_VERSION, "scale": SCALE, "textures": len(manifest), "st_images": len(stp),
                       "models": MODELS, "pixel_art": "xBR 3x + 3x (ffmpeg)",
                       "check": {"max_diff": MAX_DIFF, "redone": first_bad, "worst": round(worst, 2),
                                 "without_ai": fallback}}, f, indent=1)
    size = sum(os.path.getsize(os.path.join(dp, n)) for dp, _, fs in os.walk(final if not a.only else tmp) for n in fs)
    if not a.keep:
        shutil.rmtree(work, ignore_errors=True)
    print(f"pacote 9x: {len(manifest)} texturas, {size / 2**30:.2f} GB, {time.time() - t0:.0f} s"
          + ("" if not a.only else f" (teste em {tmp})"))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
