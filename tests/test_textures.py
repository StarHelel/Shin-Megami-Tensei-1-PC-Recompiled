"""T040: XXH3-64 and TIM -> texture-pack name, without game data (Constitution art. V)."""
import os
import struct
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "textures"))
from xxh3 import xxh3_64  # noqa: E402
import extract  # noqa: E402
import make_pack  # noqa: E402

DATA = bytes((i * 167 + 13) & 255 for i in range(2000))
# XXH3_64bits(DATA[:n], seed 0) from the C reference (PSXRecomp runtime/third_party/xxhash.h v0.8.3)
VECTORS = {0: 0x2D06800538D394C2, 1: 0x8A21D78B1538B1C0, 3: 0x5F1FA6D2A3AA5A3B, 4: 0xA8A9B82C81542A43,
           8: 0x67B8F67A80D308A6, 9: 0x7DF166798FE37670, 16: 0xC0967FEE676A5837, 17: 0xBC307578D06E9D93,
           32: 0xFFDAE7523DD0DAEC, 64: 0x2C6E0B294ABFC3F0, 96: 0x1EBAB520F4C1E5AF, 128: 0xA45617BFE9BB88D6,
           129: 0x4CA31F6B2CFD9A3E, 200: 0x96C004E238C9B788, 240: 0x2817ED3CDF9547E7, 241: 0x02F838DD48200EE8,
           512: 0x81D2BB89DF27623E, 1024: 0x4ECDE09865C37511, 1025: 0xA08B2694BF52957E, 2000: 0xAE779910D100D40A}


def tim(flags, clut_words, clut_xy, img_xy, img_w_words, img_h, pixels):
    out = struct.pack("<II", 0x10, flags)
    if clut_words is not None:
        cw = len(clut_words)
        out += struct.pack("<IHHHH", 12 + cw * 2, clut_xy[0], clut_xy[1], cw, 1) + struct.pack("<%dH" % cw, *clut_words)
    out += struct.pack("<IHHHH", 12 + len(pixels), img_xy[0], img_xy[1], img_w_words, img_h) + pixels
    return out


class Xxh3(unittest.TestCase):
    def test_reference_vectors(self):
        for n, want in VECTORS.items():
            self.assertEqual(xxh3_64(DATA[:n]), want, f"length {n}")


class TimNames(unittest.TestCase):
    def test_4bit_tim_name_and_alpha(self):
        pal = [0] + [0x8000 | i for i in range(1, 16)]
        pix = bytes(range(16)) * 4  # 64 bytes = 32 words: 4 words (16 texels) x 8 rows
        blob = b"\0" * 8 + tim(8, pal, (0, 480), (640, 0), 4, 8, pix) + b"\0" * 8
        found = list(extract.scan_tims(blob))
        self.assertEqual(len(found), 1)
        off, fl, clut, rect, p = found[0]
        self.assertEqual((off, fl, rect), (8, 8, (640, 0, 4, 8)))
        names = list(extract.names_for(fl, clut, rect, p))
        self.assertEqual(len(names), 1)
        name, palette = names[0]
        src = xxh3_64(pix)
        palh = xxh3_64(struct.pack("<16H", *pal))
        self.assertEqual(name, f"texupload-P4-{src:016X}-{palh:016X}-4x8-0-0-16x8-P0-15")
        rgba = extract.to_rgba(extract.texels(p, 4, 8, 0), 16, 8, palette)
        # byte 0 = texels 0 and 1 (both index 0 = colour 0); byte 1 = texels 2 (index 1) and 3; row 1 starts at byte 8
        self.assertEqual((rgba[3], rgba[7]), (0, 0))   # colour 0 -> transparent
        self.assertEqual(rgba[11], 255)                # index 1 opaque
        self.assertEqual(rgba[0:3], rgba[64:67])       # transparent texel takes its nearest opaque neighbour's
        self.assertNotEqual(rgba[0:3], b"\0\0\0")      # colour (the one below it): no black halo

    def test_two_palettes_give_two_names(self):
        pal = list(range(1, 33))
        blob = tim(9, pal * 8, (0, 0), (0, 0), 2, 2, bytes(range(8)))
        (off, fl, clut, rect, p), = extract.scan_tims(blob)
        # 8-bit: 256-entry palettes; 256 words -> one palette
        self.assertEqual(len(list(extract.names_for(fl, clut, rect, p))), 1)
        blob4 = tim(8, pal, (0, 0), (0, 0), 2, 2, bytes(range(8)))
        (off, fl, clut, rect, p), = extract.scan_tims(blob4)
        self.assertEqual(len(list(extract.names_for(fl, clut, rect, p))), 2)

    def test_bad_lengths_are_not_tims(self):
        blob = struct.pack("<II", 0x10, 0) + struct.pack("<IHHHH", 999, 0, 0, 4, 4) + b"\0" * 40
        self.assertEqual(list(extract.scan_tims(blob)), [])

