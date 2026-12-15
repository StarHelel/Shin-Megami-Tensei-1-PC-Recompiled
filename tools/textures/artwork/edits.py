"""AI edits behind the T081 sheets that have no usable artwork (recoloured variants, re-posed
characters, removed objects). Runs under ComfyUI's python with Qwen-Image 2.1, like scenes.py:

  python_embeded/python.exe -s tools/textures/artwork/edits.py <job,job...> <seed,seed...>

Inputs and outputs live in cache/artwork/scenes/edits (pose guides g_*.png = the pixel sprite, *_art.png /
*_ref.png = the artwork or reference). Outputs are <job>_s<seed>.png on white; cut them out with
cutout.py and copy the approved ones to cache/artwork/manual/ai (data/manual.json points there).
Seeds used for the installed sheets: see SEEDS. law_ref.png is the law job's output (the Law robe heroine).
"""
import os, shutil, sys
HERE = os.path.dirname(os.path.abspath(__file__))
os.environ.setdefault('SCENES_DIR', os.path.join(HERE, '..', '..', '..', 'cache', 'artwork', 'scenes', 'edits'))
sys.path.insert(0, HERE)
import scenes
WORK = os.environ['SCENES_DIR']
KEEP = (" Keep everything else exactly as in <image1>: the same pose, anatomy, line work, shading, painted 1990s style, "
        "proportions and the plain white background.")
RC = "Edit <image1>: recolour this demon artwork to the colour scheme of the pixel-art sprite <image2>: "
STYLE = scenes.STYLE.replace("same face, same black-and-pale palette", "same colours as <image2>")
J = {
 "fudou": (["fudou_art.png", "g_fudou.png"], RC + "golden-yellow ochre skin instead of red, dark teal-green hair and braid, white sash and cloth, golden sword and jewellery." + KEEP),
 "hob": (["hob_art.png", "g_hob.png"], RC + "hot pink-magenta skin, a black studded leather vest and harness, a dark green loincloth, yellow boots, a white metal shoulder guard. "
         "Also remove the arm on the left side of the picture together with the axe it holds: that arm is torn off at the shoulder, leaving only a short ragged stump." + KEEP),
 "cel1": (["choro_art.png", "g_cel1.png"], RC + "blue-violet skin with lighter lavender highlights, golden-yellow bands on the body." + KEEP),
 "cel2": (["choro_art.png", "g_cel2.png"], RC + "magenta-pink and purple skin, green and dark red details on the chest and belt." + KEEP),
 "lakhe": (["lakhe_art.png", "g_lakhe.png"], RC + "bright yellow-green skin with dark green shading, red and orange stripes on the arms and legs, a blue and white loincloth, white headdress with a blue jewel, silver sword." + KEEP),
 "shiva": (["shiva_art.png", "g_shiva.png"], RC + "light yellow-green skin with darker green shading, dark red hair, red and orange cloth on the hips, white scarves, white weapons, colourful necklaces." + KEEP),
 "zenki": (["shuten_art.png", "g_zenki.png"], RC + "deep blue skin, bright green hair, a brown vest over a black robe with a white sash. "
           "Also remove the gourd: there is no gourd or bottle anywhere, the hand rests empty." + KEEP),
 "indra": (["indra_art.png", "g_indra.png"], RC + "everything pale silver-white and light grey-blue like a stone statue: skin, armour, hair, cloth and rays, with grey shading. "
           "Also remove the trident (vajra) he holds: the hand is empty." + KEEP),
 "jiko": (["jiko_art.png", "g_jiko.png"], RC + "everything pale silver-white and light grey-blue like a stone statue: skin, armour, hair and cloth, with grey shading." + KEEP),
 "maneater": (["g_maneater.png", "maneater_ref.png"], "Draw a new picture with exactly the pose of the pixel-art sprite <image1>: the woman from <image2> (same face, very long wavy "
              "purple and black hair, white short dress with black ribbons and red hearts, long white gloves, white thigh boots) standing straight, facing the viewer, "
              "both hands resting on her hips, feet together. " + STYLE.replace("<image2>", "<image2>")),
 "law": (["heroine_ref.png", "law_robe.png"], "Edit <image1>: dress the woman in a long plain white church robe like the one worn in <image2>: a long white hooded-collar vestment that "
         "covers her from the neck to the ankles with long wide sleeves, a black inner lining at the front opening, and dark blue shoes. Keep her face, her long dark hair, "
         "skin tone, the painted 1990s anime style and the white background exactly as in <image1>. Full body, standing calmly, hands clasped in front."),
}

