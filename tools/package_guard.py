#!/usr/bin/env python3
"""Refuse to package a folder that holds anything derived from the game (Constitution art. I.5).

    python package_guard.py FOLDER      exit 0 = clean, 1 = derived files found (listed)
"""
import os
import sys

# derived folders and file kinds that never leave the user's PC
BAD_DIRS = {"disc", "generated", "cache", "textures", "save", "saves", "build-release", "build-recompiler", ".cache"}
BAD_EXT = {".bin", ".cue", ".iso", ".img", ".str", ".xdelta", ".mcd", ".mcr", ".tim", ".chd"}
BAD_NAMES = {"slps_031.70", "settings.toml"}
GENERATED_PREFIX = "slps_031.70_"  # recompiled game C


def scan(root):
    bad = []
    for d, dirs, files in os.walk(root):
        # tools/disc, tools/textures...: Kongo's own source folders share those names; files there are still checked
        in_tools = os.path.relpath(d, root).replace(os.sep, "/").split("/")[0].lower() == "tools"
        for x in list(dirs):
            if x.lower() in BAD_DIRS and not in_tools:
                bad.append(os.path.join(d, x) + os.sep)
                dirs.remove(x)
        for f in files:
            low = f.lower()
            if os.path.splitext(low)[1] in BAD_EXT or low in BAD_NAMES or low.startswith(GENERATED_PREFIX):
                bad.append(os.path.join(d, f))
    return bad


def main(argv):
    if len(argv) != 2:
        print(__doc__)
        return 2
    bad = scan(argv[1])
    for b in bad:
        print(f"package_guard: derived from the game, refusing: {b}")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
