#!/usr/bin/env python3
"""[KONGO] T074: a fourth renderer backend, native Direct3D 12 (renderer = "d3d12", value 3), for the UWP / Xbox One X
port (no OpenGL or Vulkan there). The backend itself lives in Kongo (port/Kongo/src/d3d12/kongo_d3d12_renderer.cpp, a
port of the Vulkan backend); PSXRecomp only gets the hook: gpu_render.h declares GR_BACKEND_D3D12 and a table of entry
points (gr_d3d12_api, NULL unless the title links a D3D12 backend), gpu_render.c selects it, main.cpp drives it
wherever it drives the Vulkan backend (window with no GL/SDL renderer, context init, present, blank, savestate
restage, aspect, present mode, shutdown, names), and the config loader accepts "d3d12" in [video] renderer and
settings.toml. Idempotent; stops if an anchor moved (Constitution art. VI).

    python patch_d3d12_renderer.py <psxrecomp dir>
"""
import pathlib
import sys

MAIN = "runtime/src/main.cpp"
D3D = "gr_d3d12_api"

EDITS = [
    # ---- gpu_render.h: backend id + hook table
    ("runtime/include/gpu_render.h",
     "    GR_BACKEND_VULKAN   = 2\n} GrBackend;\n",
     "    GR_BACKEND_VULKAN   = 2,\n"
     "    GR_BACKEND_D3D12    = 3   /* [KONGO] T074: supplied by the title through gr_d3d12_api */\n"
     "} GrBackend;\n"),
    ("runtime/include/gpu_render.h",
     "    void (*display_mode_changed)(void);\n} GpuRenderBackend;\n",
     "    void (*display_mode_changed)(void);\n} GpuRenderBackend;\n\n"
     "/* [KONGO] T074: native Direct3D 12 backend, linked in by the title (NULL when absent). main.cpp drives it\n"
     " * exactly where it drives the Vulkan backend (same meaning for every entry point). */\n"
     "struct SDL_Window;\n"
     "typedef struct GrD3D12Api {\n"
     "    const GpuRenderBackend *(*backend)(void);\n"
     "    int  (*init_context)(struct SDL_Window *win);\n"
     "    void (*shutdown)(void);\n"
     "    int  (*present_vram)(int disp_x, int disp_y, int w, int h, int linear, int force_4_3);\n"
     "    int  (*present_wide)(int disp_x, int disp_y, int disp_h, int linear);\n"
     "    void (*present_cpu)(const uint32_t *pixels, int src_w, int src_h, int linear, int force_4_3);\n"
     "    void (*present_blank)(void);\n"
     "    void (*sync_cpu)(void);\n"
     "    void (*restage_vram_after_savestate)(void);\n"
     "    void (*set_present_mode)(int mode);\n"
     "    void (*set_display_aspect)(int num, int den);\n"
     "} GrD3D12Api;\n"
     "extern const GrD3D12Api *gr_d3d12_api;\n"),
    # ---- gpu_render.c: hook storage + selection
    ("runtime/src/gpu_render.c",
     "static const GpuRenderBackend *g_b         = &SW_BACKEND;\n",
     "const GrD3D12Api *gr_d3d12_api = 0;   /* [KONGO] T074 */\n\n"
     "static const GpuRenderBackend *g_b         = &SW_BACKEND;\n"),
    ("runtime/src/gpu_render.c",
     "        fprintf(stdout, \"psxrecomp: renderer = vulkan requested but unavailable \"\n"
     "                        \"— falling back to software\\n\");\n    }\n",
     "        fprintf(stdout, \"psxrecomp: renderer = vulkan requested but unavailable \"\n"
     "                        \"— falling back to software\\n\");\n"
     "    } else if (backend == GR_BACKEND_D3D12) {   /* [KONGO] T074 */\n"
     "        if (gr_d3d12_api) {\n"
     "            g_b = gr_d3d12_api->backend();\n"
     "            g_effective = GR_BACKEND_D3D12;\n"
     "            fprintf(stdout, \"psxrecomp: renderer = d3d12 (%s)\\n\", g_b->name);\n"
     "            return;\n"
     "        }\n"
     "        fprintf(stdout, \"psxrecomp: renderer = d3d12 requested but unavailable \"\n"
     "                        \"— falling back to software\\n\");\n    }\n"),
    # ---- config loader: "d3d12" = 3
    ("recompiler/src/config_loader.cpp",
     "            else if (mode == \"vulkan\")  rt.video_renderer = 2;\n",
     "            else if (mode == \"vulkan\")  rt.video_renderer = 2;\n"
     "            else if (mode == \"d3d12\")   rt.video_renderer = 3;  /* [KONGO] T074 */\n"),
    ("recompiler/src/config_loader.cpp",
     "            else if (m == \"vulkan\") { s.renderer = 2; s.has_renderer = true; }\n",
     "            else if (m == \"vulkan\") { s.renderer = 2; s.has_renderer = true; }\n"
     "            else if (m == \"d3d12\") { s.renderer = 3; s.has_renderer = true; }  /* [KONGO] T074 */\n"),
    ("recompiler/src/config_loader.cpp",
     "          << (s.renderer == 2 ? \"vulkan\" : s.renderer == 1 ? \"opengl\" : \"software\")\n",
     "          << (s.renderer == 3 ? \"d3d12\" : s.renderer == 2 ? \"vulkan\" : s.renderer == 1 ? \"opengl\" : \"software\")\n"),
    # ---- debug server names
    ("runtime/src/debug_server.c",
     "                 backend == GR_BACKEND_VULKAN ? \"vulkan\" : \"software\",\n",
     "                 backend == GR_BACKEND_VULKAN ? \"vulkan\" :\n"
     "                 backend == GR_BACKEND_D3D12 ? \"d3d12\" : \"software\",\n"),
    ("runtime/src/debug_server.c",
     "                 : gr_backend() == GR_BACKEND_VULKAN ? \"vulkan\" : \"software\",\n",
     "                 : gr_backend() == GR_BACKEND_VULKAN ? \"vulkan\"\n"
     "                 : gr_backend() == GR_BACKEND_D3D12 ? \"d3d12\" : \"software\",\n"),
    # ---- main.cpp
    (MAIN,
     "static bool          g_vk_active = false;    /* Vulkan context live -> VK present path */\n",
     "static bool          g_vk_active = false;    /* Vulkan context live -> VK present path */\n"
     "static bool          g_d3d_active = false;   /* [KONGO] T074: D3D12 context live -> D3D12 present path */\n"),
    (MAIN,
     "    gl_renderer_restage_vram_after_savestate();\n"
     "    vk_renderer_restage_vram_after_savestate();\n"
     "    /* GL present-dirty early-out",
     "    gl_renderer_restage_vram_after_savestate();\n"
     "    vk_renderer_restage_vram_after_savestate();\n"
     f"    if ({D3D}) {D3D}->restage_vram_after_savestate();  /* [KONGO] T074 */\n"
     "    /* GL present-dirty early-out"),
    (MAIN,
     "    gl_renderer_restage_vram_after_savestate();\n"
     "    vk_renderer_restage_vram_after_savestate();\n"
     "    /* Dual-raster: restaged FBO",
     "    gl_renderer_restage_vram_after_savestate();\n"
     "    vk_renderer_restage_vram_after_savestate();\n"
     f"    if ({D3D}) {D3D}->restage_vram_after_savestate();  /* [KONGO] T074 */\n"
     "    /* Dual-raster: restaged FBO"),
    (MAIN,
     "    vk_renderer_set_display_aspect(g_video_aspect_num, g_video_aspect_den);\n"
     "    std::fprintf(stdout, \"psxrecomp: mod selected fixed display aspect",
     "    vk_renderer_set_display_aspect(g_video_aspect_num, g_video_aspect_den);\n"
     f"    if ({D3D}) {D3D}->set_display_aspect(g_video_aspect_num, g_video_aspect_den);  /* [KONGO] T074 */\n"
     "    std::fprintf(stdout, \"psxrecomp: mod selected fixed display aspect"),
    (MAIN,
     "    vk_renderer_set_display_aspect(num, den);\n",
     "    vk_renderer_set_display_aspect(num, den);\n"
     f"    if ({D3D}) {D3D}->set_display_aspect(num, den);  /* [KONGO] T074 */\n"),
    (MAIN,
     "    out->renderer = g_gl_active ? PSX_VIDEO_OPENGL : g_vk_active ? PSX_VIDEO_VULKAN\n",
     "    out->renderer = g_gl_active ? PSX_VIDEO_OPENGL : (g_vk_active || g_d3d_active) ? PSX_VIDEO_VULKAN\n"),
    (MAIN,
     "     * never complete — CLAUDE.md rule 15. */\n    if (g_vk_active) return 0;\n",
     "     * never complete — CLAUDE.md rule 15. */\n    if (g_vk_active || g_d3d_active) return 0;  /* [KONGO] T074 */\n"),
    (MAIN,
     "    if (g_vk_active) {\n        /* Vulkan CPU-auth present not wired yet — tear down to SW SDL. */\n",
     "    if (g_d3d_active) {   /* [KONGO] T074: like Vulkan, no CPU-auth present */\n"
     f"        {D3D}->sync_cpu();\n"
     f"        {D3D}->shutdown();\n"
     "        g_d3d_active = false;\n"
     "    }\n"
     "    if (g_vk_active) {\n        /* Vulkan CPU-auth present not wired yet — tear down to SW SDL. */\n"),
    (MAIN,
     "    if (g_vk_active)\n        vk_renderer_set_present_mode(interval);\n",
     "    if (g_vk_active)\n        vk_renderer_set_present_mode(interval);\n"
     f"    if (g_d3d_active)\n        {D3D}->set_present_mode(interval);  /* [KONGO] T074 */\n"),
    (MAIN,
     "    close_controller();\n    debug_server_shutdown();\n    if (g_vk_active) {\n"
     "        vk_renderer_shutdown();\n        g_vk_active = false;\n    }\n",
     "    close_controller();\n    debug_server_shutdown();\n    if (g_vk_active) {\n"
     "        vk_renderer_shutdown();\n        g_vk_active = false;\n    }\n"
     f"    if (g_d3d_active) {{ {D3D}->shutdown(); g_d3d_active = false; }}  /* [KONGO] T074 */\n"),
    (MAIN,
     "    close_controller();\n    if (g_vk_active) {\n        vk_renderer_shutdown();\n        g_vk_active = false;\n    }\n",
     "    close_controller();\n    if (g_vk_active) {\n        vk_renderer_shutdown();\n        g_vk_active = false;\n    }\n"
     f"    if (g_d3d_active) {{ {D3D}->shutdown(); g_d3d_active = false; }}  /* [KONGO] T074 */\n"),
    (MAIN,
     "        if (!gl_renderer_present_hold_last()) gl_renderer_present_blank();\n"
     "    } else if (g_vk_active) {\n        vk_renderer_present_blank();\n",
     "        if (!gl_renderer_present_hold_last()) gl_renderer_present_blank();\n"
     "    } else if (g_vk_active) {\n        vk_renderer_present_blank();\n"
     f"    }} else if (g_d3d_active) {{\n        {D3D}->present_blank();  /* [KONGO] T074 */\n"),
    (MAIN,
     "    lines += std::string(\"renderer=\") + (g_vk_active ? \"vulkan\" : g_gl_active ? \"opengl\" : \"software\") + \"\\n\";\n",
     "    lines += std::string(\"renderer=\") + (g_d3d_active ? \"d3d12\" : g_vk_active ? \"vulkan\" : g_gl_active ? \"opengl\" : \"software\") + \"\\n\";\n"),
    (MAIN,
     "                } else if (g_vk_active) {\n                    vk_renderer_present_blank();\n                } else {\n",
     "                } else if (g_vk_active) {\n                    vk_renderer_present_blank();\n"
     f"                }} else if (g_d3d_active) {{\n                    {D3D}->present_blank();  /* [KONGO] T074 */\n"
     "                } else {\n"),
    (MAIN,
     "        if (g_vk_active && !local_viewport_crop) {\n            if (di.depth24) {\n",
     "        if (g_d3d_active && !local_viewport_crop) {   /* [KONGO] T074: same flow as the Vulkan branch */\n"
     "            if (di.depth24) {\n"
     "                depth24_stage_scanout(&di, sdl_pixel_buf, present_w);\n"
     f"                {D3D}->present_cpu(sdl_pixel_buf, (int)present_w, (int)present_h,\n"
     "                                   0 /* nearest */, fmv_frame ? 1 : 0);\n"
     "            } else if (wide_present &&\n"
     f"                       {D3D}->present_wide((int)di.display_x, (int)di.display_y,\n"
     "                                           (int)h, g_video_aa ? 1 : 0)) {\n"
     "                /* presented wide */\n"
     "            } else {\n"
     f"                {D3D}->present_vram((int)di.display_x, (int)di.display_y,\n"
     "                                   (int)present_w, (int)h, g_video_aa ? 1 : 0,\n"
     "                                   (fmv_frame || nw_pin) ? 1 : 0);\n"
     "            }\n"
     "            netplay_note_present();\n"
     "            return ep;\n"
     "        }\n"
     "        if (g_vk_active && !local_viewport_crop) {\n            if (di.depth24) {\n"),
    (MAIN,
     "            else if (std::strcmp(r, \"vulkan\")   == 0) cli_renderer = 2;\n",
     "            else if (std::strcmp(r, \"vulkan\")   == 0) cli_renderer = 2;\n"
     "            else if (std::strcmp(r, \"d3d12\")    == 0) cli_renderer = 3;  /* [KONGO] T074 */\n"),
    (MAIN,
     "        gr_set_backend(backend_renderer == 2 ? GR_BACKEND_VULKAN :\n",
     "        gr_set_backend(backend_renderer == 3 ? GR_BACKEND_D3D12 :  /* [KONGO] T074 */\n"
     "                       backend_renderer == 2 ? GR_BACKEND_VULKAN :\n"),
    (MAIN,
     "                     backend_renderer == 2 ? \"vulkan\" :\n",
     "                     backend_renderer == 3 ? \"d3d12\" :\n"
     "                     backend_renderer == 2 ? \"vulkan\" :\n"),
    (MAIN,
     "        if (!g_vk_active) gr_set_backend(GR_BACKEND_SOFTWARE);\n"
     "        if (!netplay_cpu_auth_gpu())\n            g_video_scale = gr_scale();\n    }\n",
     "        if (!g_vk_active) gr_set_backend(GR_BACKEND_SOFTWARE);\n"
     "        if (!netplay_cpu_auth_gpu())\n            g_video_scale = gr_scale();\n    }\n"
     "    /* [KONGO] T074: Direct3D 12 backend on the plain SDL window; software on failure. */\n"
     f"    if (g_video_renderer == 3 && {D3D}) {{\n"
     f"        {D3D}->set_present_mode(present_effective_swap_interval());\n"
     f"        {D3D}->set_display_aspect(g_video_aspect_num, g_video_aspect_den);\n"
     f"        g_d3d_active = ({D3D}->init_context(sdl_window) != 0);\n"
     "        if (!g_d3d_active) gr_set_backend(GR_BACKEND_SOFTWARE);\n"
     "        if (!netplay_cpu_auth_gpu())\n            g_video_scale = gr_scale();\n    }\n"),
    (MAIN,
     "    latency_ring_set_backend(g_vk_active ? \"vulkan\" : g_gl_active ? \"opengl\" : \"software\");\n",
     "    latency_ring_set_backend(g_d3d_active ? \"d3d12\" : g_vk_active ? \"vulkan\" : g_gl_active ? \"opengl\" : \"software\");\n"),
]

