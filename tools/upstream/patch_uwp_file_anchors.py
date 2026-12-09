"""[KONGO] T075 phase 4: two file anchors for the UWP (Xbox) build.

The runtime anchors every file on the executable's folder (exe_dir_from_argv). In a UWP app that folder is the
installed package: read only. With KONGO_UWP:
  * exe_dir_from_argv is the writable anchor, the app's LocalState (settings.toml, *.ini, disc.cfg/bios.cfg,
    memory cards, caches, overlay captures);
  * exe_read_dir_from_argv is the package (game.toml, disc, BIOS, assets), read only; mods/ stays writable (state.toml,
    .staging): the UWP host copies the package's mods/ to LocalState on the first launch;
  * a relative runtime path (game.toml, a [disc]/[bios] value, the bezel) is taken from LocalState when it exists
    there, else from the package (anchor_resolve).
Without KONGO_UWP both anchors are the exe folder and nothing changes.
The package/LocalState folders come from the UWP host (port/Kongo/uwp/sdl3_uwp: kongo_uwp_*_dir_w).
Idempotent. Usage: python patch_uwp_file_anchors.py <psxrecomp>
"""
import pathlib
import sys

HELPERS = '''/* [KONGO] T075: two anchors in a UWP app. exe_dir_from_argv is the writable one (LocalState: settings, sidecars,
 * memory cards, caches); the package folder is read only and holds the game's files (game.toml, disc, BIOS, assets,
 * mods). A relative path is taken from LocalState when it exists there, else from the package. Off UWP both are the
 * exe folder. */
static std::filesystem::path exe_read_dir_from_argv(const char* argv0) {
#ifdef KONGO_UWP
    (void)argv0;
    return std::filesystem::path(kongo_uwp_package_dir_w());
#else
    return exe_dir_from_argv(argv0);
#endif
}
static std::filesystem::path anchor_resolve(const std::filesystem::path& root, const std::filesystem::path& p) {
    const std::filesystem::path w = PSXRecompV4::host_resolve(root, p);
#ifdef KONGO_UWP
    std::error_code ec;
    if (!p.empty() && !std::filesystem::exists(w, ec)) {
        const std::filesystem::path r = PSXRecompV4::host_resolve(exe_read_dir_from_argv(nullptr), p);
        if (std::filesystem::exists(r, ec)) return r;
    }
#endif
    return w;
}

static void load_host_keymap(const char *argv0) {'''

