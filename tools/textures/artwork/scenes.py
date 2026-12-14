"""T081: re-imagine sprites whose pose the artwork cannot give: the three Yuriko scene sprites and David's dance frames with Qwen-Image 2.1 (reference images: the scene sprite as the pose
guide, the new Yuriko and Heroine artwork as identity). Runs under ComfyUI's python_embeded."""
import os, shutil, sys
TOOLS = os.path.dirname(os.path.abspath(__file__))
# pose guides and reference images live in the work folder (out of git), results are written there too
HERE = os.environ.get("SCENES_DIR", os.path.join(TOOLS, "..", "..", "..", "cache", "artwork", "scenes"))
sys.path.insert(0, os.path.join(TOOLS, "..", "..", "fmv"))
import outpaint  # noqa: E402

COMFY = os.environ.get("COMFY_DIR", "C:/ComfyUI/ComfyUI_windows_portable")
STYLE = ("Full-body character illustration in the exact art style, line work and colouring of <image2>: the same painted "
         "realistic anime look, same face, same black-and-pale palette. Plain pure white background, no floor, no text, "
         "no frame. The whole figure is visible from head to feet, centred.")
SCENES = {
    "headref": (["head_comp.png", "heroine_face.png"],
                "Redraw <image1> as one clean, coherent illustration in the flat 1990s cel-shaded anime style of <image2>. "
                "The face in <image1> is the woman from <image2>: keep her identity exactly - the warm salmon-orange skin, "
                "her eyes and eye shape, her thick angled eyebrows, her nose and her narrow face with pointed chin. Make "
                "the face sit naturally on the tilted head and fix the jaw line. Give her an expression of resistance: "
                "brows drawn down hard, eyes narrowed and glaring, mouth slightly open with gritted teeth showing. "
                "Keep the hair, the gloved arm across her neck, the goggles and the white background as in <image1>."),
    "headfix": (["head_crop.png", "heroine_face.png"],
                "Edit <image1>: redraw only the face of the woman with long dark grey wavy hair so it is the same person as "
                "<image2>, drawn exactly like <image2>: the same warm salmon-orange skin tone, the same narrow angular face "
                "with a pointed chin, the same thick sharply angled dark eyebrows, the same reddish-brown eyes with heavy "
                "upper lash lines, the same small straight nose and thin lips, flat 1990s cel-shaded anime colouring like "
                "<image2>. Keep her expression of resistance: teeth gritted, brows drawn down, eyes narrowed and glaring. "
                "Keep her head position and angle, her hair, the arm across her neck, the gloves, the goggles and the white "
                "background exactly as in <image1>."),
    "kidface": (["kidnap_s2.png", "heroine_ref.png"],
                "Edit <image1>: change only the face of the dark-haired woman being held in the chokehold (the one in the "
                "white cape and grey dress) so it is exactly the face from <image2>: the same tanned warm skin, the same "
                "large dark brown eyes with thick dark lashes, the same straight thick eyebrows, small straight nose, full "
                "lips and the same oval face, drawn in the same 1990s cel anime style as <image2>. Keep her head angle and "
                "her defiant, straining expression: teeth gritted, eyes narrowed in resistance. Keep everything else in "
                "<image1> exactly the same: the woman in the black suit and her face, both bodies, poses, clothes, colours, "
                "hair, the white background and the art style."),
    "kidnap": (["kidnap_guide.png", "yuriko_ref.png", "heroine_ref.png"],
               "Draw a new picture with the pose and composition of the pixel-art sprite <image1>: the woman from <image2> "
               "(Yuriko, black suit, slicked black hair, pale skin) stands behind the woman from <image3> (the heroine: long "
               "dark hair, white cape over grey dress, red gloves and red boots) and holds her hostage by force: Yuriko's arm "
               "is locked tight in a chokehold around the heroine's neck, her body leaning in and braced with effort, "
               "shoulders tense, jaw set, pulling the heroine back against her chest, the other hand pointing forward. The "
               "heroine fights back: she is dragged off balance, leaning backwards with her heels digging in, both gloved "
               "hands gripping and pulling at Yuriko's choking arm, back arched, head pushed back, teeth gritted and eyes "
               "narrowed in a defiant, straining expression of resistance. "
               "Both women keep exactly their own faces and outfits from <image2> and <image3>. " + STYLE),
    "dream1": (["dream1_guide.png", "yuriko_ref.png"],
               "Draw a new picture with the pose and framing of the pixel-art sprite <image1>: the woman from <image2> "
               "(same face) seen from behind, from the hips up, her bare back to the viewer, very long straight dark blue "
               "hair falling down her back, one hand raised near her face. Tasteful, non-explicit: only her back and "
               "shoulders are visible, nothing else. " + STYLE.replace("Full-body", "Half-body").replace(
                   "The whole figure is visible from head to feet, centred.", "Framed from the hips up, centred."),),
    "dream2": (["dream2_guide.png", "yuriko_ref.png"],
               "Draw a new picture with the pose and framing of the pixel-art sprite <image1>: the woman from <image2> "
               "(same face) turning towards the viewer, seen from the side, from the hips up, bare shoulders, head lowered, "
               "very long straight dark blue hair falling over her front, both arms folded across her chest covering it. "
               "Tasteful, non-explicit: her arms and hair cover her chest completely. " + STYLE.replace("Full-body", "Half-body").replace(
                   "The whole figure is visible from head to feet, centred.", "Framed from the hips up, centred."),),
    "david1": (["david1_guide.png", "david_ref.png"], None),
    "david2": (["david2_guide.png", "david_ref.png"], None),
}
DAVID = ("Draw a new picture with exactly the pose of the pixel-art sprite <image1>: the dancing skeleton fiddler from "
         "<image2> (red beret with a feather, red doublet, red-and-white striped puffed breeches, red boots, bony skeleton "
         "legs and skull, playing the violin under his chin). Copy the leg pose of <image1> exactly: the legs are spread "
         "apart, not crossed; {legs} The bare bone of each leg is visible between the breeches and the boots. "
         "Same head, arms and violin as <image2>. " + STYLE.replace("same face, same black-and-pale palette", "same colours as <image2>"))
