# Contributing to Kongo

**Kongo** is a PC port of *Shin Megami Tensei* (PlayStation, SLPS-03170) by static recompilation. It follows the
rules of Monado (Xenoblade), Mikado (SMT IV) and Mantra (Digital Devil Saga), adapted to a PS1 game. Code comments
refer to them as "Constitution art. N". Changing an article needs a changelog entry with the reason. Project docs
are written in PT-BR where they are aimed at players (README, installer, launcher); technical docs may be English.

## Project rules (the "constitution")

### Article I — Zero Atlus / Sony content in the repository
1. The repository holds no code, data, assets, BIOS or binaries of the game, nor anything generated from them: the
   recompiled C (`generated/`), the patched disc, extracted files, textures (original, upscaled or the controller
   button layouts made from them), captures showing assets.
2. Everything derived lives in `disc/`, `generated/`, `build/`, `cache/`, `textures/`, `save/`, ignored by git.
3. Third-party programs (PSXRecomp, toolchain, FFmpeg, NVIDIA Streamline / DLSS) are fetched by the user's own
   installer from their authors and never committed or redistributed. The HD packs (4K textures, 4K movies) are made
   by the maintainer and hosted on the maintainer's Google Drive, outside this repository and its releases; the
   installer downloads them, pinned by size and SHA-256 (`tools/deps.json`, `packs`).
4. Allowed: addresses, sizes, hashes, file names, texture hashes (`games/smt1/profile.json`).
5. `tools/package_guard.py` refuses to package a folder holding a derived file.

### Article II — Your own disc
1. Only the user's own dump of *Shin Megami Tensei* (Japan, SLPS-03170, one MODE2/2352 track) is accepted. The
   English fan translation (v1.1, Tom / Fothsid / FlashPV) is applied by the installer to a **copy** of that disc,
   never shipped patched; the user's original files are never modified.
2. The project ships and downloads no retail BIOS (PSXRecomp's bundled OpenBIOS is used) and never tells how to
   obtain the game.
3. The disc and the patch are checked by SHA-1 (`games/smt1/profile.json`); an unknown one is refused with a clear
   message before anything is downloaded.

### Article III — Attribution and licences
1. The base is PSXRecomp (© 2026 Matthew Stanley / RetroPortingToolkit), licensed **PolyForm Noncommercial 1.0.0**
   plus its `PERMISSIONS.md`. Kongo is therefore **free and noncommercial**: nothing is ever sold or paywalled.
   Its licence, permissions and `Required Notice:` lines go with every package.
2. PSXRecomp is fetched at a pinned commit (`tools/deps.json`) and never copied into this repository.
3. Every third-party dependency is listed in `NOTICE.md`.

### Article IV — Traceability
1. Work is tracked in `docs/dev/tasks.md` (task id, what it covers, "done when…"), the state in `docs/dev/HANDOFF.md`.
2. Each change to a PSXRecomp file is marked `[KONGO] Txxx` and listed in `docs/UPSTREAM.md`; game-specific code
   goes in `runtime/smt1/` through PSXRecomp's game-project hooks and mods, not in framework edits.

### Article V — Tests before trust
1. Each format (VCDIFF, ISO9660, TIM, texture hashes), layout rule and address table has a unit test without game
   data (`tests/`).
2. No bug fix without a test (or a recorded reproduction) that shows it first.
3. Every test run of the game uses the shake detector and ends by closing the game process.

### Article VI — Fail loudly
1. An unknown disc or patch, a checksum mismatch, an address missing from the table: the tool stops and says so.
   Silently guessing is not allowed.

### Article VII — Measure, don't promise
1. Performance figures state the machine, build and method. A feature counts as done only when it was seen working
   in the game; until then the docs say **"não verificado"**.

### Article VIII — Upstream first, simplicity
1. Adapt PSXRecomp rather than rewrite; generic fixes are worth offering upstream.
2. The simplest change that meets the requirement wins.

## Changelog of the constitution

- 2026-12-02 — Created from Mantra's. Art. III.1: PolyForm Noncommercial instead of GPL-3.0, because PSXRecomp
  (the most mature PS1 static recompiler, 15+ shipped ports) uses it. Art. II.2: OpenBIOS replaces "no BIOS".
- 2026-12-17 — Art. I.3: the HD packs are downloaded from the maintainer's Google Drive instead of being generated on
  each player's PC. The demon sprites are fitted and edited by hand from the official artwork, which a player's PC
  cannot reproduce, and the artwork cannot be in git.
