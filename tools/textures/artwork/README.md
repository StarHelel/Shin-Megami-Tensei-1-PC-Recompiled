# Official-artwork character sprites (T081)

Dev tools that rebuild the demon and character sprite sheets from the official artwork instead of the
AI upscale. Each figure on a sheet is matched to its artwork, fitted onto the sprite (scale, position,
feet on the ground shadow, original height) and painted at the pack's 9x scale.

These tools are not part of the installer. The finished sheets are distributed as a ready-made pack,
because the artwork can't be committed to git: it is third-party material, and some of it was edited
by hand or redrawn with AI.

## Work folder

The tools read and write `cache/artwork/` (out of git; set `ARTWORK_DIR` to move it):

| folder | contents |
| --- | --- |
| `native/` | the game's own sheets (`make_pack.py` dump, with `manifest.json`) |
| `mw/` | official artwork and wiki sprites from the Megami Tensei Wiki (`mw/index.json`) |
| `manual/` | hand-edited or redrawn artwork (recoloured, wingless, re-posed frames...) |
| `manual/ai/` | approved AI edits for sheets with no usable artwork (cut out, ready for `batch.py`) |
| `base/` | the pack's sheets before T081 (the parts of a sheet with no artwork keep these) |
| `final/` | the approved, installed result of every T081 sheet: the source for the distributed pack |
| `scenes/` | pose guides, references and outputs of `scenes.py` |
| `scenes/edits/` | inputs and raw outputs of `edits.py` (guides `g_*.png`, `*_art.png`, `*_ref.png`) |

## Data (`data/`)

- `plan.json`: the artwork candidates of every sheet, from `match.py`.
- `manual.json`: per-sheet artwork that overrides the plan; `frames.json`: per-frame artwork.
- One sheet name per line, each switching a behaviour on for those sheets:
  - `ground.txt`: feet on the sprite's ground shadow.
  - `hmatch.txt`: the original height.
  - `noflip.txt`: never mirror.
  - `keepthin.txt`: keep hair-thin lines.
  - `noshadow.txt`: no shadow bar.
  - `rimfix.txt`: darken light cut-out rims.
  - `fullbar.txt`: the shadow bar spans the sprite's whole ground row.
  - `model_b.txt`: colours from the sprite instead of the artwork.

An env var with the same name (e.g. `GROUND=file`) replaces a list; `MANUAL`, `FRAMES` and `PLAN` replace
the JSON files.

## Use

```
build\venv-upscale\Scripts\python.exe tools\textures\artwork\batch.py 2 <out>   # 480p check (2x)
build\venv-upscale\Scripts\python.exe tools\textures\artwork\batch.py 9 <out>   # final 4K (9x)
```

Set `ONLY=<file of sheet names>` to limit the run. Always check at 2x first. Then review the result with
`tools/dev/texture_review.py` (original | current | new), and only then make the 9x sheets and copy them
into `textures/SLPS-03170/replacements` and `cache/artwork/final`.

### Battle sprites: size and second frame

`cache/artwork/final` keeps the approved sprites at the artwork's size. The sheets that go into the game are made
from them by these scripts (run in the repository root):

1. `frames_input.py`: frame 1 of every enemy on a magenta square (needs `NOBAR=1 batch.py 9 cache/artwork/nobar`).
2. `frames_generate.py <jobs.json> <seed>`: frame 2 as a small edit of frame 1 (Qwen-Image 2.1 in ComfyUI, 40 steps).
   `data/motion.json` has the first movement of each enemy; the pairs that came out wrong were redone with
   other words and seeds, and `data/frames_pick.json` lists the seed in use.
3. `frames.py <out>`: lines frame 2 up with frame 1, matches its tones and lays both out between the HP bar and the
   FIGHT/TALK buttons, with a single ground shadow.
4. `frames_special.py <out>`: the enemies with one picture, the 4-frame Phantoms and the flames sheets: size only.

Copy both outputs into `textures/SLPS-03170/replacements`, not into `cache/artwork/final`.

Then run `st.py <out>` and copy its output too: it rebuilds the `texupload-STP4` twin of every sheet, the image the
game shows when it draws the sprite with semitransparency. Without it the old AI upscale appears in those moments.

Other tools:
- `scenes.py`: redraws a sprite in the artwork's style when the artwork has the wrong pose. It runs under
  ComfyUI's python with Qwen-Image 2.1, and the pixel sprite is the pose guide.
- `edits.py`: the AI edits for sheets that have no usable artwork (ComfyUI's python, Qwen-Image 2.1):
  colour variants recoloured to the sprite (Fudou, Celuluk, Lakhe, Shiva, Zenki, Indra, Jikokuten),
  objects removed (Zenki's gourd, Indra's trident, the Hobgoblin variant's axe arm, Celuluk's fire),
  and new poses drawn over the pixel sprite (the Law and Chaos heroine scenes, Rie, Alice, Man-Eater,
  Red Phantom, Lucifer's falling angles). `SEEDS` lists the seed of each installed result.
- `cutout.py`: cuts an `edits.py` output out of its white background and removes the white rim that the
  AI leaves on the edge (it shows as a white outline in game); `--holes` also clears background trapped
  between limbs.
- `recolour.py`: shifts the coloured parts of a cut-out (the Blue Phantom is the Red Phantom turned blue).
- `palswap.py`, `sylph.py`, `wings.py`, `nofire.py`: small one-off artwork edits.
- `receiver.py`: saves the artwork that a browser session sends from the wiki.
- `refart.py`, `replace.py`, `shadow.py`: the fitting, cut-out and shadow helpers that `batch.py` uses.
