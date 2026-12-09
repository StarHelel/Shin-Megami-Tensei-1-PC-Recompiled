"""[KONGO] T075: performance edits for the UWP (Xbox One X) build of PSXRecomp, all under KONGO_UWP.

A sampling profile taken on the One X (port/Kongo/uwp/sdl3_uwp/sdl_uwp_profile.cpp, 2026-12-09) showed ~10% of the
emulation thread in debug-only hooks run on every guest memory write: the debug server's live-write history
(first-divergence fingerprint, frame recorder, card trace), the parity trace and the card-byte capture. They feed
developer tools that a console build never uses. The hooks the game needs (self-modifying-code and overlay watches,
dirty RAM, PGXP) are untouched.

A second profile (0.1.5.0, the intro window) found the static-code check comparing bytes on nearly every dispatch
because its "modified" marks are per 4 KB page: see LINE_DOC below. Under KONGO_UWP they are also kept per 64-byte line.

    python tools/upstream/patch_uwp_perf.py <psxrecomp root>

Idempotent: an edit already present is skipped.
"""
import sys
from pathlib import Path

MARK = "[KONGO] T075 uwp perf"

EDITS = {
    "runtime/src/memory.c": [
        ("/* Card-byte destination capture (Phase 3 audit). Always-on. */\n"
         "extern int card_data_writes_check(uint32_t phys, uint32_t value, uint8_t width);\n",
         "/* Card-byte destination capture (Phase 3 audit). Always-on. */\n"
         "extern int card_data_writes_check(uint32_t phys, uint32_t value, uint8_t width);\n"
         "#ifdef KONGO_UWP /* " + MARK + ": debug-only write hooks out (~10% of the One X's emulation thread) */\n"
         "#define debug_server_trace_write_check(phys, old_val, new_val, width) ((void)0)\n"
         "#define parity_trace_note_write(addr, width, writer_pc) ((void)0)\n"
         "#define card_data_writes_check(phys, value, width) (0)\n"
         "#endif\n"),
        # "modified text" per 64-byte line (see LINE_DOC)
        ("static uint32_t text_modified_bitmap[DIRTY_RAM_BITMAP_WORDS];\n",
         "static uint32_t text_modified_bitmap[DIRTY_RAM_BITMAP_WORDS];\n"
         "#ifdef KONGO_UWP /* " + MARK + ": the same bits per 64-byte line, for the range check only */\n"
         "#define KONGO_TML_WORDS (DIRTY_RAM_BITMAP_WORDS << (DIRTY_RAM_PAGE_SHIFT - 6))\n"
         "static uint32_t s_kongo_text_mod_lines[KONGO_TML_WORDS];\n"
         "static inline void kongo_tml_set(uint32_t phys) {\n"
         "    const uint32_t l = phys >> 6;\n"
         "    if ((l >> 5) < KONGO_TML_WORDS) s_kongo_text_mod_lines[l >> 5] |= 1u << (l & 31u);\n"
         "}\n"
         "static inline int kongo_tml_any(uint32_t phys, uint32_t len) {\n"
         "    for (uint32_t l = phys >> 6; l <= (phys + len - 1u) >> 6; ++l)\n"
         "        if ((l >> 5) >= KONGO_TML_WORDS || (s_kongo_text_mod_lines[l >> 5] >> (l & 31u)) & 1u) return 1;\n"
         "    return 0;\n"
         "}\n"
         "/* [phys, phys+len) was just compared equal to the reference image: every whole line of the text window it\n"
         " * touches whose 64 bytes now equal the reference loses its mark (the edge lines are compared here, once). The\n"
         " * marks are sticky, so the boot's RAM clear (zero over the code, then the EXE load) had left every line marked. */\n"
         "static void kongo_tml_clear_verified(uint32_t phys, uint32_t len) {\n"
         "    for (uint32_t l = phys >> 6; l <= (phys + len - 1u) >> 6; ++l) {\n"
         "        const uint32_t a = l << 6, e = a + 64u;\n"
         "        if ((l >> 5) >= KONGO_TML_WORDS || !((s_kongo_text_mod_lines[l >> 5] >> (l & 31u)) & 1u)) continue;\n"
         "        if (a < g_psx_text_write_lo || e > g_psx_text_write_hi || e > RAM_SIZE) continue;\n"
         "        if ((a < phys || e > phys + len) &&\n"
         "            memcmp(ram + a, text_ref_image + (a - g_psx_text_write_lo), 64u) != 0) continue;\n"
         "        s_kongo_text_mod_lines[l >> 5] &= ~(1u << (l & 31u));\n"
         "    }\n"
         "}\n"
         "#endif\n"),
        ("             * may still match its clipped ranges. */\n"
         "            g_text_native_blocked++;\n"
         "            return 0;\n"
         "        }\n",
         "             * may still match its clipped ranges. */\n"
         "            g_text_native_blocked++;\n"
         "            return 0;\n"
         "        }\n"
         "#ifdef KONGO_UWP /* " + MARK + " */\n"
         "        kongo_tml_clear_verified(phys, len);\n"
         "#endif\n"),
        ("        uint32_t page = phys >> DIRTY_RAM_PAGE_SHIFT;\n"
         "        text_modified_bitmap[page >> 5] |= (1u << (page & 31u));\n",
         "        uint32_t page = phys >> DIRTY_RAM_PAGE_SHIFT;\n"
         "        text_modified_bitmap[page >> 5] |= (1u << (page & 31u));\n"
         "#ifdef KONGO_UWP /* " + MARK + " */\n"
         "        kongo_tml_set(phys);\n"
         "        kongo_tml_set(phys + (uint32_t)size - 1u);\n"
         "#endif\n"),
        ("    memset(text_modified_bitmap, 0, sizeof(text_modified_bitmap));\n",
         "    memset(text_modified_bitmap, 0, sizeof(text_modified_bitmap));\n"
         "#ifdef KONGO_UWP /* " + MARK + " */\n"
         "    memset(s_kongo_text_mod_lines, 0, sizeof(s_kongo_text_mod_lines));\n"
         "#endif\n", "all"),
        ("            if (memcmp(ram + lo, text_ref_image + (lo - g_psx_text_write_lo), hi - lo) != 0)\n"
         "                text_modified_bitmap[p >> 5] |= (1u << (p & 31u));\n",
         "            if (memcmp(ram + lo, text_ref_image + (lo - g_psx_text_write_lo), hi - lo) != 0) {\n"
         "                text_modified_bitmap[p >> 5] |= (1u << (p & 31u));\n"
         "#ifdef KONGO_UWP /* " + MARK + ": which lines of the page differ */\n"
         "                for (uint32_t a = lo; a < hi;) {\n"
         "                    uint32_t e = (a | 63u) + 1u;\n"
         "                    if (e > hi) e = hi;\n"
         "                    if (memcmp(ram + a, text_ref_image + (a - g_psx_text_write_lo), e - a) != 0) kongo_tml_set(a);\n"
         "                    a = e;\n"
         "                }\n"
         "#endif\n"
         "            }\n"),
        ("            int clean = 1;\n"
         "            for (p = p0; p <= p1; p++) {\n"
         "                if ((text_modified_bitmap[p >> 5] & (1u << (p & 31u))) ||\n"
         "                    dirty_ram_is_dirty(p << DIRTY_RAM_PAGE_SHIFT)) {\n"
         "                    clean = 0;\n"
         "                    break;\n"
         "                }\n"
         "            }\n",
         "            int clean = 1;\n"
         "#ifdef KONGO_UWP /* " + MARK + ": modified per 64-byte line of the range, dirty per page as before */\n"
         "            if (kongo_tml_any(phys, len)) clean = 0;\n"
         "            for (p = p0; clean && p <= p1; p++)\n"
         "                if (dirty_ram_is_dirty(p << DIRTY_RAM_PAGE_SHIFT)) clean = 0;\n"
         "#else\n"
         "            for (p = p0; p <= p1; p++) {\n"
         "                if ((text_modified_bitmap[p >> 5] & (1u << (p & 31u))) ||\n"
         "                    dirty_ram_is_dirty(p << DIRTY_RAM_PAGE_SHIFT)) {\n"
         "                    clean = 0;\n"
         "                    break;\n"
         "                }\n"
         "            }\n"
         "#endif\n"),
    ],
}