POSE = "Draw a new picture with exactly the pose, framing and viewing angle of the pixel-art sprite <image1>: "
LAWD = "the woman from <image2> (same face, long dark hair, long plain white church robe with wide sleeves and a dark inner lining, dark blue shoes) "
J.update({
 "bound": (["g_bound.png", "law_ref.png"], POSE + LAWD + "hanging with both arms raised straight up above her head, wrists tied together with dark blue ropes, "
           "ankles tied together with dark blue ropes, feet together, head slightly lowered, a captive. " + STYLE),
 "stand": (["g_stand.png", "law_ref.png"], POSE + LAWD + "standing calmly facing the viewer, hands clasped in front of her waist, feet together. " + STYLE),
 "sit": (["g_sit.png", "law_ref.png"], POSE + LAWD + "sitting upright on a plain wooden chair, seen from the side facing the left of the picture, hands resting on her lap, the chair fully visible. " + STYLE),
 "cross": (["g_cross.png", "heroine_ref.png"], POSE + "the woman from <image2> (same face, long dark hair, white cape, grey dress, red gloves and red boots) bound to a large X-shaped cross of two "
           "long dark wooden beams with red bindings: arms stretched up and outwards along the beams, wrists tied at the beam ends, legs together, head lowered so her hair falls forward. " + STYLE),
 "alice": (["g_alice.png", "alice_ref.png"], POSE + "the girl from <image2> (same face, blonde hair with a black hairband, dark blue dress with a white collar and apron, white socks) "
           "crouching low on the floor, knees drawn up, covering her face with both hands, crying. " + STYLE),
 "redph": (["g_redph.png", "redph_ref.png"], POSE + "the faceless hooded phantom from <image2> (a deep red hooded robe, black void where the face should be) floating with its huge red cloak spread wide like "
           "wings from its raised arms, pale bony white claws gripping the top corners of the cloak, a pale skull-like face glimpsed deep inside the dark hood, the cloak tapering to a point below. "
           "Dark red and black cloth with crimson folds. Painted 1990s dark fantasy demon illustration, plain pure white background, centred."),
})
LUC = ("the winged angel from <image2> (same face and long auburn hair, small curved horns, six feathered wings in pale silver-white and gold, bare tan skin, a long white cloth wrapped around the body) ")
for i, how in [(1, "flying and diving forward to the left of the picture, wings swept back"), (2, "floating, body turning, wings spread wide behind her, legs trailing to the right"),
               (3, "seen from the side, flying upwards, wings folded up behind, legs trailing behind"), (4, "tumbling through the air seen from below, limbs and wings spread out like a star"),
               (5, "tumbling through the air seen from above, wings and limbs spread out"), (6, "spinning in the air seen from behind, wings spread"), (7, "far away, tumbling, wings spread")]:
    J[f"luc{i}"] = ([f"g_luc{i}.png", "luc_ref.png"], POSE + LUC + how + ". " + STYLE.replace("Full-body", "Full-body"))
J["rie"] = (["g_rie.png", "heroine_ref.png"], POSE + "the woman from <image2> (same face, long dark hair) standing straight facing the viewer, wrapped in a long black cloak with a red lining "
           "and a high red collar, the cloak open at the front showing a dark outfit and her legs, dark boots, arms hidden inside the cloak. " + STYLE)
J["celfl"] = (["cel1_s1.png"], "Edit <image1>: erase the blue demon completely, keep ONLY the big burning fire at the bottom, the same flames with the same colours and style, "
           "filling the space where the demon's tail was with more flames. Pure white background everywhere else.")
J["cel1n"] = (["cel1_s1.png"], "Edit <image1>: erase all the fire and flames completely. The demon is not standing on fire: his lower body ends in a long thin tapering tail curving down, "
           "same blue-violet skin. Keep the demon, his face, horns, claws, colours and line art style exactly the same. Pure white background everywhere else, no shadow.")
J["cel2n"] = (["cel2_s1.png"], "Edit <image1>: erase all the fire and flames completely. The demon is not standing on fire: his lower body ends in a long thin tapering tail curving down, "
           "same magenta-pink skin. Keep the demon, his face, horns, claws, colours and line art style exactly the same. Pure white background everywhere else, no shadow.")

# job -> seed of the installed result (and the file in manual/ai it became)
SEEDS = {"fudou": 1, "lakhe": 1, "shiva": 1, "zenki": 1, "indra": 1, "jiko": 1, "maneater": 1, "law": 1, "hob": 2, "cel1": 1, "cel2": 1,
         "celfl": 2, "cel1n": 2, "cel2n": 2, "bound": 1, "stand": 1, "sit": 1, "cross": 1, "rie": 1, "alice": 1, "redph": 1,
         "luc1": 2, "luc2": 1, "luc3": 1, "luc4": 1, "luc5": 1, "luc6": 1, "luc7": 1}


def main():
    names = sys.argv[1].split(','); seeds = [int(s) for s in sys.argv[2].split(',')]
    c = scenes.outpaint.Comfy(scenes.COMFY, os.path.join(WORK, 'work'), 8196)
    try:
        for f in {f for n in names for f in J[n][0]}: shutil.copy(os.path.join(WORK, f), c.inp)
        for n in names:
            imgs, prompt = J[n]
            for s in seeds:
                out = c.run(scenes.graph(imgs, prompt, s, f"{n}_s{s}"))
                for o in out.values():
                    for im in o.get('images', []):
                        shutil.copy(os.path.join(c.out, im.get('subfolder', ''), im['filename']), os.path.join(WORK, f"{n}_s{s}.png"))
                print(n, s, 'ok', flush=True)
    finally:
        c.close()

if __name__ == "__main__":
    main()
