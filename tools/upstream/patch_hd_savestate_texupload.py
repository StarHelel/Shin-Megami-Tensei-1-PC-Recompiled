#!/usr/bin/env python3
"""[KONGO] T077: HD textures come back after loading a savestate (or rewinding) with a DuckStation "texupload" pack.

A texupload replacement is found through the upload that put the texture in VRAM: the runtime tracks every VRAM upload
and, at draw time, hashes the tracked upload under the texture page. A savestate load restores the whole VRAM at once,
so PSXRecomp resets that tracking (gpu_hd_textures_restage); it re-admits remembered upload rectangles only for Beetle
packs. With Kongo's pack (2452 texupload replacements) every texture already in VRAM stayed native after a load until
the game uploaded it again (on some screens, never).

This patch remembers, per pack, the VRAM rectangles of uploads whose source hash keys a replacement
(<pack>/kongo_hd_upload_rects.bin, kept across sessions so savestates made before the fix work too) and, on restage,
tracks each remembered rectangle again when the RESTORED words there still hash to a replacement key -- the same words
at the same place as a real upload, so no identity is invented (the Beetle path's rule).

  duckstation_texture_pack.h/.cpp  has_upload_hash, last_upload, restore_upload (never coalesced)
  gpu_hd_textures.cpp              learn on track_upload, persist, restore on restage

Idempotent; stops if an anchor moved (Constitution art. VI).

    python patch_hd_savestate_texupload.py <psxrecomp dir>
"""
import pathlib
import sys

MARK = "[KONGO] T077"

