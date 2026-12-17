#!/usr/bin/env python3
"""Read the demon fusion data of Shin Megami Tensei (PS1, SLPS-03170) from the user's own disc image.

    python extract.py DISC_EN.bin SITE_DATA_DIR OUT.json

The fusion rules, tables, levels, races and conditions come from the game. Resistances, attack values, drops and
skill descriptions come from aqiu384/megaten-fusion-tool (public domain), matched to the game's demons by HP and MP.
The output is game-derived, so it belongs in build/, never in git (Constitution art. I.2).
"""
import json
import pathlib
import re
import struct
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / "disc"))
from iso9660 import Disc  # noqa: E402

EXE_TA, OVL = 0x80010000, 0x800FF790          # EXE load address; DATA.BIN offset 0 as seen by the fusion overlay
DEMONS, NDEMON = 0x800A5EDC, 255
TRIBES, FIRST = 0x800ACA1C, 0x800ACA44
BLOB, BLOB_SIZE, KEY = 0x4D754, 0x7A48, bytes.fromhex("efbeadde")  # names of the English translation, XORed

# The translation calls some items differently from the site.
ITEMS = {
    "Molotov": "Molotov Cocktail", "Mazio Stone": "Mahazio Stone", "Athame": "Aseimi Knife",
    "Soul Return": "Soul Sending", "Mabufu Stone": "Mahabufu Stone", "Claim Solais": "Claimh Solais",
    "Fake Sword": "Counterfeit Blade", "Ox Bezoar": "Cow Liver Extract", "Storm Whip": "Electric Whip",
    "Osafune": "Bizen Osafune", "Dis-Stun": "Dis-Paralyze", "Bizen Blade": "Bizen Dagger",
    "Valhalla": "Valhalla Sword", "Maragi Stone": "Maharagi Stone", "Dynast Sword": "Hegemonic Sword",
    "Warhammer": "Battle Hammer", "Medicine": "Ointment", "Spiked Rod": "Spike Rod",
    "Poison Arrow": "Poisoned Arrows", "Tomoe Sword": "Tomoe Longsword", "Rosario": "Rosary",
    "Deathbringer": "Death Bringer", "MP5 SMG": "MP5 Machine Gun", "Cat-o-9Tails": "Cat o' Nine Tails",
    "Headhunter": "Headhunter Spoon", "Toxic Bottle": "Poison Bottle", "Kikusui": "Kikusui Short Sword",
    "Sanjiegun": "Triple Staff", "Nihil Sword": "Nihil Blade", "Kodoku Plate": "Pesticide Platter",
    "Ameno Nuhoko": "Divine Jewel Spear", "Blaze Whip": "Crimson Lotus Whip", "Higyo Sanko": "Flying Trident Vajra",
    "Meifu Hazuki": "Underworld Moon", "Truth": "Death's Embrace", "Nameless": "Unsigned Blade",
    "Curse Needle": "Killer Needles", "Amida Beads": "Prayer Beads",
}


def names(data):
    raw = data[BLOB:BLOB + BLOB_SIZE]
    txt = bytes(c ^ KEY[i & 3] for i, c in enumerate(raw))

    def after(first, n):
        i = txt.find(first + b"\0")
        if i < 0:
            sys.exit("the English translation's name table was not found: is this the patched English disc?")
        return [m.group().decode() for m in re.finditer(rb"[\x20-\x7e]+", txt[i:])][:n]

    j = txt.index(b"Vishnu\0", txt.index(b"Four Gates Orb\0"))
    demon = [m.group().decode() for m in re.finditer(rb"[\x20-\x7e]+", txt[j:])][:260]
    # id 22 shares its text with the sword of the same name, so it is missing from the list
    demon.insert(22, "Hinokagutsuchi")
    assert demon[189] == "Beelzebub" and demon[245] == "Slime" and demon[255] == "Unfusable", "name table moved"
    skill = after(b"Agi", 105)
    skill.insert(75, "?")                    # also shares its text with another skill
    assert skill[104] == "Tail" and skill[105] == "Critical", "skill table moved"
    return demon, after(b"Wicked God", 36), skill


