#!/usr/bin/env python3
"""T042: widen the game's 4:3 movies to 16:9 by AI video outpainting (Wan 2.1 VACE 1.3B through ComfyUI).

Only the two side strips are generated. The centre of every output frame is the movie's own decoded frame,
pixel for pixel, so the picture the game shows is never altered; the sides are drawn by the video model, which sees
the whole shot (up to 81 frames per window) and keeps them consistent over time. Frames whose left and right edges
are black (titles, text on black, logos) get black sides without AI, and frames whose edges are a flat colour
(fades to white or black, flashes) get that colour extended: the model invents objects on empty edges.

Runs under ComfyUI's own Python (python_embeded: torch, numpy, Pillow), and starts a private ComfyUI server whose
input/output folders live in the work folder (the user's ComfyUI folders are not touched).

    python_embeded\\python.exe outpaint.py <comfyui dir> <src frames dir> <out dir> [--prompt TEXT] [--negative TEXT] [--port N]

<src frames dir> holds 000001.png... (the decoded movie, ffmpeg numbering). <out dir> receives the same names at
the movie's height and 16:9 width (e.g. 320x240 -> 428x240: 54 generated columns each side).
"""
import argparse
import glob
import json
import os
import shutil
import subprocess
import sys
import time
import urllib.request

import numpy as np
from PIL import Image

GEN_H = 480                 # generation height (Wan 1.3B is trained at 480p)
WINDOW = 81                 # frames per generation window (4k+1)
CONTEXT = 9                 # frames carried over from the previous window as known content (4k+1)
EDGE_COLS = 6               # source columns checked at each edge
EDGE_LUMA = 24              # an edge brighter than this needs generated sides
FLAT_TEX, FLAT_STD = 0.25, 2.0  # edge strips with less neighbour change / spread than this are a flat colour
CUT_DIFF = 20               # scene cut: mean change of the brightness-normalised 80x60 luminance above this...
CUT_RATIO = 2.5             # ...and this many times the largest change among the 2 frames before and after
MARGIN = 6                  # frames generated before/after a busy run, so sides fade in with the picture
MERGE_GAP = 12              # busy runs closer than this are generated as one
FEATHER = 4                 # columns (native) over which generated sides blend into the original edge
STEPS, CFG, SHIFT = 24, 5.0, 8.0
NEGATIVE = ("text, letters, subtitles, watermark, logo, black bars, borders, frame, split screen, static, blurry, "
            "low quality, jpeg artifacts, deformed, flicker, overexposed")


def fail(msg):
    print("outpaint: " + msg, file=sys.stderr)
    sys.exit(1)


def wide_size(w, h):
    """16:9 width at the movie's own height (even), and the generation canvas (multiple of 16)."""
    cw = int(round(h * 16 / 9 / 2)) * 2
    s = GEN_H / h
    gw = int(np.ceil(cw * s / 16)) * 16
    return max(cw, w), gw, s


def luma(a):
    return (a[..., 0] * 77 + a[..., 1] * 150 + a[..., 2] * 29) >> 8


