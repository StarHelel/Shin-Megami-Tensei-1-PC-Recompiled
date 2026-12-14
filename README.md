# Kongo — Shin Megami Tensei (PS1) native on PC

*Leia em português: [README.pt-BR.md](README.pt-BR.md)*

A PC port of the PlayStation *Shin Megami Tensei* (Japan, SLPS-03170) by **static recompilation**: the game's MIPS code
is turned into C and compiled as a native Windows program on top of [PSXRecomp](https://github.com/RetroPortingToolKit/psxrecomp).
The text is switched to **English** automatically during installation (fan translation v1.1 by Tom, Fothsid and FlashPV).

A **free** fan project, not affiliated with Atlus, SEGA or Sony. **No game files are included**: you use your own
disc. The game is recompiled **on your PC** during installation.

## Credits

- *Shin Megami Tensei* © ATLUS. The cover art used for the launcher icon (`tools/launcher/cover.jpg`,
  `smt1_icon.png`, `smt1.ico`) belongs to **Atlus**; it is here only to identify the game, for non-commercial use.
- English translation (v1.1): Tom, Fothsid and FlashPV.
- Battle music remix (regular battles): **Tonica ★GF★** —
  ["Shin Megami Tensei I - Battle Theme [Remix]"](https://youtu.be/rZcbfJxa5Us). The launcher (Audio tab → Battle
  music) can switch back to the original music.
- Base: [PSXRecomp](https://github.com/RetroPortingToolKit/psxrecomp) (PolyForm Noncommercial).
- AMD FSR 3.1 (FidelityFX SDK) and NVIDIA DLSS (Streamline): downloaded from the official sources during installation.
- AI upscaling of demons and characters: the ESRGAN models [4x-Rebout](https://openmodeldb.info/models/4x-Rebout)
  by LyonHrt (CC BY-NC-SA 4.0) and [4x-SGI](https://openmodeldb.info/models/4x-SGI) (GPL-3.0), downloaded from their
  authors' links during installation; the rest of the textures use [Real-ESRGAN](https://github.com/xinntao/Real-ESRGAN).

## Requirements

- Windows 10 or 11, 64-bit.
- A graphics card with **DirectX 12** and **Vulkan** (any recent NVIDIA, AMD or Intel card with an up-to-date
  driver). Vulkan is only used during installation, by the AI texture upscaler.
- About **20 GB free** on the drive holding this folder (about **4 GB** without the 4K textures), and an internet
  connection during installation.
- The `.cue`/`.bin` of **your own** Japanese disc (SLPS-03170) and the `ShinMegamiTenseiPS1_English_v1.1.xdelta` patch.

Python 3.11+, Git, PSXRecomp, the toolchain (clang, CMake, Ninja), the AI upscaler, FFmpeg, AMD FSR and, on NVIDIA RTX
cards, DLSS: **the installer checks for and downloads** whatever is missing. Before starting, the launcher's
**Install** tab shows what the PC already has and what is missing. If it reports missing DirectX 12, Vulkan or disk
space, fix that first (update the graphics driver / free some space).

## How to install

1. Download `SMT1_pc.zip` from [Releases](https://github.com/StarHelel/Shin-Megami-Tensei-1-PC-Recompiled/releases)
   and extract it to a folder with a **short path and no accented characters** (e.g. `C:\Games\SMT1_pc`).
2. Put the `.cue`/`.bin` and the `.xdelta` patch in the same folder (or the patch in a `translation` folder next to
   the disc).
3. Open **`SMT1.exe`** → **Install** tab → **Choose...** → select the `.cue` or `.bin`.
4. Click **Install**. The installer checks the disc (SHA-1) before downloading anything, applies the translation to a
   **copy** of the disc (your file is not modified), recompiles the game and generates the AI 4K textures.
   It takes a while: the texture step is the longest. The full log is in `build\install.log`.
   To install only the game with its original textures (much faster, no Vulkan needed), untick **Make the 4K
   textures** before clicking Install. You can make them later: tick it and click **Repair / update**.
5. Click **PLAY**.

If something fails, the installation stops with an explanation; running it again resumes where it stopped (whatever is
already done is skipped).

## Remixed battle music (optional)

In regular battles Kongo can play the remix **"Shin Megami Tensei I - Battle Theme [Remix]" by Tonica ★GF★** instead
of the original music. The remix is Tonica ★GF★'s work and **does not come with Kongo**: without it, the game plays
the original music as usual.

If you have the track:

1. Use the full track from Tonica ★GF★'s video: <https://youtu.be/rZcbfJxa5Us> (3 min 13 s, uncut).
2. Rename the file to `battle_remix`, keeping its extension (`.mp3`, `.m4a`, `.webm`, `.opus`, `.ogg`, `.flac` or
   `.wav`), and put it in a `music` folder inside the Kongo folder, next to `SMT1.exe`:
   ```
   SMT1_pc\
     SMT1.exe
     music\
       battle_remix.mp3
   ```
3. **Not installed yet?** Just install: the installer converts the music by itself.
   **Already installed?** Open PowerShell in the Kongo folder (Shift + right-click an empty area of the folder →
   *Open PowerShell window here*) and run:
   ```powershell
   python -I tools\music\make_music.py
   ```
   You should see `ok: ...battle_remix.kbgm (193.4 s, ...)`. (Clicking **Install** again also works, it just takes
   longer.)
4. In the launcher, **Audio** tab → **Battle music** → **Remix**. The "Battle music remix" line in the Install tab
   then shows **ok**.

The loop points are times within the track, so any faithful copy works. If you see
`AVISO: ... Não parece ser a mesma faixa` ("doesn't look like the same track"), the file has a different length
(cut, another version, extra intro): the game keeps the original music.

## Graphics (launcher's Graphics tab)

| API | What it is |
|---|---|
| OpenGL | PSXRecomp's OpenGL renderer |
| OpenGL + DirectX 12 (default) | image drawn in OpenGL and presented in DirectX 12: **DLSS** (DLAA + Frame Generation 2x) on RTX cards, **FSR** on others |
| **Native DirectX 12** | Kongo's own DirectX 12 renderer with **AMD FSR 3.1.6** on any card: native AA (best image) or Quality (lighter), + **FSR Frame Generation 3.1.6** 2x |

Also: internal resolution (up to 4K), 30/60 FPS, AI 4K textures, Xbox / PlayStation / Switch controllers, cheats.

## What to test and report

- Whether the installation finished (if not, send `build\install.log`).
- Whether the game runs well with all three API options, especially **Native DirectX 12** with FSR native AA and
  Quality.
- Audio stutter, image shaking, FPS drops, freezes (with the point in the game and the graphics card used).

## Known limitations

- HD FMVs are not generated by the installer (they need ComfyUI): video scenes play at their original resolution.
- The full game has not yet been verified from start to finish.
- The launcher starts in your Windows language (English, Portuguese or Spanish; change it in the menu at the top
  right), but the installer's progress log is in Portuguese.

## For developers

Project rules: [CONTRIBUTING.md](CONTRIBUTING.md). Research: [docs/RESEARCH.md](docs/RESEARCH.md). Tasks:
[docs/dev/tasks.md](docs/dev/tasks.md). Changes to PSXRecomp: [docs/UPSTREAM.md](docs/UPSTREAM.md) (these docs are
in Portuguese). Launcher: `bash tools/launcher/build.sh` (MSYS2 UCRT64 in `C:\msys64`). Tests:
`python -I tests/run_all.py`.