class DiscQuirks(unittest.TestCase):
    """TIMs the game loads that a strict TIM scan misses (found by dumping the textures drawn in game)."""

    def test_wrong_pixel_length_with_clut_is_kept(self):
        # the translated font: its pixel block says 0x800C for a 0x240C block; the game ignores the word
        pal = list(range(1, 17))
        pix = bytes(range(32))
        t = bytearray(tim(8, pal, (256, 485), (896, 256), 4, 4, pix))
        struct.pack_into("<I", t, 8 + 12 + 32, 0x800C)
        found = list(extract.scan_tims(bytes(t)))
        self.assertEqual([(f[3], f[4]) for f in found], [((896, 256, 4, 4), pix)])

    def test_rle_block_decodes_to_its_tims(self):
        pal = list(range(1, 17))
        plain = tim(8, pal, (0, 480), (704, 256), 4, 4, bytes(16) + bytes([0x2C, 7]) * 8)  # 0x2C = the escape byte
        packed = bytearray(struct.pack("<I", len(plain) + 1) + b"\x2c")
        for b in plain:
            packed += bytes([0x2C, b, 1]) if b == 0x2C else bytes([b])
        packed = packed.replace(bytes(16), b"\x2c\x00\x10")  # one run of 16 zeros
        blob = bytes(0x800) + bytes(packed) + bytes(64)
        self.assertEqual(extract.rle_decode(blob, 0x800), plain)
        blocks = list(extract.rle_tims(blob))
        self.assertEqual([o for o, _ in blocks], [0x800])
        self.assertEqual(blocks[0][1], plain)

    def test_truncated_rle_is_none(self):
        self.assertIsNone(extract.rle_decode(struct.pack("<I", 100) + b"\x2c\x10\x00", 0))


class SemiTransparency(unittest.TestCase):
    """HUD boxes went opaque with the pack (2026-12-07): semitransparent texels need the ST image."""

    def test_classes(self):
        pal = [0, 0x8000 | 31, 31, 0x8000]
        self.assertEqual(extract.stp_classes([0, 1, 2, 3], pal), bytes([0, 143, 255, 143]))
        self.assertIsNone(extract.stp_classes([0, 2], pal))

    def test_st_name(self):
        self.assertEqual(extract.st_name("texupload-P8-A-B-4x4-0-0-8x4-P0-255"), "texupload-STP8-A-B-4x4-0-0-8x4-P0-255")

    def test_st_image(self):
        rgba = bytes([9, 9, 9, 255, 8, 8, 8, 255, 7, 7, 7, 40, 6, 6, 6, 255])
        mask = bytes([143, 255, 143, 0])
        self.assertEqual(make_pack.st_rgba(rgba, mask),
                         bytes([9, 9, 9, 143, 8, 8, 8, 255, 0, 0, 0, 0, 0, 0, 0, 0]))


class Kinds(unittest.TestCase):
    """Text/HUD pixel art goes to xBR, not the AI, which bent glyphs (2026-12-07)."""

    def kind(self, mode, off):
        return make_pack.kind_of({"name": f"texupload-{mode}-A-B-4x4-0-0-16x4-P0-15", "offset": off})

    def test_kinds(self):
        self.assertEqual(self.kind("P4", 0x43014), "pixel")    # translated font
        self.assertEqual(self.kind("P4", 0x57800), "pixel")    # HUD sheet (RLE)
        self.assertEqual(self.kind("P8", 0x3B800), "pixel")    # icons
        self.assertEqual(self.kind("P4", 0x809000), "pixel")   # menu font + map tiles
        self.assertEqual(self.kind("P4", 0x5C000), "drawn")    # spell effects keep the AI
        self.assertEqual(self.kind("P8", 0x200000), "background")
        self.assertEqual(self.kind("P4", 0x1600000), "character")  # demons (T081)
        self.assertEqual(self.kind("P4", 0x159A824), "character")  # first demon sprite
        self.assertEqual(self.kind("P4", 0xB0880C), "drawn")       # automap tiles