# Every "no GPU backend owns the window" test must count the D3D12 one too (SDL renderer creation and friends).
REPLACE_ALL = [
    (MAIN, "!g_gl_active && !g_vk_active", "!g_gl_active && !g_vk_active && !g_d3d_active"),
]


def main(argv):
    root = pathlib.Path(argv[1])
    text, changed = {}, set()

    def load(rel):
        f = root / rel
        if f not in text:
            with f.open(encoding="utf-8", newline="") as fh:  # keep the file's own line endings
                text[f] = fh.read()
        return f

    for rel, old, new in EDITS:
        f = load(rel)
        s = text[f]
        if new.replace("\n", "\r\n") in s or new in s:
            continue
        crlf = "\r\n" in s
        o, n = (old.replace("\n", "\r\n"), new.replace("\n", "\r\n")) if crlf else (old, new)
        if s.count(o) != 1:
            print(f"patch_d3d12_renderer: anchor not found in {rel} (PSXRecomp changed?):\n{old}", file=sys.stderr)
            return 1
        text[f] = s.replace(o, n)
        changed.add(f)
    for rel, old, new in REPLACE_ALL:
        f = load(rel)
        s = text[f]
        if old not in s.replace(new, ""):
            continue
        text[f] = s.replace(new, old).replace(old, new)
        changed.add(f)
    for f in changed:
        f.write_text(text[f], encoding="utf-8", newline="")
    print("patch_d3d12_renderer: " + ("applied" if changed else "already applied"))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