def plan(frames):
    """Segments [a, b] (inclusive, 0-based) that need generated sides, split at scene cuts."""
    n = len(frames)
    busy, cut, flat = [False] * n, [False] * n, [False] * n
    diff = [0.0] * n
    prev = None
    for i, f in enumerate(frames):
        img = Image.open(f).convert("RGB")
        y = luma(np.asarray(img, dtype=np.int32))
        flat[i] = all(np.abs(np.diff(e, axis=0)).mean() + np.abs(np.diff(e, axis=1)).mean() < FLAT_TEX
                      and e.std() < FLAT_STD for e in (y[:, :EDGE_COLS], y[:, -EDGE_COLS:]))
        bright = max(y[:, :EDGE_COLS].max(), y[:, -EDGE_COLS:].max()) > EDGE_LUMA
        busy[i] = bright and not flat[i]
        flat[i] = flat[i] and bright  # dark flat edges (black, stars on black) stay inside a generated run
        # Cut test on a small, brightness-normalised copy: fades and fine fast detail barely register.
        small = luma(np.asarray(img.resize((80, 60), Image.BOX), dtype=np.int32)).astype(np.float32)
        small -= small.mean()
        if prev is not None:
            diff[i] = float(np.abs(small - prev).mean())
        prev = small
    for i in range(1, n):  # a cut is an isolated spike: much larger than the changes around it
        around = [diff[k] for k in (i - 2, i - 1, i + 1, i + 2) if 1 <= k < n]
        cut[i] = diff[i] > CUT_DIFF and diff[i] > CUT_RATIO * max(around + [1.0])
    runs, i = [], 0
    while i < n:
        if busy[i]:
            j = i
            while j + 1 < n and busy[j + 1]:
                j += 1
            runs.append([max(0, i - MARGIN), min(n - 1, j + MARGIN)])
            i = j + 1
        else:
            i += 1
    merged = []
    for r in runs:
        if merged and r[0] - merged[-1][1] <= MERGE_GAP:
            merged[-1][1] = max(merged[-1][1], r[1])
        else:
            merged.append(r)
    segs = []
    for a, b in merged:  # a scene cut starts a new segment (the model must not carry one shot into the next);
        s = None         # flat bright frames are left out (filled with their edge colour)
        for k in range(a, b + 1):
            if flat[k] or (cut[k] and s is not None):
                if s is not None:
                    segs.append((s, k - 1))
                s = None
            if not flat[k] and s is None:
                s = k
        if s is not None:
            segs.append((s, b))
    return segs, cut, flat


class Comfy:
    def __init__(self, comfy_dir, work, port):
        self.url = f"http://127.0.0.1:{port}"
        self.inp = os.path.join(work, "comfy_in")
        self.out = os.path.join(work, "comfy_out")
        for d in (self.inp, self.out):
            os.makedirs(d, exist_ok=True)
        py = os.path.join(comfy_dir, "python_embeded", "python.exe")
        main = os.path.join(comfy_dir, "ComfyUI", "main.py")
        self.log = open(os.path.join(work, "comfy.log"), "w", encoding="utf-8", errors="replace")
        self.proc = subprocess.Popen([py, "-s", main, "--port", str(port), "--disable-auto-launch",
                                      "--input-directory", self.inp, "--output-directory", self.out],
                                     cwd=os.path.join(comfy_dir, "ComfyUI"), stdout=self.log, stderr=subprocess.STDOUT)
        for _ in range(240):
            if self.proc.poll() is not None:
                fail(f"ComfyUI saiu ({self.proc.returncode}); veja {self.log.name}")
            try:
                urllib.request.urlopen(self.url + "/system_stats", timeout=2).read()
                return
            except OSError:
                time.sleep(1)
        fail("ComfyUI não respondeu")

    def run(self, graph):
        req = urllib.request.Request(self.url + "/prompt", data=json.dumps({"prompt": graph}).encode(),
                                     headers={"Content-Type": "application/json"})
        try:
            pid = json.load(urllib.request.urlopen(req))["prompt_id"]
        except urllib.error.HTTPError as e:
            fail("ComfyUI recusou o grafo: " + e.read().decode(errors="replace")[:2000])
        while True:
            time.sleep(2)
            if self.proc.poll() is not None:
                fail(f"ComfyUI caiu; veja {self.log.name}")
            h = json.load(urllib.request.urlopen(f"{self.url}/history/{pid}"))
            if pid in h:
                st = h[pid].get("status", {})
                if st.get("status_str") == "error":
                    fail("erro no ComfyUI: " + json.dumps(st.get("messages", []))[-2000:])
                return h[pid]["outputs"]

    def close(self):
        self.proc.terminate()
        try:
            self.proc.wait(20)
        except subprocess.TimeoutExpired:
            self.proc.kill()
        self.log.close()


