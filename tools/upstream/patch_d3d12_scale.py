#!/usr/bin/env python3
"""[KONGO] T074: internal resolution above 4x on the native Direct3D 12 renderer.

main.cpp gives every renderer except OpenGL the software ceiling (SW_MAX_INTERNAL_SCALE = 4: the CPU mirror is
1 MiB*S^2), so "internal_resolution = 4k" (9x: 2160 / 240 lines) was clamped to 4x on D3D12 and the frame was
upscaled. D3D12 gets its own ceiling, D3D12_MAX_INTERNAL_SCALE = 16 (1024 * 16 = 16384, the D3D12 texture limit);
the backend steps down by itself if the GPU cannot allocate the targets.

  gpu_render.h  D3D12_MAX_INTERNAL_SCALE
  main.cpp      video_scale_ceiling() and the startup clamp use it for g_video_renderer == 3

Idempotent; stops if an anchor moved (Constitution art. VI).

    python patch_d3d12_scale.py <psxrecomp dir>
"""
import pathlib
import sys

EDITS = [
    ("runtime/include/gpu_render.h",
     "#define GL_MAX_INTERNAL_SCALE 32\n",
     "#define GL_MAX_INTERNAL_SCALE 32\n"
     "/* [KONGO] T074: the title's D3D12 backend (1024*16 = 16384, the D3D12 texture limit; it steps down itself if the\n"
     " * GPU cannot allocate its targets). */\n"
     "#define D3D12_MAX_INTERNAL_SCALE 16\n"),
    ("runtime/src/main.cpp",
     "static int video_scale_ceiling(void) {\n"
     "    return g_video_renderer == 1 ? GL_MAX_INTERNAL_SCALE : SW_MAX_INTERNAL_SCALE;\n",
     "static int video_scale_ceiling(void) {\n"
     "    if (g_video_renderer == 3) return D3D12_MAX_INTERNAL_SCALE;  /* [KONGO] T074 */\n"
     "    return g_video_renderer == 1 ? GL_MAX_INTERNAL_SCALE : SW_MAX_INTERNAL_SCALE;\n"),
    ("runtime/src/main.cpp",
     "        const int ceiling = (g_video_renderer == 1) ? GL_MAX_INTERNAL_SCALE\n"
     "                                                    : SW_MAX_INTERNAL_SCALE;\n",
     "        const int ceiling = (g_video_renderer == 1) ? GL_MAX_INTERNAL_SCALE\n"
     "                          : (g_video_renderer == 3) ? D3D12_MAX_INTERNAL_SCALE  /* [KONGO] T074 */\n"
     "                                                    : SW_MAX_INTERNAL_SCALE;\n"),
]


def main(argv):
    root = pathlib.Path(argv[1])
    text, changed = {}, set()
    for rel, old, new in EDITS:
        f = root / rel
        if f not in text:
            with f.open(encoding="utf-8", newline="") as fh:  # keep the file's own line endings
                text[f] = fh.read()
        s = text[f]
        if new.replace("\n", "\r\n") in s or new in s:
            continue
        crlf = "\r\n" in s
        o, n = (old.replace("\n", "\r\n"), new.replace("\n", "\r\n")) if crlf else (old, new)
        if s.count(o) != 1:
            print(f"patch_d3d12_scale: anchor not found in {rel} (PSXRecomp changed?)", file=sys.stderr)
            return 1
        text[f] = s.replace(o, n)
        changed.add(f)
    for f in changed:
        f.write_text(text[f], encoding="utf-8", newline="")
    print("patch_d3d12_scale: " + ("applied" if changed else "already applied"))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