# LINE_DOC: the One X's intro (a movie the game plays itself) ran at ~29 FPS with the emulation thread at 100%. Before
# running a compiled function the runtime proves its code still equals the original image: a range on a page that is
# neither "modified" (a guest store changed a byte from the original) nor dirty (DMA) is trusted, otherwise its bytes
# are memcmp'd. The game keeps variables in the same 4 KB pages as its code, so every text page was "modified" and the
# movie loop compared ~2.5 million ranges a second (~700 MB/s; measured 2026-12-09 on the PC, same game logic). The
# code bytes never differed. Under KONGO_UWP "modified" is also kept per 64-byte line (set by the same two places: the
# store guard and the restore resync; cleared with the page bits) and the range check reads the lines the range covers:
# a store beside the code no longer forces the compare, one into the code still does. Dirty pages still always compare.
# The marks are sticky and the boot's RAM clear marks every line, so a range that compares equal clears the marks of
# the whole lines it covers that now equal the reference (kongo_tml_clear_verified): from then on it is trusted until a
# store changes one of its bytes.


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    root = Path(sys.argv[1])
    for rel, edits in EDITS.items():
        p = root / rel
        raw = p.read_bytes()
        crlf = b"\r\n" in raw   # keep the file's own line endings
        s = raw.decode("utf-8").replace("\r\n", "\n")
        changed = False
        for edit in edits:
            old, new = edit[0], edit[1]
            every = len(edit) > 2 and edit[2] == "all"   # every occurrence (at least one)
            if new in s:
                continue
            if s.count(old) != 1 and not (every and s.count(old) > 1):
                sys.exit("%s: anchor not found once: %r" % (rel, old[:60]))
            s = s.replace(old, new)
            changed = True
        if changed:
            if crlf:
                s = s.replace("\n", "\r\n")
            p.write_bytes(s.encode("utf-8"))
            print("patched", rel)


if __name__ == "__main__":
    main()