def main(disc, site, out):
    d = Disc(disc)
    files = {p.rsplit("/", 1)[-1]: (lba, size) for p, lba, size in d.walk()}
    exe = d.read(*files["SLPS_031.70"])
    data = d.read(*files["DATA.BIN"])
    site = pathlib.Path(site)
    load = lambda n: json.loads((site / n).read_text(encoding="utf8"))
    sdem, sskill, comp = load("demon-data.json"), load("skill-data.json"), load("comp-config.json")

    ex = lambda a, n: exe[a - EXE_TA + 0x800:a - EXE_TA + 0x800 + n]
    ov = lambda a, n: data[a - OVL:a - OVL + n]
    word = lambda a: struct.unpack("<I", ov(a, 4))[0]
    gname, grace, gskill = names(data)

    def ff_list(a):
        r = []
        while ov(a, 1) != b"\xff":
            r.append(ov(a, 1)[0])
            a += 1
        return r

    byhpmp = {(v["stats"][0], v["stats"][1]): k for k, v in sdem.items()}
    demons, seen, ids_of = [], set(), {}
    for i in range(NDEMON):
        r = ex(DEMONS + 26 * i, 26)
        hp, mp = struct.unpack_from("<HH", r, 2)
        lc = 0 if r[0xD] < 0x70 else 1 if r[0xD] < 0x90 else 2
        e = {"id": i, "race": r[0], "lvl": r[6], "lc": lc, "game": gname[i], "hp": hp, "mp": mp}
        s = byhpmp.get((hp, mp))
        if s:
            v = sdem[s]
            seen.add(s)
            e.update(site=s, stats=list(r[7:13]), cp=v["stats"][2], atks=v["atks"], resists=v["resists"],
                     align=v["align"], skills=v["skills"], drop=v.get("drop"))
            for x in r[0x12:0x15]:
                ids_of.setdefault(x, []).append(set(v["skills"]))
        demons.append(e)
    assert seen == set(sdem), f"demons of the site not found in the game: {set(sdem) - seen}"

    # Skill id -> the site's name: the skill every demon with that id has in common, solved by elimination.
    cand = {k: set.intersection(*v) for k, v in ids_of.items() if k < len(gskill)}
    solved = {"Call Ally": "Call Out", "Escape": "Run", "Guard": "Defend", "Mapper": "Mappa"}
    while True:
        one = [k for k, v in cand.items() if len(v) == 1]
        if not one:
            break
        for k in one:
            if cand[k]:
                solved[next(iter(cand[k]))] = gskill[k]
            del cand[k]
        for v in cand.values():
            v -= set(solved)
    skills = [dict(v, site=k, game=solved.get(k, k)) for k, v in sskill.items()]

    race_site = {}
    for e in demons:
        if "site" in e:
            race_site.setdefault(e["race"], sdem[e["site"]]["race"])
    P = [word(0x80117BF4 + 4 * i) for i in range(7)]
    tables = {
        "race2": list(ov(P[0], 625)), "elem": list(ov(P[1], 100)), "elemPair": list(ov(P[2], 64)),
        "tribePair": list(ov(P[3], 64)), "triRace": list(ov(P[4], 8 * 22)),
        "elem3a": list(ov(P[5], 40)), "elem3b": list(ov(P[6], 40)),
        "tribe": list(ex(TRIBES, 36)), "first": list(ex(FIRST, 37)),
        "tribeRaces": [[x for x in ov(0x80117B38 + 4 * t, 4) if x != 255] for t in range(13)],
        "darkSame": list(ov(0x80117B2C, 10)),
        "messian": ff_list(0x8011F308), "gaean": ff_list(0x8011F314),
        "lockIn": pairs(ov(0x80117B74, 32)), "lockOut": pairs(ov(0x80117B94, 60)),
        "opposite": list(ov(0x8011F35C, 8)),
    }
    blob = {"demons": demons, "races": [{"game": grace[i], "site": race_site.get(i, grace[i])} for i in range(36)],
            "skills": skills, "items": {k: v for k, v in ITEMS.items()}, "t": tables,
            "resistCodes": comp["resistCodes"], "resistElems": comp["resistElems"], "species": comp["species"]}
    pathlib.Path(out).write_text(json.dumps(blob, ensure_ascii=False, separators=(",", ":")), encoding="utf8")
    print(f"{out}: {len(seen)} demons, {len(skills)} skills ({len(solved)} matched to the game), 36 races")


def pairs(b):
    r = {}
    for i in range(0, len(b) - 1, 2):
        if b[i] == 255:
            break
        r[b[i]] = b[i + 1]
    return r


if __name__ == "__main__":
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    main(*sys.argv[1:])