class RuntimePalettes(unittest.TestCase):
    """Dialogue text is drawn with palettes the game builds in code (2026-12-07)."""

    def test_reduced_range_hashes_first_words(self):
        pal = list(range(1, 17))
        pix = bytes(range(32))
        t = tim(8, pal, (0, 480), (832, 256), 4, 4, pix)
        found = list(extract.scan_tims(t))[0]
        src = f"{xxh3_64(pix):016X}"
        words = [0, 0x0C63, 0x5AD6, 7, 9]
        names = [n for n, _ in extract.names_for(found[1], found[2], found[3], found[4], {src: [(2, 4, words)]})]
        want = xxh3_64(struct.pack("<3H", 0, 0x0C63, 0x5AD6))  # first max-min+1 words, from index 0
        self.assertIn(f"texupload-P4-{src}-{want:016X}-4x4-0-0-16x4-P2-4", names)


class ResultCheck(unittest.TestCase):
    """make_pack refuses an upscale that no longer looks like its original (blank GPU output, 2026-12-07)."""

    def test_identical_is_zero(self):
        px = bytes([10, 200, 30, 255]) * 16
        self.assertEqual(make_pack.mean_abs_diff(px, px), 0.0)

    def test_blank_output_is_rejected(self):
        wall = bytes([210, 180, 140, 255]) * 64
        blank = bytes(len(wall))
        self.assertGreater(make_pack.mean_abs_diff(wall, blank), make_pack.MAX_DIFF)

    def test_small_ai_change_passes(self):
        a = bytes([100, 100, 100, 255]) * 64
        b = bytes([104, 97, 102, 255]) * 64
        self.assertLess(make_pack.mean_abs_diff(a, b), make_pack.MAX_DIFF)

    def test_missing_or_wrong_size_fails(self):
        self.assertEqual(make_pack.mean_abs_diff(b"", b""), float("inf"))
        self.assertEqual(make_pack.mean_abs_diff(bytes(8), bytes(4)), float("inf"))

    def test_hidden_colour_of_cutout_does_not_count(self):
        # the original keeps palette colour 0 under a cut-out texel, the character recipe the filled sprite colour
        orig = bytes([58, 60, 91, 0]) * 32 + bytes([200, 100, 30, 255]) * 32
        new = bytes([200, 100, 30, 0]) * 32 + bytes([198, 101, 33, 255]) * 32
        self.assertLess(make_pack.mean_abs_diff(make_pack.premultiplied(orig), make_pack.premultiplied(new)), 1.0)
        blank = bytes(len(orig))
        self.assertGreater(make_pack.mean_abs_diff(make_pack.premultiplied(orig), make_pack.premultiplied(blank)),
                           make_pack.MAX_DIFF)


class CharacterRecipe(unittest.TestCase):
    """T081: demons and characters (cut-out filled before the AI, xBR steps for the alpha)."""

    def test_fill_cutout_takes_nearest_sprite_colour(self):
        # 3x1: sprite texel in the middle, cut-outs either side (black in the original)
        rgba = bytes([0, 0, 0, 0, 200, 50, 10, 255, 0, 0, 0, 0])
        self.assertEqual(make_pack.fill_cutout(rgba, 3, 1), bytes([200, 50, 10] * 3))

    def test_fill_cutout_grows_ring_by_ring(self):
        rgba = bytes([90, 90, 90, 255]) + bytes([0, 0, 0, 0]) * 4
        self.assertEqual(make_pack.fill_cutout(rgba, 5, 1), bytes([90, 90, 90] * 5))

    def test_fill_cutout_all_transparent_stays_black(self):
        self.assertEqual(make_pack.fill_cutout(bytes(4 * 4), 2, 2), bytes(12))

    def test_xbr_chain(self):
        self.assertEqual(make_pack.xbr_chain(9), "xbr=3,xbr=3")  # the pack's recipe since 2026-12-07
        self.assertEqual(make_pack.xbr_chain(2), "xbr=2")        # 480p test
        self.assertEqual(make_pack.xbr_chain(8), "xbr=4,xbr=2")


class EsrganNcnn(unittest.TestCase):
    """T081: the ncnn network description and weight order shipped for the .pth converter."""

    def test_param_and_order_match(self):
        import esrgan_ncnn
        with open(esrgan_ncnn.PARAM, encoding="ascii") as f:
            convs = [l for l in f if l.startswith("Convolution")]
        with open(esrgan_ncnn.ORDER, encoding="ascii") as f:
            order = [l.strip() for l in f if l.strip()]
        self.assertEqual(len(convs), 351)
        self.assertEqual(len(order), len(convs))
        self.assertEqual(order[0], "model.0")
        self.assertEqual(len(set(order)), len(order))

    def test_refuses_code_in_a_model_file(self):
        import esrgan_ncnn, io, pickle
        class Evil:
            def __reduce__(self):
                return (print, ("pwned",))
        with self.assertRaises(pickle.UnpicklingError):
            esrgan_ncnn._Unpickler(io.BytesIO(pickle.dumps(Evil())), {}).load()



if __name__ == "__main__":
    unittest.main()
