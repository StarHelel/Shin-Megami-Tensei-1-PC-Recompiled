#!/usr/bin/env python3
"""[KONGO] T050: give the OpenGL renderer's one window swap (gl_window_swap) an override, so Kongo can present the
finished frame through DirectX 12 (port/Kongo/src/kongo_d3d12.cpp: DLAA + DLSS Frame Generation via Streamline).
psx_present_override stays NULL unless KONGO_PRESENT=d3d12; when it returns 0 (D3D12 unavailable) the GL swap runs
as before. Also counts the game's display flips (GP1(05h) with a new address = a new game frame): the runtime
presents every VBlank, so frame generation needs this to tell a 30 FPS scene (every 2nd VBlank repeats the image)
from a 60 FPS one. Idempotent; stops if an anchor moved (Constitution art. VI).

    python patch_d3d12_present.py <psxrecomp dir>
"""
import pathlib
import sys

EDITS = [
    ("runtime/src/gpu_gl_renderer.c",
     "static void gl_window_swap(void) {\n    const Uint64 swap_t0 = SDL_GetPerformanceCounter();\n",
     "/* [KONGO] T050: set by the title (kongo_d3d12.cpp) to present through DirectX 12; returns 0 to fall back. */\n"
     "int (*psx_present_override)(void *sdl_window) = 0;\n\n"
     "static void gl_window_swap(void) {\n    const Uint64 swap_t0 = SDL_GetPerformanceCounter();\n"
     "    if (psx_present_override && psx_present_override(s_win)) {  /* [KONGO] T050 */\n"
     "        psx_video_telemetry_present(1);\n"
     "        return;\n"
     "    }\n"),
    ("runtime/src/gpu.c",
     "static void gp1_display_area_start(uint32_t val) {\n",
     "/* [KONGO] T050: display flips (new display address) = new game frames, for kongo_d3d12.cpp's frame generation */\n"
     "volatile uint32_t g_kongo_display_flips = 0;\n\n"
     "static void gp1_display_area_start(uint32_t val) {\n"
     "    {\n"
     "        static uint32_t last = 0xFFFFFFFFu;\n"
     "        if ((val & 0x7FFFFu) != last) { last = val & 0x7FFFFu; g_kongo_display_flips++; }\n"
     "    }\n"),
    # An HD movie (fmv_hd pack, T042) changes picture 30 times a second while the game itself flips at 15: count the
    # HD picture changes too, so frame generation does not skip the in-between movie frames as repeats.
    ("runtime/src/gpu_fmv_hd.c",
     "static uint64_t s_shown_serial = 0;\n",
     "static uint64_t s_shown_serial = 0;\n"
     "volatile uint32_t g_kongo_fmv_hd_changes = 0;  /* [KONGO] T050/T042: new HD movie pictures shown */\n"),
    ("runtime/src/gpu_fmv_hd.c",
     "                s_shown_movie = s->movie; s_shown_frame = s->frame; ++s_shown_serial;\n",
     "                s_shown_movie = s->movie; s_shown_frame = s->frame; ++s_shown_serial;\n"
     "                ++g_kongo_fmv_hd_changes;  /* [KONGO] */\n"),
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
            print(f"patch_d3d12_present: anchor not found in {rel} (PSXRecomp changed?)", file=sys.stderr)
            return 1
        text[f] = s.replace(o, n)
        changed.add(f)
    for f in changed:
        f.write_text(text[f], encoding="utf-8", newline="")
    print("patch_d3d12_present: " + ("applied" if changed else "already applied"))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
