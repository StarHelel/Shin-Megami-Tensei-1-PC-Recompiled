#!/usr/bin/env python3
"""[KONGO] T041: PSXRecomp c6d850a keeps at most 64 MiB of decoded HD replacement images and 64 MiB of composed
draw images. Kongo's pack is 9x (4K: 2160 / 240 lines): one 256x256 texture page becomes 2304x2304 RGBA, 21 MiB,
so only three fit and a scene re-decodes PNGs every frame (native fallback = flicker). Raise both budgets to
1 GiB, which holds a full VRAM of 4-bit textures at 9x (~680 MiB). The GL texture cache (2 GiB) and the
8192-pixel side limit already cover 9x. config.yaml MaxReplacementCacheVRAMUsage can still lower it.
Idempotent; stops if an anchor moved (Constitution art. VI).

    python patch_hd_texture_budget.py <psxrecomp dir>
"""
import pathlib
import sys

EDITS = [
    ("runtime/src/duckstation_texture_pack.cpp",
     "constexpr size_t kDefaultBudget = 64u * 1024u * 1024u;",
     "constexpr size_t kDefaultBudget = 1024u * 1024u * 1024u;  /* [KONGO] T041: 64 MiB -> 1 GiB for 9x packs */"),
    ("runtime/src/gpu_hd_textures.cpp",
     "constexpr size_t kCompositionBudget = 64u * 1024u * 1024u;",
     "constexpr size_t kCompositionBudget = 1024u * 1024u * 1024u;  /* [KONGO] T041: 64 MiB -> 1 GiB for 9x packs */"),
]


def main(argv):
    root = pathlib.Path(argv[1])
    plan = []
    for rel, old, new in EDITS:
        f = root / rel
        with f.open(encoding="utf-8", newline="") as fh:  # keep the file's own line endings (CRLF)
            s = fh.read()
        if new in s:
            continue
        if s.count(old) != 1:
            print(f"patch_hd_texture_budget: anchor not found in {rel} (PSXRecomp changed?)", file=sys.stderr)
            return 1
        plan.append((f, s.replace(old, new)))
    for f, s in plan:
        f.write_text(s, encoding="utf-8", newline="")
    print("patch_hd_texture_budget: " + ("applied" if plan else "already applied"))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
