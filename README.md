# Kongo — Shin Megami Tensei (PS1) native on PC

*Leia em português: [README.pt-BR.md](README.pt-BR.md)*

A PC port of the PlayStation *Shin Megami Tensei* (Japan, SLPS-03170) by **static recompilation**: the game's MIPS code
is turned into C and compiled as a native Windows program on top of [PSXRecomp](https://github.com/RetroPortingToolKit/psxrecomp).
The text is switched to **English** automatically during installation (fan translation v1.1 by Tom, Fothsid and FlashPV).

**The whole game is playable**: it has been played from start to finish on the port.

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
- AMD FSR 4.1.2 and FSR 3.1 (FidelityFX SDK 2.4.0) and NVIDIA DLSS (Streamline): downloaded from the official sources during installation.
- 4K texture pack: demons and characters come from the official artwork (© **Atlus**; images from the
  [Megami Tensei Wiki](https://megatenwiki.com)), with AI edits for the second animation frame (Qwen-Image). The other
  textures are AI upscales made with [Real-ESRGAN](https://github.com/xinntao/Real-ESRGAN),
  [4x-Rebout](https://openmodeldb.info/models/4x-Rebout) by LyonHrt (CC BY-NC-SA 4.0) and
  [4x-SGI](https://openmodeldb.info/models/4x-SGI) (GPL-3.0). For non-commercial use only.

## Requirements

- Windows 10 or 11, 64-bit.
- A graphics card with **DirectX 12** (any recent NVIDIA, AMD or Intel card with an up-to-date driver).
- About **10 GB free** on the drive holding this folder (about **4 GB** without the 4K textures), and an internet
  connection during installation (the 4K texture pack alone is a 2 GB download).
- The `.cue`/`.bin` of **your own** Japanese disc (SLPS-03170) and the `ShinMegamiTenseiPS1_English_v1.1.xdelta` patch.

Python 3.11+, Git, PSXRecomp, the toolchain (clang, CMake, Ninja), FFmpeg, AMD FSR and, on NVIDIA RTX
cards, DLSS: **the installer checks for and downloads** whatever is missing. Before starting, the launcher's
**Install** tab shows what the PC already has and what is missing. If it reports missing DirectX 12 or disk
space, fix that first (update the graphics driver / free some space).

## How to install

1. Download `SMT1_pc.zip` from [Releases](https://github.com/StarHelel/Shin-Megami-Tensei-1-PC-Recompiled/releases)
   and extract it to a folder with a **short path and no accented characters** (e.g. `C:\Games\SMT1_pc`).
2. Put the `.cue`/`.bin` and the `.xdelta` patch in the same folder (or the patch in a `translation` folder next to
   the disc).
3. Open **`SMT1.exe`** → **Install** tab → **Choose...** → select the `.cue` or `.bin`.
4. Click **Install**. The installer checks the disc (SHA-1) before downloading anything, applies the translation to a
   **copy** of the disc (your file is not modified), recompiles the game and, at the end, downloads the 4K texture
   pack from Google Drive (2 GB, checked by SHA-256). The full log is in `build\install.log`.
   To install only the game with its original textures, untick **Download the 4K textures** before clicking Install.
   You can get them later: tick it and click **Repair / update**.
   If the pack download fails (Google Drive limits downloads per day), the game is already installed and playable:
   click **Repair / update** later and the download resumes where it stopped.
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
| OpenGL + DirectX 12 (default) | image drawn in OpenGL and presented in DirectX 12: **DLSS** (DLAA + Frame Generation 2x) on RTX cards; on other cards **AMD FSR 4.1.2** native AA + **FSR 3.1 Frame Generation** 2x. On cards that are not AMD, FSR 4 uses the INT8 model (unofficial, like OptiScaler) or the lighter INT8 Lite |
| **Native DirectX 12** | Kongo's own DirectX 12 renderer with **AMD FSR 3.1.6** on any card: native AA (best image) or Quality (lighter), + **FSR Frame Generation 3.1.6** 2x |

Also: internal resolution (up to 4K), 30/60 FPS, 4K textures, Xbox / PlayStation / Switch controllers.

## Cheats (launcher's Cheats tab)

All off by default. They take effect the next time the game starts.

| Cheat | What it does |
|---|---|
| Lock alignment | Alignment points you earn don't change your current alignment (Law / Neutral / Chaos) |
| Money 999,999 | Money becomes 999,999 when you start or load a game; spending works normally |
| Magnetite 9,999 (locked) | Magnetite stays at 9,999 |
| 5 attribute points per level | Each level of the hero gives 5 points to spend instead of 1 |
| Guaranteed enemy drops | Every enemy that carries an item always drops it |
| Guaranteed fiends | Fixed enemies that can turn into a fiend (David, Pale Rider or Daisoujou) always do, instead of 1 time in 256 |
| Battle XP | Multiplies the XP you earn: 3x, 5x, 10x, 16x, 99x, 255x or 9999x (EXP still stops at 9,999,999) |

## Fusion calculator

`SMT1FusionCalculator.exe` (Windows) and `SMT1FusionCalculator.apk` (Android 8.0 or newer, touch layout) list every
demon fusion, including all three-demon recipes, with the rules taken from the game's own code. They are built from
your disc, so they are not in the download: see [tools/fusion/README.md](tools/fusion/README.md).

## What to test and report

- Whether the installation finished (if not, send `build\install.log`).
- Whether the game runs well with all three API options, especially **Native DirectX 12** with FSR native AA and
  Quality.
- Audio stutter, image shaking, FPS drops, freezes (with the point in the game and the graphics card used).

## Known limitations

- There is no 4K video (FMV) pack yet: video scenes play at their original resolution. When it is ready, the
  installer will download it like the textures.
- About 36 demons still have the older AI-upscaled look instead of the official artwork.
- The launcher starts in your Windows language (English, Portuguese or Spanish; change it in the menu at the top
  right), but the installer's progress log is in Portuguese.

## For developers

Project rules: [CONTRIBUTING.md](CONTRIBUTING.md). Research: [docs/RESEARCH.md](docs/RESEARCH.md). Tasks:
[docs/dev/tasks.md](docs/dev/tasks.md). Changes to PSXRecomp: [docs/UPSTREAM.md](docs/UPSTREAM.md) (these docs are
in Portuguese). Launcher: `bash tools/launcher/build.sh` (MSYS2 UCRT64 in `C:\msys64`). Tests:
`python -I tests/run_all.py`. The HD packs the installer downloads are listed in `tools/deps.json` (`packs`); the AI tools
that make them are in `tools/deps_dev.json`.
