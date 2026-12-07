#!/usr/bin/env python3
"""Shake / flicker detector for bursts of consecutive window captures (burstN_MM.png).

A region "shakes" when it goes A -> B -> A over three consecutive distinct captures (it changes, then comes back),
which is what a flickering or jittering screen does; steady motion or a static screen does not.
Prints one line per burst and "SHAKE: <n> shaking frames" (n > 0 = something flickers). Writes shake_report.png
(the worst frame with the shaking regions boxed) when n > 0.

Uses ffmpeg (C:/msys64/ucrt64/bin) to decode PNGs to small grey frames; no third-party Python packages.
    python shake_detect.py FOLDER
"""
import glob
import os
import re
import subprocess
import sys

FFMPEG = r"C:/msys64/ucrt64/bin/ffmpeg.exe"
W, H, GRID = 160, 120, 8          # decoded size, region grid (GRID x GRID regions)
DIFF = 6.0                       # mean abs difference that counts as "changed"


def grey(path):
    out = subprocess.run([FFMPEG, "-loglevel", "error", "-i", path, "-vf", f"scale={W}:{H}", "-f", "rawvideo",
                          "-pix_fmt", "gray", "-"], capture_output=True, check=True).stdout
    return out


def region_diff(a, b, rx, ry):
    cw, ch = W // GRID, H // GRID
    s = 0
    for y in range(ry * ch, (ry + 1) * ch):
        row = y * W
        for x in range(rx * cw, (rx + 1) * cw):
            s += abs(a[row + x] - b[row + x])
    return s / (cw * ch)


def main(argv):
    folder = argv[1] if len(argv) > 1 else "."
    groups = {}
    for f in glob.glob(os.path.join(folder, "burst*_*.png")):
        m = re.match(r"burst(\d+)_(\d+)\.png$", os.path.basename(f))
        if m:
            groups.setdefault(int(m.group(1)), []).append((int(m.group(2)), f))
    total = 0
    worst = ([], None)
    for b in sorted(groups):
        frames = [grey(f) for _, f in sorted(groups[b])]
        # drop exact duplicates (the capture ran faster than the game presented)
        uniq = [frames[0]]
        for fr in frames[1:]:
            if fr != uniq[-1]:
                uniq.append(fr)
        shaking = 0
        for i in range(len(uniq) - 2):
            a, m_, c = uniq[i], uniq[i + 1], uniq[i + 2]
            cells = [(rx, ry) for ry in range(GRID) for rx in range(GRID)
                     if region_diff(a, m_, rx, ry) > DIFF and region_diff(m_, c, rx, ry) > DIFF
                     and region_diff(a, c, rx, ry) < DIFF / 3]
            if cells:
                shaking += 1
                if len(cells) > len(worst[0]):
                    worst = (cells, m_)
        print(f"burst {b}: {len(frames)} captures, {len(uniq)} distinct, {shaking} shaking")
        total += shaking
    print(f"SHAKE: {total} shaking frames")
    if worst[1] is not None:
        write_report(os.path.join(folder, "shake_report.png"), worst[1], worst[0])
        cw, ch = W // GRID, H // GRID
        print("worst frame regions (x0,y0 of %dx%d cells in the %dx%d frame): %s" % (
            cw, ch, W, H, " ".join(f"{rx * cw},{ry * ch}" for rx, ry in worst[0])))
    return 0


def write_report(path, frame, cells):
    """Grey frame with the shaking cells outlined in white, encoded by ffmpeg."""
    img = bytearray(frame)
    cw, ch = W // GRID, H // GRID
    for rx, ry in cells:
        for x in range(rx * cw, (rx + 1) * cw):
            img[ry * ch * W + x] = 255
            img[((ry + 1) * ch - 1) * W + x] = 255
        for y in range(ry * ch, (ry + 1) * ch):
            img[y * W + rx * cw] = 255
            img[y * W + (rx + 1) * cw - 1] = 255
    subprocess.run([FFMPEG, "-loglevel", "error", "-y", "-f", "rawvideo", "-pix_fmt", "gray", "-s", f"{W}x{H}",
                    "-i", "-", "-vf", "scale=640:480:flags=neighbor", path], input=bytes(img), check=True)


if __name__ == "__main__":
    sys.exit(main(sys.argv))
