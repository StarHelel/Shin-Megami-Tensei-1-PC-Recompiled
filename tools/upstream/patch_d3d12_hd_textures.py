#!/usr/bin/env python3
"""[KONGO] T076: HD texture replacements on the native Direct3D 12 renderer (T074).

PSXRecomp's HD texture module (gpu_hd_textures.cpp) talks only to the OpenGL renderer: it switches GL into
"native authority" (the software rasterizer keeps the exact guest VRAM that texture hashing needs, GL draws the HD
presentation) and asks GL whether a replacement is already uploaded. This patch adds a small hook table so a title's
own backend gets the same calls:

  gpu_hd_textures.h    GpuHdTextureBackendHooks { set_mode, clear_cache, cached } + gpu_hd_textures_set_backend_hooks
  gpu_hd_textures.cpp  every gl_renderer_set_hd_texture_mode / gl_renderer_clear_hd_texture_cache call also reaches
                       the hooks; the "already uploaded" query goes to the hooks while the D3D12 backend is active
  gpu_render.c         the dump observer skips D3D12 like GL (the backend queries every textured draw itself)

Idempotent; stops if an anchor moved (Constitution art. VI).

    python patch_d3d12_hd_textures.py <psxrecomp dir>
"""
import pathlib
import sys

MARK = "[KONGO] T076"

HEADER = (
    "runtime/include/gpu_hd_textures.h",
    "void gpu_hd_textures_note_gl_cache(int eviction);\n",
    "void gpu_hd_textures_note_gl_cache(int eviction);\n"
    "/* [KONGO] T076: a title's own renderer (the Kongo D3D12 backend) gets the calls the GL renderer gets: native\n"
    " * authority on/off, cache clear, and the \"replacement already uploaded\" query (used while gr_backend() is\n"
    " * GR_BACKEND_D3D12). */\n"
    "typedef struct GpuHdTextureBackendHooks {\n"
    "    void (*set_mode)(int on);\n"
    "    void (*clear_cache)(void);\n"
    "    int  (*cached)(uint64_t key, uint64_t generation, uint32_t* width, uint32_t* height);\n"
    "} GpuHdTextureBackendHooks;\n"
    "void gpu_hd_textures_set_backend_hooks(const GpuHdTextureBackendHooks* hooks);\n",
)

CPP = "runtime/src/gpu_hd_textures.cpp"
CPP_ANCHOR = '#include "duckstation_texture_pack.h"\n'
CPP_BLOCK = (
    '#include "duckstation_texture_pack.h"\n'
    '#include "gpu_render.h"\n'
    "\n"
    "/* [KONGO] T076: the GL renderer's HD calls, also delivered to a title's own backend (gpu_hd_textures.h). */\n"
    "static const GpuHdTextureBackendHooks* s_backend_hooks = nullptr;\n"
    'extern "C" void gpu_hd_textures_set_backend_hooks(const GpuHdTextureBackendHooks* hooks) {\n'
    "    s_backend_hooks = hooks;\n"
    "}\n"
    "static void hd_backend_set_mode(int on) {\n"
    "    gl_renderer_set_hd_texture_mode(on);\n"
    "    if (s_backend_hooks && s_backend_hooks->set_mode) s_backend_hooks->set_mode(on);\n"
    "}\n"
    "static void hd_backend_clear_cache(void) {\n"
    "    gl_renderer_clear_hd_texture_cache();\n"
    "    if (s_backend_hooks && s_backend_hooks->clear_cache) s_backend_hooks->clear_cache();\n"
    "}\n"
    "static int hd_backend_cached(uint64_t key, uint64_t generation, uint32_t* width, uint32_t* height) {\n"
    "    if (gr_backend() == GR_BACKEND_D3D12)\n"
    "        return s_backend_hooks && s_backend_hooks->cached ? s_backend_hooks->cached(key, generation, width, height) : 0;\n"
    "    return gl_renderer_hd_texture_cached(key, generation, width, height);\n"
    "}\n"
)
CPP_RENAMES = [
    ("gl_renderer_set_hd_texture_mode(", "hd_backend_set_mode("),
    ("gl_renderer_clear_hd_texture_cache()", "hd_backend_clear_cache()"),
    ("gl_renderer_hd_texture_cached(", "hd_backend_cached("),
]

RENDER = "runtime/src/gpu_render.c"
RENDER_OLD = "    if (g_effective == GR_BACKEND_OPENGL || !gpu_hd_textures_dump_enabled()) return;\n"
RENDER_NEW = ("    if (g_effective == GR_BACKEND_OPENGL || g_effective == GR_BACKEND_D3D12 ||   /* [KONGO] T076 */\n"
              "        !gpu_hd_textures_dump_enabled()) return;\n")


def nl(s, crlf):
    return s.replace("\n", "\r\n") if crlf else s


def fail(msg):
    print(f"patch_d3d12_hd_textures: {msg} (PSXRecomp changed?)", file=sys.stderr)
    return 1


def main(argv):
    root = pathlib.Path(argv[1])
    changed = 0

    def read(rel):
        with (root / rel).open(encoding="utf-8", newline="") as fh:
            return fh.read()

    def write(rel, s):
        with (root / rel).open("w", encoding="utf-8", newline="") as fh:
            fh.write(s)

    # gpu_hd_textures.h
    rel, old, new = HEADER
    s = read(rel)
    if MARK not in s:
        crlf = "\r\n" in s
        if s.count(nl(old, crlf)) != 1:
            return fail(f"anchor not found in {rel}")
        write(rel, s.replace(nl(old, crlf), nl(new, crlf)))
        changed += 1

    # gpu_hd_textures.cpp: rename the GL calls first, then add the helpers (which call GL by its own name)
    s = read(CPP)
    if MARK not in s:
        crlf = "\r\n" in s
        for a, b in CPP_RENAMES:
            if a not in s:
                return fail(f"'{a}' not found in {CPP}")
            s = s.replace(a, b)
        if s.count(nl(CPP_ANCHOR, crlf)) != 1:
            return fail(f"anchor not found in {CPP}")
        s = s.replace(nl(CPP_ANCHOR, crlf), nl(CPP_BLOCK, crlf))
        write(CPP, s)
        changed += 1

    # gpu_render.c: dump observer
    s = read(RENDER)
    if MARK not in s:
        crlf = "\r\n" in s
        if s.count(nl(RENDER_OLD, crlf)) != 2:
            return fail(f"dump-observer anchor not found twice in {RENDER}")
        write(RENDER, s.replace(nl(RENDER_OLD, crlf), nl(RENDER_NEW, crlf)))
        changed += 1

    print("patch_d3d12_hd_textures: " + ("applied" if changed else "already applied"))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
