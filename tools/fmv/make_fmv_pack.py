#!/usr/bin/env python3
"""T042: build the HD movie pack (fmv_hd/, FMVHD003) from the game's own movies, on the user's PC: 16:9, 4K, 30 FPS.

For every .STR movie on the translated disc:
  1. the raw sectors are read off the disc (tools/disc/iso9660.py) and decoded by ffmpeg (psxstr + MDEC), 15 FPS;
  2. tools/fmv/outpaint.py widens each frame to 16:9: the original frame stays in the middle, the sides are drawn by
     Wan 2.1 VACE (ComfyUI), or left black where the movie's own edges are black;
  3. RIFE (rife-ncnn-vulkan, model v4.6) adds one frame between every two: 30 FPS. Across a scene cut the new frame
     repeats the previous one instead of blending two shots;
  4. every frame is enlarged 9x by one of two recipes (chosen by the user 2026-12-15, from 4K crops), pulled back to
     the source frame by back-projection and fitted to 3840x2160:
       - 4x-UltraSharp (Kim2091, ESRGAN) twice, shrunk to 9x (Lanczos): sharpest lines and textures on the CG movies.
         The model is downloaded from its author's link and checked (SHA-256); Kongo does not redistribute it;
       - realesr-animevideov3 3x + 3x for the movies in ANIME: UltraSharp draws scratches inside small text (the
         typed text of OP02_A, the Japanese lines of G_OVER00) and dirty outlines on the flat characters. Step 5
         cannot see that (it compares averages), so look at 4K crops of text before changing a recipe;
  5. every 4K frame is checked against what it came from (shrunk back to native size and compared); a frame that
     drifted from its source stops the build (no unverified upscale reaches the pack);
  6. frames are written as JPEG plus index.bin: per source frame a luminance signature of the frame as the game shows
     it, and the disc sector where its data starts, so the runtime replaces exactly that frame of that movie.
Audio, timing and the game's own playback logic are untouched: the runtime swaps the picture only.

Runs under ComfyUI's embedded Python (numpy + Pillow + PyTorch/spandrel for the upscale; ComfyUI also runs the
outpainting).

    <ComfyUI>\\python_embeded\\python.exe -s make_fmv_pack.py <kongo root> --comfy <ComfyUI dir> [--movies A,B] [--out DIR]
"""
import argparse
import glob
import os
import shutil
import struct
import subprocess
import sys
import time

import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(HERE, "..", "disc"))
import outpaint  # noqa: E402
from iso9660 import Disc  # noqa: E402

OUT_W, OUT_H = 3840, 2160   # 16:9 4K
JPEG_Q = 95                 # UltraSharp recipe
JPEG_Q_ANIME = 92           # animevideov3 recipe: softer picture, nothing gained above this
SIG_W, SIG_H = 32, 24
SUB = 2                     # 15 FPS source -> 30 FPS
FPS_NUM, FPS_DEN = 15, 1
# 4x-UltraSharp (Kim2091), CC-BY-NC-SA-4.0: downloaded from the author's repository, never redistributed
MODEL_URL = "https://huggingface.co/Kim2091/UltraSharp/resolve/main/4x-UltraSharp.pth"
MODEL_SHA256 = "a5812231fc936b42af08a5edba784195495d303d5b3248c24489ef0c4021fe01"
ANIME = {"OP02_A", "G_OVER00"}  # movies enlarged with realesr-animevideov3 (text, flat shapes)
CHUNK = 48                  # frames per animevideov3 batch (keeps the 4K intermediates small on disk)
TILE, PAD = 480, 16         # second pass: tiles of the 4x frame (8 GB GPU), overlapped so the seams don't show
MAX_MEAN = 6.0              # verification: mean |4K shrunk back - source| over the frame
BP_ROUNDS = 2               # back-projection rounds (see back_project)
MAX_BLOCK = 24.0            # verification: worst 16x16 block mean
# Sectors between the start of a frame's data on the disc and the sector the CD is delivering when the game shows
# that frame (the game decodes a frame after reading it, and reads ahead while it is on screen). Measured in game
# 2026-12-07 on ATLUS/OP01/OP02_A: frame N is on screen while sectors start+10N+25 .. +32 are delivered, the same in
# all three; 24 keeps one sector of margin at each end (see docs/dev/fmv.md).
FRAME_LBA_LAG = 24
RAW = 2352


def fail(msg):
    print("make_fmv_pack: " + msg, file=sys.stderr)
    sys.exit(1)