def graph(video, mask, w, h, n, prompt, prefix, seed):
    return {
        "1": {"class_type": "UNETLoader", "inputs": {"unet_name": "wan2.1_vace_1.3B_fp16.safetensors",
                                                     "weight_dtype": "default"}},
        "2": {"class_type": "CLIPLoader", "inputs": {"clip_name": "umt5_xxl_fp8_e4m3fn_scaled.safetensors",
                                                     "type": "wan", "device": "default"}},
        "3": {"class_type": "VAELoader", "inputs": {"vae_name": "wan_2.1_vae.safetensors"}},
        "4": {"class_type": "CLIPTextEncode", "inputs": {"text": prompt, "clip": ["2", 0]}},
        "5": {"class_type": "CLIPTextEncode", "inputs": {"text": NEGATIVE, "clip": ["2", 0]}},
        "6": {"class_type": "LoadVideo", "inputs": {"file": video}},
        "7": {"class_type": "GetVideoComponents", "inputs": {"video": ["6", 0]}},
        "8": {"class_type": "LoadVideo", "inputs": {"file": mask}},
        "9": {"class_type": "GetVideoComponents", "inputs": {"video": ["8", 0]}},
        "10": {"class_type": "ImageToMask", "inputs": {"image": ["9", 0], "channel": "red"}},
        "11": {"class_type": "ModelSamplingSD3", "inputs": {"model": ["1", 0], "shift": SHIFT}},
        "12": {"class_type": "WanVaceToVideo", "inputs": {"positive": ["4", 0], "negative": ["5", 0], "vae": ["3", 0],
                                                          "width": w, "height": h, "length": n, "batch_size": 1,
                                                          "strength": 1.0, "control_video": ["7", 0],
                                                          "control_masks": ["10", 0]}},
        "13": {"class_type": "KSampler", "inputs": {"model": ["11", 0], "positive": ["12", 0], "negative": ["12", 1],
                                                    "latent_image": ["12", 2], "seed": seed, "steps": STEPS, "cfg": CFG,
                                                    "sampler_name": "uni_pc", "scheduler": "simple", "denoise": 1.0}},
        "14": {"class_type": "TrimVideoLatent", "inputs": {"samples": ["13", 0], "trim_amount": ["12", 3]}},
        "15": {"class_type": "VAEDecode", "inputs": {"samples": ["14", 0], "vae": ["3", 0]}},
        "16": {"class_type": "SaveImage", "inputs": {"images": ["15", 0], "filename_prefix": prefix}},
    }


def encode(frames, path):
    """Lossless video (FFV1) from a list of HxWx3 uint8 arrays."""
    h, w = frames[0].shape[:2]
    p = subprocess.Popen(["ffmpeg", "-v", "error", "-y", "-f", "rawvideo", "-pix_fmt", "rgb24", "-s", f"{w}x{h}",
                          "-r", "15", "-i", "-", "-c:v", "ffv1", path], stdin=subprocess.PIPE)
    for f in frames:
        p.stdin.write(np.ascontiguousarray(f).tobytes())
    p.stdin.close()
    if p.wait():
        fail("ffmpeg falhou ao gravar " + path)


