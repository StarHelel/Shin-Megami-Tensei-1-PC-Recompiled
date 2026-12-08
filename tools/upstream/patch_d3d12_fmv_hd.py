#!/usr/bin/env python3
"""[KONGO] T074: HD movie replacements (fmv_hd pack, T042) on the native Direct3D 12 renderer.

PSXRecomp matches the HD movie pictures only inside the OpenGL present (gl_renderer_present calls
gpu_fmv_hd_lookup with the guest timeline). The D3D12 backend presents 24-bit frames through
gr_d3d12_api->present_cpu, which has no timeline, so every movie showed the original 320x240 picture.

  gpu_render.h  GrD3D12Api gains present_fmv_hd(pixels, w, h, force_4_3, timeline): returns 1 when it presented
                the matching HD picture, 0 to fall back to present_cpu (no pack, unknown frame, not uploaded yet)
  main.cpp      the D3D12 24-bit present tries it first with the same timeline the GL present gets; a 15-bit
                present ends the movie tracking (gpu_fmv_hd_reset_tracking), as the GL present does

Idempotent; stops if an anchor moved (Constitution art. VI).

    python patch_d3d12_fmv_hd.py <psxrecomp dir>
"""
import pathlib
import sys

EDITS = [
    ("runtime/include/gpu_render.h",
     "struct SDL_Window;\ntypedef struct GrD3D12Api {\n",
     "struct SDL_Window;\nstruct FmvHdTimeline;  /* [KONGO] T074: gpu_fmv_hd.h */\ntypedef struct GrD3D12Api {\n"),
    ("runtime/include/gpu_render.h",
     "    void (*set_display_aspect)(int num, int den);\n} GrD3D12Api;\n",
     "    void (*set_display_aspect)(int num, int den);\n"
     "    /* [KONGO] T074: HD movie picture for a 24-bit frame (gpu_fmv_hd); 1 = presented, 0 = use present_cpu. */\n"
     "    int  (*present_fmv_hd)(const uint32_t *pixels, int src_w, int src_h, int force_4_3,\n"
     "                           const struct FmvHdTimeline *timeline);\n"
     "} GrD3D12Api;\n"),
    ("runtime/src/main.cpp",
     "#include \"gpu_render.h\"\n",
     "#include \"gpu_render.h\"\n"
     "#include \"gpu_fmv_hd.h\"  /* [KONGO] T074: D3D12 HD movies */\n"),
    ("runtime/src/main.cpp",
     "            if (di.depth24) {\n"
     "                depth24_stage_scanout(&di, sdl_pixel_buf, present_w);\n"
     "                gr_d3d12_api->present_cpu(sdl_pixel_buf, (int)present_w, (int)present_h,\n"
     "                                   0 /* nearest */, fmv_frame ? 1 : 0);\n"
     "            } else if (wide_present &&\n"
     "                       gr_d3d12_api->present_wide(",
     "            if (di.depth24) {\n"
     "                depth24_stage_scanout(&di, sdl_pixel_buf, present_w);\n"
     "                /* [KONGO] T074: the HD movie picture first, with the timeline the GL present gets */\n"
     "                const FmvHdTimeline fmv_tl = { psx_cycle_count, s_frame_count, s_fmv_timeline_epoch,\n"
     "                                               cdrom_get_stream_generation(), cdrom_get_stream_start_lba(),\n"
     "                                               cdrom_get_delivered_lba(), mdec_get_decode_count() };\n"
     "                if (!gr_d3d12_api->present_fmv_hd ||\n"
     "                    !gr_d3d12_api->present_fmv_hd(sdl_pixel_buf, (int)present_w, (int)present_h,\n"
     "                                                  fmv_frame ? 1 : 0, &fmv_tl))\n"
     "                    gr_d3d12_api->present_cpu(sdl_pixel_buf, (int)present_w, (int)present_h,\n"
     "                                       0 /* nearest */, fmv_frame ? 1 : 0);\n"
     "            } else if ((gpu_fmv_hd_reset_tracking(), 0)) {  /* [KONGO] T074: a 15-bit frame ends the movie */\n"
     "            } else if (wide_present &&\n"
     "                       gr_d3d12_api->present_wide("),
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
            print(f"patch_d3d12_fmv_hd: anchor not found in {rel} (PSXRecomp changed?)", file=sys.stderr)
            return 1
        text[f] = s.replace(o, n)
        changed.add(f)
    for f in changed:
        f.write_text(text[f], encoding="utf-8", newline="")
    print("patch_d3d12_fmv_hd: " + ("applied" if changed else "already applied"))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