def find_exe(root, sub, name):
    for base, _, files in os.walk(os.path.join(root, "third_party", sub)):
        if name in files:
            return os.path.join(base, name)
    exe = shutil.which(name)
    if not exe:
        fail(f"{name} não encontrado (third_party\\{sub})")
    return exe


def run(cmd):
    r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace")
    if r.returncode:
        fail(f"{os.path.basename(cmd[0])} falhou ({r.returncode}):\n{r.stdout[-2000:]}")
    return r.stdout


def str_movies(disc):
    return [(p.lstrip("/").split(".")[0], lba, size) for p, lba, size in disc.walk() if p.upper().endswith(".STR")]


def scan(disc_path, lba, size):
    """First disc sector of every video frame, and the frame size, from the STR sector headers."""
    first, dims = {}, set()
    with open(disc_path, "rb") as f:
        for i in range(size // 2048):
            f.seek((lba + i) * RAW)
            s = f.read(56)
            if s[18] & 0x04 or s[24:28] != b"\x60\x01\x01\x80":  # audio sector / not a video chunk
                continue
            frame = struct.unpack("<I", s[32:36])[0]
            first.setdefault(frame, lba + i)
            dims.add(struct.unpack("<HH", s[40:44]))
    if len(dims) != 1:
        fail(f"tamanhos de quadro variados no STR: {dims}")
    frames = sorted(first)
    if frames != list(range(frames[0], frames[0] + len(frames))):
        fail("numeração de quadros do STR com buracos")
    return [first[k] for k in frames], dims.pop()


def decode(disc_path, lba, size, work, ffmpeg):
    src = os.path.join(work, "src")
    if glob.glob(os.path.join(src, "*.png")):
        return src
    os.makedirs(src, exist_ok=True)
    raw = os.path.join(work, "movie.str")
    with open(disc_path, "rb") as f, open(raw, "wb") as o:
        f.seek(lba * RAW)
        o.write(f.read(size // 2048 * RAW))
    run([ffmpeg, "-v", "error", "-y", "-f", "psxstr", "-i", raw, "-map", "0:v", os.path.join(src, "%06d.png")])
    os.remove(raw)
    return src


def signature(rgb):
    """Same as gpu_fmv_hd.c signature(): mean luminance (r*77+g*150+b*29)>>8 over a SIG_W x SIG_H grid."""
    c = rgb.astype(np.int64)  # all three channels: uint8 * 150 would wrap around in NumPy 2
    y = (c[..., 0] * 77 + c[..., 1] * 150 + c[..., 2] * 29) >> 8
    h, w = y.shape
    out = np.zeros((SIG_H, SIG_W), np.uint8)
    for gy in range(SIG_H):
        ya, yb = gy * h // SIG_H, (gy + 1) * h // SIG_H
        for gx in range(SIG_W):
            xa, xb = gx * w // SIG_W, (gx + 1) * w // SIG_W
            cell = y[ya:yb, xa:xb]
            out[gy, gx] = cell.sum() // cell.size if cell.size else 0
    return out


def interpolate(rife, wide, work, cuts):
    """2N frames: odd = the 16:9 frames, even = RIFE midpoints (a held frame across a scene cut)."""
    x2 = os.path.join(work, "x2")
    n = len(glob.glob(os.path.join(wide, "*.png")))
    if len(glob.glob(os.path.join(x2, "*.png"))) == 2 * n:
        return x2
    shutil.rmtree(x2, ignore_errors=True)
    os.makedirs(x2)
    model = os.path.join(os.path.dirname(rife), "rife-v4.6")
    run([rife, "-i", wide, "-o", x2, "-m", model])
    out = sorted(glob.glob(os.path.join(x2, "*.png")))
    if len(out) != 2 * n:
        fail(f"RIFE devolveu {len(out)} quadros, esperava {2 * n}")
    for i in range(n - 1):
        if cuts[i + 1]:  # frames i and i+1 are different shots: hold frame i
            shutil.copyfile(out[2 * i], out[2 * i + 1])
    shutil.copyfile(out[-2], out[-1])  # after the last frame: hold it
    return x2


def fit(img):
    """Fit a 9x frame to OUT_W x OUT_H keeping its aspect (16:9 frames fill it; wider ones get black bars)."""
    w, h = img.size
    s = min(OUT_W / w, OUT_H / h)
    nw, nh = int(round(w * s)), int(round(h * s))
    if (nw, nh) != (w, h):
        img = img.resize((nw, nh), Image.LANCZOS)
    if (nw, nh) == (OUT_W, OUT_H):
        return img
    canvas = Image.new("RGB", (OUT_W, OUT_H))
    canvas.paste(img, ((OUT_W - nw) // 2, (OUT_H - nh) // 2))
    return canvas


def back_project(hd, native, rounds=BP_ROUNDS):
    """Make the 9x frame agree with the native one at native resolution: shrink it (area average), enlarge the
    difference to the native frame (bicubic) and add it back. Keeps the model's detail but not its changes of tone or
    contrast (on a fade the model draws text at full strength; the original has it half faded)."""
    ref = np.asarray(native, np.float32)
    nh, nw = ref.shape[:2]
    a = np.asarray(hd, np.float32).copy()
    big = (a.shape[1], a.shape[0])
    for _ in range(rounds):
        back = np.asarray(Image.fromarray(np.clip(a + 0.5, 0, 255).astype(np.uint8)).resize((nw, nh), Image.BOX),
                          np.float32)
        diff = ref - back
        a += np.stack([np.asarray(Image.fromarray(diff[..., c], "F").resize(big, Image.BICUBIC)) for c in range(3)], 2)
    return Image.fromarray(np.clip(a + 0.5, 0, 255).astype(np.uint8))


def verify(hd, native):
    """Shrink the 4K frame back to the native frame's size (area average) and compare."""
    nw, nh = native.size
    s = min(OUT_W / nw, OUT_H / nh)
    cw, ch = int(round(nw * s)), int(round(nh * s))
    x0, y0 = (OUT_W - cw) // 2, (OUT_H - ch) // 2
    back = np.asarray(hd.crop((x0, y0, x0 + cw, y0 + ch)).resize((nw, nh), Image.BOX), np.float32)
    ref = np.asarray(native, np.float32)
    d = np.abs(back - ref).mean(axis=2)
    bh, bw = nh // 16 * 16, nw // 16 * 16
    blocks = d[:bh, :bw].reshape(bh // 16, 16, bw // 16, 16).mean(axis=(1, 3))
    return float(d.mean()), float(blocks.max())


def load_model(root):
    """4x-UltraSharp on the GPU in fp16 (spandrel, which ComfyUI ships)."""
    import hashlib
    import urllib.request
    path = os.path.join(root, "build", "upscale-models", "4x-UltraSharp.pth")
    if not os.path.exists(path):
        os.makedirs(os.path.dirname(path), exist_ok=True)
        print("baixando 4x-UltraSharp (Kim2091)...", flush=True)
        urllib.request.urlretrieve(MODEL_URL, path + ".tmp")
        os.replace(path + ".tmp", path)
    with open(path, "rb") as f:
        if hashlib.sha256(f.read()).hexdigest() != MODEL_SHA256:
            fail(f"{path}: SHA-256 diferente do esperado (apague o arquivo para baixar de novo)")
    import torch
    from spandrel import ModelLoader
    if not torch.cuda.is_available():
        fail("a ampliação precisa de GPU NVIDIA (CUDA) no Python do ComfyUI")
    return ModelLoader().load_from_file(path).cuda().eval().half()


def run_model(model, img):
    """One 4x pass, tiled with an overlap; returns a PIL image."""
    import torch
    x = torch.from_numpy(np.asarray(img, np.float32) / 255).permute(2, 0, 1)[None].cuda().half()
    _, _, h, w = x.shape
    out = torch.empty((1, 3, h * 4, w * 4), dtype=torch.half, device="cuda")
    with torch.no_grad():
        for y in range(0, h, TILE):
            for xx in range(0, w, TILE):
                y0, x0 = max(0, y - PAD), max(0, xx - PAD)
                y1, x1 = min(h, y + TILE + PAD), min(w, xx + TILE + PAD)
                ye, xe = min(h, y + TILE), min(w, xx + TILE)
                r = model(x[:, :, y0:y1, x0:x1])
                out[:, :, y * 4:ye * 4, xx * 4:xe * 4] = r[:, :, (y - y0) * 4:(ye - y0) * 4, (xx - x0) * 4:(xe - x0) * 4]
    a = out[0].float().clamp(0, 1).mul(255).add(0.5).byte().permute(1, 2, 0).cpu().numpy()
    return Image.fromarray(a)


def finish(big, native, dst, quality, name, i):
    """Back-project, fit to 4K, verify against the source and write the JPEG. Returns the scores."""
    hd = fit(back_project(big, native))
    mean, block = verify(hd, native)
    if mean > MAX_MEAN or block > MAX_BLOCK:
        fail(f"{name} quadro HD {i}: ampliação diverge do original (média {mean:.1f}, bloco {block:.1f})")
    hd.save(dst + ".tmp.jpg", quality=quality, subsampling=0)
    os.replace(dst + ".tmp.jpg", dst)
    return mean, block


def enlarge_ultrasharp(model, todo):
    """4x + 4x, shrunk to 9x; yields (index, native, enlarged)."""
    for i, p in todo:
        native = Image.open(p).convert("RGB")
        big = run_model(model, run_model(model, native))
        yield i, native, big.resize((native.width * 9, native.height * 9), Image.LANCZOS)


def enlarge_anime(esrgan, todo, work):
    """realesr-animevideov3 3x + 3x in batches; yields (index, native, enlarged)."""
    tmp = [os.path.join(work, t) for t in ("up_in", "up_a", "up_b")]
    for c in range(0, len(todo), CHUNK):
        for t in tmp:
            shutil.rmtree(t, ignore_errors=True)
            os.makedirs(t)
        for i, p in todo[c:c + CHUNK]:
            shutil.copyfile(p, os.path.join(tmp[0], f"{i:06d}.png"))
        for a, b in ((tmp[0], tmp[1]), (tmp[1], tmp[2])):
            run([esrgan, "-i", a, "-o", b, "-n", "realesr-animevideov3-x3", "-s", "3"])
        for i, p in todo[c:c + CHUNK]:
            yield i, Image.open(p).convert("RGB"), Image.open(os.path.join(tmp[2], f"{i:06d}.png")).convert("RGB")
    for t in tmp:
        shutil.rmtree(t, ignore_errors=True)


def upscale(model, esrgan, x2, frames_dir, work, name):
    """Enlarge every frame with the movie's recipe. Returns the worst verification scores.
    Resumes: frames already written are skipped."""
    src = sorted(glob.glob(os.path.join(x2, "*.png")))
    os.makedirs(frames_dir, exist_ok=True)
    path = lambda i: os.path.join(frames_dir, f"{i:06d}.jpg")
    todo = [(i, p) for i, p in enumerate(src) if not os.path.exists(path(i))]
    anime = name.upper() in ANIME
    frames = enlarge_anime(esrgan, todo, work) if anime else enlarge_ultrasharp(model, todo)
    worst = (0.0, 0.0)
    t = time.time()
    for i, native, big in frames:
        mean, block = finish(big, native, path(i), JPEG_Q_ANIME if anime else JPEG_Q, name, i)
        worst = (max(worst[0], mean), max(worst[1], block))
        if (i + 1) % 50 == 0:
            print(f"  {name}: {i + 1}/{len(src)} quadros 4K ({(time.time() - t) / 60:.0f} min)", flush=True)
    return worst


def write_index(path, src, lbas, file_lba, file_sectors, disp, off):
    """FMVHD003 (runtime/include/gpu_fmv_hd.h): header, SIG_W x SIG_H signature per source frame, start LBA per frame."""
    w, h = Image.open(src[0]).size
    with open(path, "wb") as f:
        f.write(struct.pack("<8s", b"FMVHD003"))
        f.write(struct.pack("<10I", len(src), SIG_W, SIG_H, SUB, FPS_NUM, FPS_DEN, w, h, disp[0], disp[1]))
        f.write(struct.pack("<2i", off[0], off[1]))
        f.write(struct.pack("<2i", file_lba, file_lba + file_sectors - 1))
        for p in src:
            f.write(signature(np.asarray(Image.open(p).convert("RGB"))).tobytes())
        for lba in lbas:
            f.write(struct.pack("<i", lba + FRAME_LBA_LAG))


def main(argv):
    for stream in (sys.stdout, sys.stderr):
        stream.reconfigure(encoding="utf-8", errors="replace")
    ap = argparse.ArgumentParser()
    ap.add_argument("root")
    ap.add_argument("--comfy", default="")
    ap.add_argument("--movies", default="")
    ap.add_argument("--out", default="")
    ap.add_argument("--index-only", action="store_true",
                    help="only rewrite index.bin (signatures + frame sectors) of movies whose 4K frames already exist")
    a = ap.parse_args(argv[1:])
    if not a.comfy and not a.index_only:
        fail("--comfy <pasta do ComfyUI> é obrigatório (só --index-only dispensa)")
    root = os.path.abspath(a.root)
    disc_path = os.path.join(root, "disc", "smt1_en.bin")
    out = a.out or os.path.join(root, "port", "Kongo", "build-release", "fmv_hd")
    ffmpeg = find_exe(root, "ffmpeg", "ffmpeg.exe")
    rife = find_exe(root, "rife", "rife-ncnn-vulkan.exe")
    disc = Disc(disc_path)
    movies = str_movies(disc)
    if a.movies:
        want = set(a.movies.upper().split(","))
        movies = [m for m in movies if m[0].upper() in want]
    os.makedirs(out, exist_ok=True)
    names = {m[0].upper() for m in movies}
    model = load_model(root) if names - ANIME and not a.index_only else None
    esrgan = find_exe(root, "realesrgan", "realesrgan-ncnn-vulkan.exe") if names & ANIME and not a.index_only else None
    done = []
    for name, lba, size in movies:
        t0 = time.time()
        work = os.path.join(root, "build", "fmv_work", name)
        os.makedirs(work, exist_ok=True)
        lbas, (w, h) = scan(disc_path, lba, size)
        src = decode(disc_path, lba, size, work, ffmpeg)
        frames = sorted(glob.glob(os.path.join(src, "*.png")))
        if len(frames) != len(lbas):
            fail(f"{name}: ffmpeg decodificou {len(frames)} quadros, o disco tem {len(lbas)}")
        dst = os.path.join(out, name)
        if a.index_only:
            have = len(glob.glob(os.path.join(dst, "frames", "*.jpg")))
            if have != len(frames) * SUB:
                fail(f"{name}: --index-only, mas há {have} quadros 4K (esperava {len(frames) * SUB})")
            write_index(os.path.join(dst, "index.bin"), frames, lbas, lba, size // 2048, (320, 240), (-1, -1))
            done.append(name)
            print(f"{name}: index.bin reescrito", flush=True)
            continue
        wide = os.path.join(work, "wide")
        if outpaint.wide_size(w, h)[0] <= w:  # already 16:9 or wider: the frame itself
            wide = src
        elif len(glob.glob(os.path.join(wide, "*.png"))) != len(frames):
            run([sys.executable, "-s", os.path.join(HERE, "outpaint.py"), a.comfy, src, wide,
                 "--prompt", PROMPTS.get(name, "cinematic CG animation, continuous scene"),
                 "--negative", NEGATIVES.get(name, "")])
        _, cuts, _ = outpaint.plan(frames)
        x2 = interpolate(rife, wide, work, cuts)
        worst = upscale(model, esrgan, x2, os.path.join(dst, "frames"), work, name)
        disp = (320, 240)
        off = (-1, -1)  # centred in the 320x240 display
        write_index(os.path.join(dst, "index.bin"), frames, lbas, lba, size // 2048, disp, off)
        done.append(name)
        print(f"{name}: {len(frames)} quadros -> {len(frames) * SUB} em 4K 16:9 30 FPS "
              f"(pior verificação: média {worst[0]:.1f}, bloco {worst[1]:.1f}) em {time.time() - t0:.0f} s", flush=True)
    names = set(done)
    if os.path.exists(os.path.join(out, "liste.txt")):
        with open(os.path.join(out, "liste.txt"), encoding="utf-8") as f:
            names |= {s.strip() for s in f if s.strip() and not s.startswith("#")}
    with open(os.path.join(out, "liste.txt"), "w", encoding="utf-8", newline="\n") as f:
        f.write("# Kongo T042: HD movies (16:9, 4K, 30 FPS) made from the game's own STR files\n")
        f.write("".join(n + "\n" for n in sorted(names)))
    return 0


PROMPTS = {
    "ATLUS": "giant glowing crystal 3D letters flying through dark space, blue lightning bolts, sparks, "
             "bright light flares, deep black background, cinematic 3D CG logo animation",
    "OP01": "glowing rainbow magic circle with a hexagram on a black background, blue laser beam, "
            "cinematic 3D CG animation",
    "OP02_A": "computer terminal text on a black screen",
    "KONGO": "golden spiral galaxy nebula in deep space, glowing stars and particles, cinematic 3D CG animation",
    "G_OVER00": "grey misty sky over a calm grey sea, distant mountains on the horizon, fog, cinematic 3D CG",
    "END00": "glowing rainbow magic circle with a hexagram on a black background, blue laser beam, "
             "cinematic 3D CG animation",
}

# Extra negative terms: with "tunnel"/"red light" in the prompt the model drew a static machine wall on both sides.
NEGATIVES = {
    "ATLUS": "machinery, wall panels, doors, pillars, buildings, interior, lamps",
}

if __name__ == "__main__":
    sys.exit(main(sys.argv))
