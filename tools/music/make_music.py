#!/usr/bin/env python3
"""T071: build the battle music remix for the game (port/Kongo/src/kongo_bgm.c), on the user's PC.

Remix: "Shin Megami Tensei I - Battle Theme [Remix]" by Tonica ★GF★ — https://youtu.be/rZcbfJxa5Us
Source: music/battle_remix.mp3 (checked by SHA-256: the loop points below belong to that exact file).
Output: <exe dir>/music/battle_remix.kbgm = header "KBGM", rate, frames, loop start, loop end (u32 LE each), then
stereo S16 44100 Hz. Without the source this does nothing and the game keeps its own battle music.

The remix plays its whole arrangement twice, 85.333 s apart, and fades out at the end; the game loops from 184.0 s
back to 98.667 s (waveform correlation 0.81), with a 50 ms crossfade in the runtime. The level is matched to the
game's own battle music (−13.6 dBFS RMS, measured from the game's SPU output).
    python -I tools/music/make_music.py [<repo root>] [--out <dir>]
"""
import argparse
import hashlib
import os
import shutil
import struct
import subprocess
import sys

SRC = os.path.join("music", "battle_remix.mp3")
SRC_SHA256 = "567910cbab4fa5c7016bd47e36880c01d1b3a4d37b0314d7af4e3a517c809c2d"
RATE = 44100
LOOP_START = 4351200   # 98.667 s
LOOP_END = 8114400     # 184.0 s
TARGET_DBFS = -13.6


def fail(msg):
    print(f"ERRO: {msg}", file=sys.stderr)
    sys.exit(1)


def find_ffmpeg(root):
    for base, _, files in os.walk(os.path.join(root, "third_party", "ffmpeg")):
        if "ffmpeg.exe" in files:
            return os.path.join(base, "ffmpeg.exe")
    exe = shutil.which("ffmpeg")
    if not exe:
        fail("ffmpeg não encontrado (third_party\\ffmpeg)")
    return exe


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    ap = argparse.ArgumentParser()
    ap.add_argument("root", nargs="?", default=os.path.dirname(os.path.dirname(here)))
    ap.add_argument("--out", default=None)
    a = ap.parse_args()
    src = os.path.join(a.root, SRC)
    out_dir = a.out or os.path.join(a.root, "port", "Kongo", "build-release", "music")
    if not os.path.isfile(src):
        print(f"pulado: {SRC} não existe (o jogo usa a música de batalha original)")
        return
    with open(src, "rb") as f:
        if hashlib.sha256(f.read()).hexdigest() != SRC_SHA256:
            fail(f"{SRC} não é o arquivo esperado (SHA-256 diferente): os pontos de loop não valeriam")
    r = subprocess.run([find_ffmpeg(a.root), "-v", "error", "-i", src, "-vn", "-ac", "2", "-ar", str(RATE),
                        "-f", "s16le", "-"], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    if r.returncode:
        fail("ffmpeg: " + r.stderr.decode(errors="replace").strip())
    pcm = r.stdout
    frames = len(pcm) // 4
    if frames < LOOP_END:
        fail(f"áudio decodificado curto demais ({frames} quadros)")
    n = len(pcm) // 2
    samples = struct.unpack(f"<{n}h", pcm[:n * 2])
    rms = (sum(s * s for s in samples) / n) ** 0.5 / 32768
    gain = 10 ** (TARGET_DBFS / 20) / rms
    if gain > 1:
        gain = 1.0
    scaled = struct.pack(f"<{n}h", *(int(round(s * gain)) for s in samples))
    os.makedirs(out_dir, exist_ok=True)
    path = os.path.join(out_dir, "battle_remix.kbgm")
    with open(path + ".tmp", "wb") as f:
        f.write(b"KBGM" + struct.pack("<4I", RATE, frames, LOOP_START, LOOP_END))
        f.write(scaled)
    os.replace(path + ".tmp", path)
    print(f"ok: {path} ({frames / RATE:.1f} s, ganho {gain:.3f}, loop {LOOP_START / RATE:.3f}-{LOOP_END / RATE:.3f} s)")


if __name__ == "__main__":
    main()