LEGS = {"david1": "the leg on the left side of the picture is lifted high with the knee bent and its red boot up in the "
                  "air at knee height, while the leg on the right side curves outwards and then down so that its red "
                  "boot stands on the ground under the body.",
        "david2": "the leg on the right side of the picture is lifted high with the knee bent and its red boot up in the "
                  "air at knee height, while the leg on the left side curves outwards and then down so that its red "
                  "boot stands on the ground under the body."}
for _n in LEGS:
    SCENES[_n] = (SCENES[_n][0], DAVID.format(legs=LEGS[_n]))
NEG = "nsfw, nipples, explicit, extra limbs, extra fingers, deformed hands, blurry, text, watermark, background scenery"


def graph(images, prompt, seed, prefix, res=1024, steps=40):
    DEN = float(os.environ.get("DENOISE", "1.0"))
    g = {
        "1": {"class_type": "UNETLoader", "inputs": {"unet_name": "qwen_image_2.1_int8_convrot.safetensors", "weight_dtype": "default"}},
        "2": {"class_type": "QwenImage21Cache", "inputs": {"model": ["1", 0], "device": "auto", "dtype": "default"}},
        "3": {"class_type": "CLIPLoader", "inputs": {"clip_name": "qwen3vl_8b_int8_convrot.safetensors", "type": "qwen_image", "device": "default"}},
        "4": {"class_type": "VAELoader", "inputs": {"vae_name": "qwen_image_2.1_vae_bf16.safetensors"}},
        "5": {"class_type": "TextEncodeQwenImage21", "inputs": {"clip": ["3", 0], "vae": ["4", 0], "prompt": prompt,
                                                                "negative_prompt": NEG, "resolution": res}},
        "6": {"class_type": "KSampler", "inputs": {"model": ["2", 0], "positive": ["5", 0], "negative": ["5", 1],
                                                   "latent_image": ["5", 2], "seed": seed, "steps": steps, "cfg": 1.0,
                                                   "sampler_name": "euler", "scheduler": "simple", "denoise": DEN}},
        "7": {"class_type": "VAEDecode", "inputs": {"samples": ["6", 0], "vae": ["4", 0]}},
        "8": {"class_type": "SaveImage", "inputs": {"images": ["7", 0], "filename_prefix": prefix}},
    }
    if DEN < 1.0:
        g["E"] = {"class_type": "VAEEncode", "inputs": {"pixels": ["L0", 0], "vae": ["4", 0]}}
        g["6"]["inputs"]["latent_image"] = ["E", 0]
    for i, im in enumerate(images):
        g[f"L{i}"] = {"class_type": "LoadImage", "inputs": {"image": im}}
        g["5"]["inputs"][f"images.image_{i + 1}"] = [f"L{i}", 0]
    return g


def main():
    work = os.path.join(HERE, "work")
    names = sys.argv[1].split(",") if len(sys.argv) > 1 else list(SCENES)
    seeds = [int(s) for s in sys.argv[2].split(",")] if len(sys.argv) > 2 else [1, 2]
    c = outpaint.Comfy(COMFY, work, 8196)
    try:
        for f in {f for n in names for f in SCENES[n][0]}:
            shutil.copy(os.path.join(HERE, f), c.inp)
        for n in names:
            imgs, prompt = SCENES[n]
            for s in seeds:
                out = c.run(graph(imgs, prompt, s, f"{n}_s{s}"))
                for o in out.values():
                    for im in o.get("images", []):
                        shutil.copy(os.path.join(c.out, im.get("subfolder", ""), im["filename"]), os.path.join(HERE, f"{n}_s{s}" + os.environ.get("TAG", "") + ".png"))
                print(n, s, "ok", flush=True)
    finally:
        c.close()


if __name__ == "__main__":
    main()
