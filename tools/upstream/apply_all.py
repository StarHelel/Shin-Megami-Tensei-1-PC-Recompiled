#!/usr/bin/env python3
"""Apply every patch of this folder to PSXRecomp, in order, always starting from its original files.

    python apply_all.py <psxrecomp dir> [file for the replaced changes]

Some patches edit lines that an earlier patch added, so running the list again over patched files stops at a moved anchor
("anchor not found"). That broke every second install and every update. Here the files go back to the pinned commit first.
A file that ends up as it was keeps its date, so an install that changes nothing compiles nothing again. If the result
differs from what was there, the old changes are saved as a diff in the second argument.
"""
import os
import pathlib
import subprocess
import sys

HERE = pathlib.Path(__file__).resolve().parent
PATCHES = """
patch_test_registration
patch_hd_texture_budget
patch_d3d12_present
patch_fmv_hd_4k
patch_d3d12_renderer
patch_d3d12_hd_textures
patch_d3d12_fmv_hd
patch_d3d12_scale
patch_msvc_abi
patch_hd_savestate_texupload
patch_uwp_desktop_apis
patch_uwp_file_anchors
patch_uwp_perf
""".split()


def git(root, *args):
    r = subprocess.run(["git", "-C", str(root), "-c", "core.quotepath=off", *args], capture_output=True)
    if r.returncode:
        raise SystemExit(f"apply_all: git {args[0]}: {r.stderr.decode('utf-8', 'replace').strip()}")
    return r.stdout


def apply_all(root, patches=None, saved=None):
    root = pathlib.Path(root)
    patches = [HERE / f"{p}.py" for p in PATCHES] if patches is None else patches
    # submodules: only their pinned commit matters here, no patch edits them
    names = git(root, "diff", "--name-only", "--ignore-submodules", "-z", "HEAD").decode("utf-8").split("\0")
    before, diff = {}, git(root, "diff", "--binary", "--ignore-submodules", "HEAD")
    for f in (root / n for n in names if n):
        if f.is_file():
            before[f] = (f.read_bytes(), f.stat())
    if names != [""]:
        git(root, "checkout", "-q", "HEAD", "--", ".")
    for p in patches:
        rc = subprocess.run([sys.executable, "-I", str(p), str(root)]).returncode
        if rc:
            print(f"apply_all: {p.name} failed", file=sys.stderr)
            return rc
    same = True
    for f, (data, st) in before.items():
        if f.is_file() and f.read_bytes() == data:
            os.utime(f, ns=(st.st_atime_ns, st.st_mtime_ns))
        else:
            same = False
    if saved and not same:
        saved = pathlib.Path(saved)
        saved.parent.mkdir(parents=True, exist_ok=True)
        saved.write_bytes(diff)
        print(f"apply_all: the previous changes to PSXRecomp were replaced (copy in {saved})")
    print(f"apply_all: {len(patches)} patches applied")
    return 0


if __name__ == "__main__":
    sys.stdout.reconfigure(line_buffering=True)
    sys.exit(apply_all(sys.argv[1], saved=sys.argv[2] if len(sys.argv) > 2 else None))
