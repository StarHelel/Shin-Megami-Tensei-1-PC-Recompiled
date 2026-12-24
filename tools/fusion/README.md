# SMT1 Fusion Calculator

A single Windows program with every demon fusion of Shin Megami Tensei (PS1), including all three-demon recipes. It
does what the [megaten-fusion-tool page for SMT1](https://aqiu384.github.io/megaten-fusion-tool/smt1/demons) does, and
adds what the game's own code says about triples: elements, dark races, same-family fusions, random results and the
story events that unlock some demons.

Build it with `bash tools/fusion/build.sh`. It needs `disc/smt1_en.bin` (your own disc with the English patch) and
writes `SMT1FusionCalculator.exe` at the repository root. The data comes from the disc, so it never goes into git.

**Android:** `ANDROID_HOME=/path/to/sdk bash tools/fusion/android/build.sh` writes `SMT1FusionCalculator.apk` (Android
8.0 or newer, no permissions, works offline) with the same content and a touch layout: cards instead of wide tables, a
bar at the bottom, a full-screen demon picker, and hints on tap. Copy the file to the phone and open it to install. The
signing key is made on the first build in `cache/android`: keep that folder, or updates will not install over the app.

| File | What it does |
|---|---|
| `extract.py` | Reads demons, races, skills, fusion tables and conditions from the disc |
| `engine.js` | The fusion rules, ported from the game's code (DATA.BIN overlay, `0x8011ce7c` and up) |
| `validate.py` | Runs the original MIPS code in Unicorn and compares it with `engine.js` |
| `app.html`, `ui.js` | The interface |
| `android/` | The Android app: one WebView with the page inside, and its build script |
| `fusion.cpp`, `fusion.rc` | The window (WebView2, included in Windows 11) |

Last validation: 129,795 ordered pairs (all of them, plus a second round with random story flags) and 4,016,090
triples, with no differences.

The story flags come from the game's event scripts. Which event each one belongs to was matched by the boss fight next
to it in the script and by the [PS1 page of a Japanese wiki](https://w.atwiki.jp/shinmegamitensei1/pages/516.html).
Resistances, attack values, drops and skill descriptions come from megaten-fusion-tool (public domain).