EDITS = {
    # The HD texture session created <pack>/replacements and <pack>/dumps with the throwing create_directories, dump
    # or not: a read-only pack (the UWP package) failed the whole session ("HD textures: create_directories: access
    # denied") and the game ran without HD. dumps/ only when dumping; a folder that cannot be made is not an error.
    "runtime/src/gpu_hd_textures.cpp": [
        ("    bool replacements = false;\n    bool dump = false;\n",
         "    bool replacements = false;\n    bool has_replacements = false; /* [KONGO] T075: the pack holds any */\n"
         "    bool dump = false;\n"),
        ("            std::filesystem::create_directories(directory / \"replacements\");\n"
         "            std::filesystem::create_directories(directory / \"dumps\");\n",
         "            std::error_code mk_ec; /* [KONGO] T075: a read-only pack (UWP package) is fine */\n"
         "            std::filesystem::create_directories(directory / \"replacements\", mk_ec);\n"
         "            if (next->dump) std::filesystem::create_directories(directory / \"dumps\", mk_ec);\n"),
        # A pack with no replacements (the Xbox light package has no textures/ folder) still turned on "native
        # authority": the CPU redraws every primitive in software beside the GPU, for nothing. On the One X's Jaguar
        # CPU that ran the whole game (picture and sound) in slow motion. Native authority only with something to
        # replace (or dumping).
        ("        hd_backend_set_mode(next->replacements || next->dump);\n",
         "        { /* [KONGO] T075: an empty pack keeps the GPU path (native authority = software redraw on the CPU) */\n"
         "            DuckTexturePackInfo mode_info{};\n"
         "            duck_texture_pack_get_info(next->duck, &mode_info);\n"
         "            next->has_replacements = next->beetle || mode_info.replacement_count > 0;\n"
         "        }\n"
         "        hd_backend_set_mode((next->replacements && next->has_replacements) || next->dump);\n"),
        ("    hd_backend_set_mode(session->replacements || enabled);\n",
         "    hd_backend_set_mode((session->replacements && session->has_replacements) || enabled); /* [KONGO] T075 */\n"),
    ],
    # An AppContainer may not read the folders above its package: weakly_canonical(<exe>) throws "access denied" and
    # the regional launcher (which looks for a regional-launch.toml beside the exe) ended main() with 1. The
    # non-throwing overload, falling back to the normalized path, behaves the same wherever the folders are readable.
    "runtime/include/regional_launch.h": [
        ("    self=fs::weakly_canonical(fs::absolute(argv0));",
         "    {std::error_code ec;self=fs::weakly_canonical(fs::absolute(argv0),ec);"
         "if(ec)self=fs::absolute(argv0).lexically_normal();} /* [KONGO] T075 */"),
        ("    if(length>0 && length<32768)self=fs::weakly_canonical(fs::path(module));",
         "    if(length>0 && length<32768){std::error_code ec;const auto m=fs::weakly_canonical(fs::path(module),ec);"
         "self=ec?fs::path(module).lexically_normal():m;} /* [KONGO] T075 */"),
    ],
    # [runtime] memcard_dir ("saves": memory cards, replays) is relative to the project root, which for a packaged
    # game is the package: in a UWP app it is resolved against LocalState instead.
    "recompiler/src/config_loader.cpp": [
        ("namespace PSXRecompV4 {\n",
         "#ifdef KONGO_UWP /* [KONGO] T075: LocalState (port/Kongo/uwp/sdl3_uwp) */\n"
         "extern \"C\" const wchar_t* kongo_uwp_local_dir_w(void);\n"
         "#endif\n"
         "namespace PSXRecompV4 {\n"),
        ("        rt.memcard_dir = PSXRecompV4::host_resolve(root, rel);\n",
         "#ifdef KONGO_UWP /* [KONGO] T075: the package is read only */\n"
         "        rt.memcard_dir = PSXRecompV4::host_resolve(fs::path(kongo_uwp_local_dir_w()), rel);\n"
         "#else\n"
         "        rt.memcard_dir = PSXRecompV4::host_resolve(root, rel);\n"
         "#endif\n"),
    ],
    "runtime/src/main.cpp": [
        # the writable anchor
        ("static std::filesystem::path exe_dir_from_argv(const char* argv0) {\n"
         "    namespace fs = std::filesystem;\n",
         "#ifdef KONGO_UWP /* [KONGO] T075: UWP host folders (port/Kongo/uwp/sdl3_uwp) */\n"
         "extern \"C\" const wchar_t* kongo_uwp_local_dir_w(void);\n"
         "extern \"C\" const wchar_t* kongo_uwp_package_dir_w(void);\n"
         "#endif\n"
         "static std::filesystem::path exe_dir_from_argv(const char* argv0) {\n"
         "    namespace fs = std::filesystem;\n"
         "#ifdef KONGO_UWP /* [KONGO] T075: the package is read only; everything written goes to LocalState */\n"
         "    (void)argv0;\n"
         "    return fs::path(kongo_uwp_local_dir_w());\n"
         "#endif\n"),
        ("static void load_host_keymap(const char *argv0) {", HELPERS),
        # read-only files: the package
        ("    const fs::path candidate = exe_dir_from_argv(argv0) / (name + \".game.toml\");",
         "    const fs::path candidate = exe_read_dir_from_argv(argv0) / (name + \".game.toml\"); /* [KONGO] T075 */"),
        ("    if (fs::exists(direct, ec)) return PSXRecompV4::host_absolute(direct, ec);\n"
         "    fs::path found = find_upward(root, p);",
         "    if (fs::exists(direct, ec)) return PSXRecompV4::host_absolute(direct, ec);\n"
         "#ifdef KONGO_UWP /* [KONGO] T075: then the package */\n"
         "    {\n"
         "        const fs::path pk = exe_read_dir_from_argv(argv0) / p;\n"
         "        if (fs::exists(pk, ec)) return PSXRecompV4::host_absolute(pk, ec);\n"
         "    }\n"
         "#endif\n"
         "    fs::path found = find_upward(root, p);"),
        ("    return PSXRecompV4::host_resolve(exe_dir_from_argv(argv0), p);",
         "    return anchor_resolve(exe_dir_from_argv(argv0), p); /* [KONGO] T075 */"),
        ("    return normalize_disc_path_for_launch(PSXRecompV4::host_resolve(exe_dir, path));",
         "    return normalize_disc_path_for_launch(anchor_resolve(exe_dir, path)); /* [KONGO] T075 */"),
        ("    fs::path found = find_upward(exe_dir_from_argv(argv0), p);\n"
         "    if (!found.empty()) return found / p;\n",
         "    fs::path found = find_upward(exe_dir_from_argv(argv0), p);\n"
         "    if (!found.empty()) return found / p;\n"
         "#ifdef KONGO_UWP /* [KONGO] T075: the package's BIOS */\n"
         "    {\n"
         "        std::error_code uec;\n"
         "        const fs::path pk = exe_read_dir_from_argv(argv0) / p;\n"
         "        if (fs::exists(pk, uec)) return pk;\n"
         "    }\n"
         "#endif\n"),
        ("        \"bios\", \"\", \"system\", \"firmware\", \"psxrecomp/bios\", \"psxrecomp-v4/bios\",\n"
         "    };\n"
         "    const fs::path exe_dir = exe_dir_from_argv(argv0);",
         "        \"bios\", \"\", \"system\", \"firmware\", \"psxrecomp/bios\", \"psxrecomp-v4/bios\",\n"
         "    };\n"
         "    const fs::path exe_dir = exe_read_dir_from_argv(argv0); /* [KONGO] T075 */"),
        ("    g_ovl_assets = (dir / \"assets\").string();",
         "    g_ovl_assets = (exe_read_dir_from_argv(argv0) / \"assets\").string(); /* [KONGO] T075 */"),
        ("            (exe_dir_from_argv(argv[0]) / \"assets\" / \"theme_game.ini\").string().c_str());",
         "            (exe_read_dir_from_argv(argv[0]) / \"assets\" / \"theme_game.ini\").string().c_str()); /* [KONGO] T075 */"),
        ("        const std::filesystem::path tk_xd = exe_dir_from_argv(argv[0]);",
         "        const std::filesystem::path tk_xd = exe_read_dir_from_argv(argv[0]); /* [KONGO] T075 */"),
        ("            const std::filesystem::path bp = PSXRecompV4::host_resolve(\n"
         "                exe_dir_from_argv(argv[0]), std::filesystem::path(g_bezel_path));",
         "            const std::filesystem::path bp = anchor_resolve( /* [KONGO] T075 */\n"
         "                exe_dir_from_argv(argv[0]), std::filesystem::path(g_bezel_path));"),
    ],
}


def main() -> int:
    root = pathlib.Path(sys.argv[1])
    for rel, edits in EDITS.items():
        p = root / rel
        raw = p.read_bytes()
        crlf = b"\r\n" in raw
        s = raw.decode("utf-8").replace("\r\n", "\n")
        changed = False
        for old, new in edits:
            if new in s:
                continue
            if s.count(old) != 1:
                print(f"patch_uwp_file_anchors: anchor not found once in {rel}: {old[:70]!r}", file=sys.stderr)
                return 1
            s = s.replace(old, new)
            changed = True
        if changed:
            if crlf:
                s = s.replace("\n", "\r\n")
            p.write_bytes(s.encode("utf-8"))
            print(f"patched {rel}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
