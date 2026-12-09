"""T075 phase 4: stage Kongo's UWP package folder (loose layout) from the UWP build and the PC runtime folder.

  python stage_uwp.py <repo root> <out dir>

Layout (the package is read only; the app writes to LocalState):
  Kongo.exe, AppxManifest.xml, Assets\\          from port/Kongo/build-uwp and port/Kongo/uwp/package
  game.toml, game_options.toml, assets\\, bios\\,
  mods\\ (copied to LocalState on first launch),
  music\\ (battle remix), fmv_hd\\, the FidelityFX DLLs  from port/Kongo/build-release (the PC runtime folder)
  disc\\smt1_en.cue/.bin                         from disc/
  textures\\SLPS-03170\\                          from textures/ (mods/state.toml's "pack" is repointed here by the
                                                 UWP host on every launch)
  vcruntime140*.dll, msvcp140.dll               the desktop CRT the signed FidelityFX DLLs import
  licenses\\                                    as PSXRecomp's release packager (also marks the package as the root)
Big files are hard links (same volume): staging costs no disk space. Not staged: DLSS/Streamline (no DLSS on Xbox),
overlay_toolchain (no runtime compilation in UWP), caches and logs.
Register on a PC in Developer Mode: Add-AppxPackage -Register <out dir>\\AppxManifest.xml
"""
import os
import pathlib
import shutil
import subprocess
import sys

root = pathlib.Path(sys.argv[1]).resolve()
out = pathlib.Path(sys.argv[2]).resolve()
kongo = root / "port" / "Kongo"
pc = kongo / "build-release"
sys32 = pathlib.Path(os.environ.get("SystemRoot", r"C:\Windows")) / "System32"


def place(src: pathlib.Path, dst: pathlib.Path) -> None:
    if not src.exists():
        sys.exit(f"stage_uwp: missing {src}")
    if src.is_dir():
        for f in src.rglob("*"):
            if f.is_file():
                place(f, dst / f.relative_to(src))
        return
    dst.parent.mkdir(parents=True, exist_ok=True)
    if dst.exists():
        if dst.stat().st_ino == src.stat().st_ino and dst.stat().st_size == src.stat().st_size:
            return
        dst.unlink()
    try:
        os.link(src, dst)
    except OSError:
        shutil.copy2(src, dst)  # another volume, or System32 files the user may not link


def main() -> int:
    out.mkdir(parents=True, exist_ok=True)
    place(kongo / "build-uwp" / "Kongo.exe", out / "Kongo.exe")
    shutil.copy2(kongo / "uwp" / "package" / "AppxManifest.xml", out / "AppxManifest.xml")
    place(kongo / "uwp" / "package" / "Assets", out / "Assets")
    # this build's environment defaults (the UWP layer reads it, then LocalState's kongo_env.txt)
    place(kongo / "uwp" / "package" / "kongo_env.txt", out / "kongo_env.txt")
    # input.ini / keybinds.ini: the PC's layout (A confirms, B goes back), copied to LocalState on the first launch
    for name in ["game.toml", "game_options.toml", "assets", "bios", "mods", "music", "fmv_hd", "input.ini", "keybinds.ini",
                 "amd_fidelityfx_loader_dx12.dll", "amd_fidelityfx_upscaler_dx12.dll",
                 "amd_fidelityfx_framegeneration_dx12.dll"]:
        place(pc / name, out / name)
    place(root / "disc" / "smt1_en.cue", out / "disc" / "smt1_en.cue")
    place(root / "disc" / "smt1_en.bin", out / "disc" / "smt1_en.bin")
    place(root / "textures" / "SLPS-03170", out / "textures" / "SLPS-03170")
    # the PC port's save (memory cards + savestates), copied (a snapshot, not a link to the live files): the UWP layer
    # puts it in LocalState\saves on the first launch where the card there holds no save (sdl_uwp_video.cpp)
    pc_saves = kongo / "saves"
    for card in ["card1.mcd", "card2.mcd"]:
        if (pc_saves / card).is_file():
            (out / "saves_seed").mkdir(parents=True, exist_ok=True)
            shutil.copy2(pc_saves / card, out / "saves_seed" / card)
    if (pc_saves / "openbios").is_dir():
        (out / "saves_seed" / "openbios").mkdir(parents=True, exist_ok=True)
        for pst in (pc_saves / "openbios").glob("*.pst"):
            shutil.copy2(pst, out / "saves_seed" / "openbios" / pst.name)
    # licenses/ as PSXRecomp's own release packager stages it (tools/package_game_release.sh). Besides the notices,
    # licenses/psxrecomp-LICENSE beside game.toml marks a packaged game as its own project root: without it the
    # config loader walks up the folders above the package, which an AppContainer may not read.
    fw = kongo / "psxrecomp"
    place(fw / "runtime" / "licenses", out / "licenses")
    place(fw / "THIRD_PARTY_ATTRIBUTION.md", out / "licenses" / "THIRD_PARTY_ATTRIBUTION.md")
    place(fw / "LICENSE", out / "licenses" / "psxrecomp-LICENSE")
    place(fw / "PERMISSIONS.md", out / "licenses" / "psxrecomp-PERMISSIONS.md")
    for dll in ["vcruntime140.dll", "vcruntime140_1.dll", "msvcp140.dll"]:
        dst = out / dll
        if not dst.exists():
            shutil.copy2(sys32 / dll, dst)
    # Registering a loose package gives its AppContainer read access only to the files present at that moment; a file
    # staged later (or re-linked) is "access denied" to the app. ALL APPLICATION PACKAGES (S-1-15-2-1) read+execute on
    # the whole folder covers every file, whenever it was staged.
    subprocess.run(["icacls", str(out), "/grant", "*S-1-15-2-1:(OI)(CI)(RX)", "/T", "/C", "/Q"],
                   check=True, stdout=subprocess.DEVNULL)
    files = [f for f in out.rglob("*") if f.is_file()]
    print(f"staged {out}: {len(files)} files, {sum(f.stat().st_size for f in files) / 2**30:.2f} GiB")
    return 0


if __name__ == "__main__":
    sys.exit(main())