def outpaint_segment(comfy, src, a, b, w, h, cw, gw, s, prompt, tag):
    """Generated 16:9 frames (gw x GEN_H, numpy) for source frames a..b."""
    cx = (gw - int(round(w * s))) // 2
    center_w = int(round(w * s))
    out, prev_tail, k = [], [], a
    while k <= b:
        ctx = prev_tail[-CONTEXT:] if prev_tail else []
        take = min(WINDOW - len(ctx), b - k + 1)
        n = len(ctx) + take
        n4 = ((n - 1 + 3) // 4) * 4 + 1          # 4k+1 frames; padding frames repeat the last one
        vid, msk = [], []
        for c in ctx:
            vid.append(c)
            msk.append(np.zeros((GEN_H, gw, 3), np.uint8))
        for i in range(k, k + take):
            canvas = np.full((GEN_H, gw, 3), 127, np.uint8)
            canvas[:, cx:cx + center_w] = np.asarray(Image.open(src[i]).convert("RGB").resize((center_w, GEN_H),
                                                                                                Image.LANCZOS))
            m = np.full((GEN_H, gw, 3), 255, np.uint8)
            m[:, cx:cx + center_w] = 0
            vid.append(canvas)
            msk.append(m)
        while len(vid) < n4:
            vid.append(vid[-1])
            msk.append(msk[-1])
        name = f"{tag}_{k:06d}"
        encode(vid, os.path.join(comfy.inp, name + "_v.mkv"))
        encode(msk, os.path.join(comfy.inp, name + "_m.mkv"))
        t0 = time.time()
        comfy.run(graph(name + "_v.mkv", name + "_m.mkv", gw, GEN_H, n4, prompt, name, 1234 + k))
        got = sorted(glob.glob(os.path.join(comfy.out, name + "_*.png")))
        if len(got) < n:
            fail(f"{name}: ComfyUI devolveu {len(got)} quadros, esperava {n}")
        gen = [np.asarray(Image.open(g).convert("RGB")) for g in got[:n]]
        for g in got:
            os.remove(g)
        for p in ("_v.mkv", "_m.mkv"):
            os.remove(os.path.join(comfy.inp, name + p))
        new = gen[len(ctx):]
        out += new
        prev_tail = (prev_tail + new)[-CONTEXT:]
        print(f"  {tag}: quadros {k + 1}-{k + take} gerados em {time.time() - t0:.0f} s", flush=True)
        k += take
    return out


SEAM_COLS, SEAM_ROWS, SEAM_MAX = 3, 15, 48.0


def match_sides(canvas, src, x0, w):
    """Remove tone seams: shift each generated side, per row, so its columns next to the picture match the
    picture's own edge colour; the shift fades out linearly towards the outer border."""
    k = np.ones(SEAM_ROWS, np.float32) / SEAM_ROWS
    for side, inner, outer in ((slice(0, x0), slice(x0 - SEAM_COLS, x0), slice(0, SEAM_COLS)),
                               (slice(x0 + w, canvas.shape[1]), slice(x0 + w, x0 + w + SEAM_COLS),
                                slice(w - SEAM_COLS, w))):
        d = src[:, outer].mean(1) - canvas[:, inner].mean(1)          # (h, 3)
        pad = np.pad(d, ((SEAM_ROWS // 2, SEAM_ROWS // 2), (0, 0)), mode="edge")
        d = np.stack([np.convolve(pad[:, c], k, mode="valid") for c in range(3)], 1)
        d = np.clip(d, -SEAM_MAX, SEAM_MAX)
        # only tone mismatches: where the generated side is dark, a bright edge detail must not be smeared into it
        lum = canvas[:, inner].mean(1) @ np.array([0.30, 0.59, 0.11], np.float32)
        d *= np.clip(np.convolve(np.pad(lum, SEAM_ROWS // 2, mode="edge"), k, mode="valid") / 40.0, 0, 1)[:, None]
        n = side.stop - side.start
        ramp = (np.arange(n, dtype=np.float32) + 1) / n                # 1 at the picture, ~0 at the border
        if side.start:
            ramp = ramp[::-1]
        canvas[:, side] += d[:, None, :] * ramp[None, :, None]


def compose(src_img, gen, w, h, cw, gw, s, flat=False):
    """Native 16:9 frame: generated sides scaled to the movie's height, the original frame in the middle."""
    canvas = np.zeros((h, cw, 3), np.float32)
    x0 = (cw - w) // 2
    if gen is None and flat:  # flat bright edges: extend each edge's own colour (per row)
        a = np.asarray(src_img, np.float32)
        canvas[:, :x0] = a[:, :EDGE_COLS].mean(1, keepdims=True)
        canvas[:, x0 + w:] = a[:, -EDGE_COLS:].mean(1, keepdims=True)
    if gen is not None:
        full_w = int(round(gw / s))
        g = np.asarray(Image.fromarray(gen).resize((full_w, h), Image.LANCZOS), np.float32)
        gx = (full_w - cw) // 2
        canvas[:] = g[:, gx:gx + cw]
    src = np.asarray(src_img, np.float32)
    if gen is not None:
        match_sides(canvas, src, x0, w)
    alpha = np.ones(w, np.float32)
    if gen is not None and FEATHER:
        ramp = (np.arange(FEATHER, dtype=np.float32) + 1) / (FEATHER + 1)
        alpha[:FEATHER] = ramp
        alpha[-FEATHER:] = ramp[::-1]
    region = canvas[:, x0:x0 + w]
    canvas[:, x0:x0 + w] = src * alpha[None, :, None] + region * (1 - alpha[None, :, None])
    return Image.fromarray(np.clip(canvas + 0.5, 0, 255).astype(np.uint8))


def main(argv):
    for stream in (sys.stdout, sys.stderr):
        stream.reconfigure(encoding="utf-8", errors="replace")
    ap = argparse.ArgumentParser()
    ap.add_argument("comfy")
    ap.add_argument("src")
    ap.add_argument("out")
    ap.add_argument("--prompt", default="cinematic CG animation, continuous scene")
    ap.add_argument("--negative", default="", help="extra negative prompt terms for this movie")
    ap.add_argument("--port", type=int, default=8190)
    ap.add_argument("--fix-seams", action="store_true",
                    help="only apply the seam colour match to already written frames of the generated runs")
    ap.add_argument("--only", default="", help="a-b: generate only these source frames (1-based, for tests)")
    a = ap.parse_args(argv[1:])
    global NEGATIVE
    if a.negative:
        NEGATIVE += ", " + a.negative
    src = sorted(glob.glob(os.path.join(a.src, "*.png")))
    if not src:
        fail("sem quadros em " + a.src)
    w, h = Image.open(src[0]).size
    cw, gw, s = wide_size(w, h)
    if cw <= w:
        fail(f"{w}x{h} já é 16:9 ou mais largo")
    segs, _, flat = plan(src)
    if a.fix_seams:
        x0 = (cw - w) // 2
        for x, y in segs:
            for i in range(x, y + 1):
                f = os.path.join(a.out, os.path.basename(src[i]))
                canvas = np.asarray(Image.open(f).convert("RGB"), np.float32)
                match_sides(canvas, np.asarray(Image.open(src[i]).convert("RGB"), np.float32), x0, w)
                Image.fromarray(np.clip(canvas + 0.5, 0, 255).astype(np.uint8)).save(f)
        print(f"costuras ajustadas em {sum(y - x + 1 for x, y in segs)} quadros")
        return 0
    if a.only:
        lo, hi = (int(x) - 1 for x in a.only.split("-"))
        segs = [(max(x, lo), min(y, hi)) for x, y in segs if y >= lo and x <= hi]
    print(f"{os.path.basename(os.path.dirname(a.src.rstrip('/\\')))}: {w}x{h} -> {cw}x{h}, geração {gw}x{GEN_H}; "
          f"{sum(y - x + 1 for x, y in segs)} de {len(src)} quadros com IA em {len(segs)} trechos", flush=True)
    os.makedirs(a.out, exist_ok=True)
    work = os.path.dirname(os.path.abspath(a.out))
    gen = {}
    if segs:
        comfy = Comfy(a.comfy, work, a.port)
        try:
            for x, y in segs:
                for i, g in enumerate(outpaint_segment(comfy, src, x, y, w, h, cw, gw, s, a.prompt, "op")):
                    gen[x + i] = g
        finally:
            comfy.close()
    rng = range(len(src))
    if a.only:
        rng = range(lo, hi + 1)
    for i in rng:
        compose(Image.open(src[i]).convert("RGB"), gen.get(i), w, h, cw, gw, s, flat[i]).save(
            os.path.join(a.out, os.path.basename(src[i])))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