EDITS = [
    ("runtime/include/duckstation_texture_pack.h",
     "void duck_texture_pack_reset_tracking(DuckTexturePack* pack);\n",
     "void duck_texture_pack_reset_tracking(DuckTexturePack* pack);\n"
     "/* [KONGO] T077: savestate restage for texupload packs. has_upload_hash: an upload replacement is keyed by this\n"
     " * source hash. last_upload: the newest tracked upload (after coalescing) and its source hash. restore_upload:\n"
     " * track a rectangle of restored VRAM as one upload, never coalesced with the previous one. */\n"
     "int duck_texture_pack_has_upload_hash(const DuckTexturePack* pack, uint64_t hash);\n"
     "int duck_texture_pack_last_upload(const DuckTexturePack* pack, uint16_t rect[4], uint64_t* hash);\n"
     "int duck_texture_pack_restore_upload(DuckTexturePack* pack, uint16_t x, uint16_t y,\n"
     "                                     uint16_t width_words, uint16_t height,\n"
     "                                     const uint16_t* vram, size_t count);\n"),
    ("runtime/src/duckstation_texture_pack.cpp",
     "int duck_texture_pack_begin_copy(DuckTexturePack* p, uint16_t sx, uint16_t sy, uint16_t dx, uint16_t dy,\n",
     "/* [KONGO] T077 (duckstation_texture_pack.h) */\n"
     "int duck_texture_pack_has_upload_hash(const DuckTexturePack* p, uint64_t hash) {\n"
     "    if (!p) return 0;\n"
     "    for (const auto& by_hash : p->uploads_by_hash) if (by_hash.count(hash)) return 1;\n"
     "    return 0;\n"
     "}\n"
     "int duck_texture_pack_last_upload(const DuckTexturePack* p, uint16_t rect[4], uint64_t* hash) {\n"
     "    if (!p || !rect || p->uploads.empty()) return 0;\n"
     "    const Upload& upload = p->uploads.back();\n"
     "    if (!upload.source || upload.splits) return 0;\n"
     "    const Rect r = upload.source->rect;\n"
     "    rect[0] = uint16_t(r.x); rect[1] = uint16_t(r.y); rect[2] = uint16_t(r.w); rect[3] = uint16_t(r.h);\n"
     "    if (hash) *hash = upload.source->hash;\n"
     "    return 1;\n"
     "}\n"
     "int duck_texture_pack_restore_upload(DuckTexturePack* p, uint16_t x, uint16_t y, uint16_t w, uint16_t h,\n"
     "                                     const uint16_t* vram, size_t count) {\n"
     "    if (!p) return 0;\n"
     "    duck_texture_pack_invalidate(p, x, y, w, h);\n"
     "    if (!vram || count < kWords || !valid_rect({x,y,w,h})) return 0;\n"
     "    try {\n"
     "        const Rect written{x,y,w,h};\n"
     "        auto captured = capture_source(*p,written,vram,DUCK_TEXTURE_UPLOAD);\n"
     "        if (!captured) return 0;\n"
     "        p->uploads.push_back({captured,written,0});\n"
     "        p->match_cache.clear(); return 1;\n"
     "    } catch (...) { return 0; }\n"
     "}\n"
     "int duck_texture_pack_begin_copy(DuckTexturePack* p, uint16_t sx, uint16_t sy, uint16_t dx, uint16_t dy,\n"),
    ("runtime/src/gpu_hd_textures.cpp",
     "    std::vector<std::array<uint16_t, 4>> learned;\n",
     "    std::vector<std::array<uint16_t, 4>> learned;\n"
     "    /* [KONGO] T077: the same for texupload packs, persisted next to the pack (kongo_hd_upload_rects.bin). */\n"
     "    std::vector<std::array<uint16_t, 4>> duck_learned;\n"),
    ("runtime/src/gpu_hd_textures.cpp",
     "uint64_t composition_serial = 0;\n",
     "uint64_t composition_serial = 0;\n"
     "\n"
     "/* [KONGO] T077: texupload rectangles remembered across sessions (oldest dropped first). */\n"
     "constexpr size_t kDuckLearnedMax = 4096;\n"
     "constexpr uint32_t kDuckLearnedMagic = 0x31554C4Bu; /* \"KLU1\" */\n"
     "std::filesystem::path duck_learned_path(const Session& s) {\n"
     "    return std::filesystem::u8path(s.root) / \"kongo_hd_upload_rects.bin\";\n"
     "}\n"
     "void duck_learned_load(Session& s) {\n"
     "    s.duck_learned.clear();\n"
     "    std::error_code ec;\n"
     "    const auto path = duck_learned_path(s);\n"
     "    if (!std::filesystem::is_regular_file(path, ec)) return;\n"
     "    std::FILE* f = _wfopen(path.c_str(), L\"rb\");\n"
     "    if (!f) return;\n"
     "    uint32_t head[2] = {0, 0};\n"
     "    if (std::fread(head, sizeof head, 1, f) == 1 && head[0] == kDuckLearnedMagic && head[1] <= kDuckLearnedMax) {\n"
     "        s.duck_learned.resize(head[1]);\n"
     "        if (head[1] && std::fread(s.duck_learned.data(), sizeof(s.duck_learned[0]), head[1], f) != head[1])\n"
     "            s.duck_learned.clear();\n"
     "    }\n"
     "    std::fclose(f);\n"
     "    s.duck_learned.erase(std::remove_if(s.duck_learned.begin(), s.duck_learned.end(), [](const std::array<uint16_t, 4>& r) {\n"
     "        return !r[2] || !r[3] || r[0] + r[2] > 1024 || r[1] + r[3] > 512; }), s.duck_learned.end());\n"
     "}\n"
     "void duck_learned_store(const Session& s) {\n"
     "    std::FILE* f = _wfopen(duck_learned_path(s).c_str(), L\"wb\");\n"
     "    if (!f) return;   /* read-only pack folder: the learning still holds for this session */\n"
     "    const uint32_t head[2] = {kDuckLearnedMagic, uint32_t(s.duck_learned.size())};\n"
     "    std::fwrite(head, sizeof head, 1, f);\n"
     "    if (!s.duck_learned.empty())\n"
     "        std::fwrite(s.duck_learned.data(), sizeof(s.duck_learned[0]), s.duck_learned.size(), f);\n"
     "    std::fclose(f);\n"
     "}\n"
     "void duck_learn(Session& s) {\n"
     "    std::array<uint16_t, 4> rect{};\n"
     "    uint64_t hash = 0;\n"
     "    if (!s.duck || !duck_texture_pack_last_upload(s.duck, rect.data(), &hash) ||\n"
     "        !duck_texture_pack_has_upload_hash(s.duck, hash)) return;\n"
     "    if (std::find(s.duck_learned.begin(), s.duck_learned.end(), rect) != s.duck_learned.end()) return;\n"
     "    s.duck_learned.push_back(rect);\n"
     "    if (s.duck_learned.size() > kDuckLearnedMax)\n"
     "        s.duck_learned.erase(s.duck_learned.begin(), s.duck_learned.end() - kDuckLearnedMax);\n"
     "    duck_learned_store(s);\n"
     "}\n"),
    ("runtime/src/gpu_hd_textures.cpp",
     "        next->root = root; next->replacements = replacements != 0; next->dump = dump != 0;\n",
     "        next->root = root; next->replacements = replacements != 0; next->dump = dump != 0;\n"
     "        duck_learned_load(*next);   /* [KONGO] T077 */\n"),
    ("runtime/src/gpu_hd_textures.cpp",
     "    duck_texture_pack_track_upload(session->duck, x & 1023, y & 511, width, height,\n"
     "                                   native_vram, kVramWords);\n",
     "    duck_texture_pack_track_upload(session->duck, x & 1023, y & 511, width, height,\n"
     "                                   native_vram, kVramWords);\n"
     "    duck_learn(*session);   /* [KONGO] T077 */\n"),
    ("runtime/src/gpu_hd_textures.cpp",
     "extern \"C\" void gpu_hd_textures_restage(void) {\n"
     "    gpu_hd_textures_reset_tracking();\n",
     "extern \"C\" void gpu_hd_textures_restage(void) {\n"
     "    gpu_hd_textures_reset_tracking();\n"
     "    /* [KONGO] T077: texupload packs -- remembered upload rectangles whose restored words still hash to a\n"
     "     * replacement key are tracked again (oldest first, so a later upload over the same place wins). */\n"
     "    if (session && session->duck && native_vram && !session->duck_learned.empty()) {\n"
     "        size_t restored = 0;\n"
     "        for (const auto& r : session->duck_learned) {\n"
     "            const uint64_t hash = duck_texture_hash_rect(native_vram, kVramWords, r[0], r[1], r[2], r[3]);\n"
     "            if (duck_texture_pack_has_upload_hash(session->duck, hash) &&\n"
     "                duck_texture_pack_restore_upload(session->duck, r[0], r[1], r[2], r[3], native_vram, kVramWords))\n"
     "                ++restored;\n"
     "        }\n"
     "        std::fprintf(stdout, \"psxrecomp: HD textures: %zu of %zu remembered uploads restored after a VRAM restage\\n\",\n"
     "                     restored, session->duck_learned.size());\n"
     "    }\n"),
]


def main(argv):
    root = pathlib.Path(argv[1])
    text, changed = {}, set()
    for rel, old, new in EDITS:
        f = root / rel
        if f not in text:
            with f.open(encoding="utf-8", newline="") as fh:
                text[f] = fh.read()
        s = text[f]
        crlf = "\r\n" in s
        o, n = (old.replace("\n", "\r\n"), new.replace("\n", "\r\n")) if crlf else (old, new)
        if n in s:
            continue
        if s.count(o) != 1:
            print(f"patch_hd_savestate_texupload: anchor not found in {rel} (PSXRecomp changed?):\n{old}",
                  file=sys.stderr)
            return 1
        text[f] = s.replace(o, n)
        changed.add(f)
    for f in changed:
        with f.open("w", encoding="utf-8", newline="") as fh:
            fh.write(text[f])
    print("patch_hd_savestate_texupload: " + ("applied" if changed else "already applied"))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
