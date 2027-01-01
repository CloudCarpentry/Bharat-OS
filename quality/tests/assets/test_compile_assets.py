"""Tests of the artwork converter. Run: python3 -m unittest discover -s quality/tests/assets"""

import contextlib
import hashlib
import io
import json
import shutil
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "tools" / "assets"))
import compile_assets as ca  # noqa: E402
import generate_theme as gt  # noqa: E402
import rasterize_svg as sr  # noqa: E402
import validate_assets as va  # noqa: E402


def svg(body: str, box: str = "0 0 4 4") -> bytes:
    return f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="{box}">{body}</svg>'.encode()


def alpha(source: bytes, width: int, height: int) -> list:
    return list(sr.render(sr.parse_svg(source), width, height)[3::4])


class Raster(unittest.TestCase):
    def test_pixels_of_a_rectangle(self):
        got = alpha(svg('<rect x="1" y="1" width="2" height="1" fill="#FF0000"/>'), 4, 4)
        self.assertEqual(got, [0, 0, 0, 0, 0, 255, 255, 0] + [0] * 8)

    def test_half_covered_pixel(self):
        got = alpha(svg('<rect x="0" y="0" width="0.5" height="1" fill="#FF0000"/>', "0 0 1 1"), 1, 1)
        self.assertEqual(got, [128])

    def test_shapes_outside_the_picture_are_cut_off(self):
        got = alpha(svg('<rect x="-9" y="-9" width="11" height="99" fill="#FF0000"/>'), 4, 2)
        # The square drawing sits in the middle of the wide picture.
        self.assertEqual(got, [255, 255, 0, 0] * 2)

    def test_circle_area(self):
        got = alpha(svg('<circle cx="2" cy="2" r="2" fill="#000000"/>'), 64, 64)
        self.assertAlmostEqual(sum(got) / 255, 3.14159 * 32 * 32, delta=8)

    def test_arc_and_curve_match_the_circle(self):
        circle = alpha(svg('<circle cx="2" cy="2" r="2" fill="#000000"/>'), 32, 32)
        k = 2 * 0.5522847
        arcs = '<path fill="#000000" d="M0 2A2 2 0 0 1 4 2A2 2 0 0 1 0 2Z"/>'
        curves = (f'<path fill="#000000" d="M0 2C0 {2 - k} {2 - k} 0 2 0C{2 + k} 0 4 {2 - k} 4 2'
                  f'C4 {2 + k} {2 + k} 4 2 4C{2 - k} 4 0 {2 + k} 0 2Z"/>')
        self.assertEqual(circle, alpha(svg(arcs), 32, 32))
        self.assertLessEqual(max(abs(a - b) for a, b in zip(circle, alpha(svg(curves), 32, 32))), 4)

    def test_holes(self):
        path = '<path fill="#000000" {} d="M0 0H4V4H0ZM1 1H3V3H1Z"/>'
        self.assertEqual(sum(alpha(svg(path.format("")), 4, 4)), 16 * 255)
        self.assertEqual(sum(alpha(svg(path.format('fill-rule="evenodd"')), 4, 4)), 12 * 255)

    def test_relative_commands_and_drawing_after_close(self):
        a = alpha(svg('<path fill="#000000" d="M1 1h1v1h-1zl0 2h1v-1z"/>'), 4, 4)
        b = alpha(svg('<path fill="#000000" d="M1 1H2V2H1ZM1 1L1 3H2V2Z"/>'), 4, 4)
        self.assertEqual(a, b)

    def test_rejected_artwork(self):
        rect = '<rect width="1" height="1" fill="#000000"/>'
        cases = {
            "cut off": svg(rect)[:-8],
            "empty": svg(""),
            "script": svg("<script>x</script>" + rect),
            "outside file": svg('<image href="http://example.com/a.png"/>'),
            "stroke": svg('<rect width="1" height="1" fill="#000000" stroke="#000000"/>'),
            "transform": svg(f'<g transform="scale(2)">{rect}</g>'),
            "no fill": svg('<rect width="1" height="1"/>'),
            "colour name": svg('<rect width="1" height="1" fill="red"/>'),
            "not a number": svg('<rect width="nan" height="1" fill="#000000"/>'),
            "huge number": svg('<rect width="1e9" height="1" fill="#000000"/>'),
            "negative size": svg('<rect width="-1" height="1" fill="#000000"/>'),
            "path without M": svg('<path d="L1 1" fill="#000000"/>'),
            "path command": svg('<path d="M0 0Q1 1 2 2" fill="#000000"/>'),
            "path cut off": svg('<path d="M0 0L1" fill="#000000"/>'),
            "arc flag": svg('<path d="M0 0A1 1 0 2 1 2 2" fill="#000000"/>'),
            "view box": svg(rect, "0 0 0 4"),
            "too deep": svg("<g>" * 20 + rect + "</g>" * 20),
            "too many shapes": svg(rect * (sr.MAX_SHAPES + 1)),
            "too large": svg(rect + " " * sr.MAX_SOURCE_BYTES),
            "entities": b'<!DOCTYPE svg [<!ENTITY a "b">]>' + svg(rect),
        }
        for name, source in cases.items():
            with self.subTest(name), self.assertRaises(sr.SvgError):
                sr.parse_svg(source)

    def test_picture_size_limit(self):
        drawing = sr.parse_svg(svg('<rect width="1" height="1" fill="#000000"/>'))
        for size in ((0, 1), (1, sr.MAX_SIDE + 1)):
            with self.assertRaises(sr.SvgError):
                sr.render(drawing, *size)


class Encoding(unittest.TestCase):
    PIXELS = bytes((255, 153, 51, 255, 255, 153, 51, 0, 255, 153, 51, 128))

    def encode(self, kind: str) -> bytes:
        return ca.encode(self.PIXELS, {"format": kind, "width": 3, "height": 1}, (0, 0, 0))

    def test_formats(self):
        self.assertEqual(self.encode("mono1"), bytes((0b10100000,)))
        self.assertEqual(self.encode("rgb565")[:4], bytes((0xC6, 0xFC, 0, 0)))
        self.assertEqual(self.encode("xrgb8888"), bytes((51, 153, 255, 255, 0, 0, 0, 255, 26, 77, 128, 255)))
        self.assertEqual(self.encode("lvgl_a8"), bytes((255, 0, 128)))
        got = self.encode("lvgl_i8")
        self.assertEqual(len(got), 256 * 4 + 3)
        self.assertEqual([got[4 * i:4 * i + 4] for i in got[1024:]],
                         [bytes((51, 153, 255, 255)), bytes(4), bytes((51, 153, 255, 128))])

    def test_shape_with_two_colours_is_rejected(self):
        with self.assertRaisesRegex(va.AssetError, "must have one colour"):
            ca.encode(bytes((255, 0, 0, 255, 0, 255, 0, 255)), {"format": "lvgl_a8", "width": 2, "height": 1},
                      (0, 0, 0))

    def test_rare_colours_become_the_nearest_frequent_one(self):
        greys = b"".join(bytes((i, i, i, 255)) * 2 for i in range(256))
        got = ca.encode(greys + bytes((200, 201, 200, 255)), {"format": "lvgl_i8", "width": 513, "height": 1},
                        (0, 0, 0))
        self.assertEqual(got[4 * got[-1]:4 * got[-1] + 4], bytes((200, 200, 200, 255)))


class Manifest(unittest.TestCase):
    def setUp(self):
        self.dir = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, self.dir)
        shutil.copytree(va.ASSETS_DIR, self.dir / "assets")
        self.path = self.dir / "assets" / "asset-manifest.json"
        self.data = json.loads(self.path.read_text(encoding="utf-8"))
        self.tokens = gt.load_themes(gt.THEMES_DIR)

    def compile(self, tier: int = 3):
        self.path.write_text(json.dumps(self.data), encoding="utf-8")
        return ca.compile_images(self.path, self.tokens, tier)

    def test_repository_files_are_valid_and_repeatable(self):
        self.assertEqual(self.compile(), ca.compile_images(va.MANIFEST, self.tokens, 3))

    def test_known_output(self):
        # Another value means that every machine now draws different pixels. Change it only on purpose.
        digest = hashlib.sha256()
        for name, text in sorted(self.compile().items()):
            digest.update(name.encode() + text.encode())
        self.assertEqual(digest.hexdigest(), "c43016b404191673832fbb789c456378544f758e305bf4dfb15d1f82666f8350")

    def test_tiers(self):
        tier1, tier2 = self.compile(1), self.compile(2)
        self.assertLess(set(tier1), set(tier2))
        self.assertFalse([n for n in tier1 if "lvgl" in n])
        self.assertNotIn("lvgl", tier1["bharat/ui/images.h"])
        self.data["assets"][0]["outputs"][0]["tier"] = 0
        with self.assertRaisesRegex(va.AssetError, "tier 0 has no pictures"):
            self.compile()

    def test_windows_line_ends_do_not_count(self):
        logo = self.dir / "assets" / self.data["assets"][0]["source"]
        # A Windows checkout may already have CRLF; start from LF so the swap below cannot make CR CR LF.
        unix = logo.read_bytes().replace(b"\r\n", b"\n")
        logo.write_bytes(unix)
        expected = self.compile()
        logo.write_bytes(unix.replace(b"\n", b"\r\n"))
        self.assertEqual(self.compile(), expected)

    def test_rejected_lists(self):
        def output(data):
            return data["assets"][0]["outputs"][0]

        cases = {
            "sha256 is now": lambda d: d["assets"][0].update(sha256="0" * 64),
            "licence 'none'": lambda d: d["assets"][0].update(licence="none"),
            "id must be": lambda d: d["assets"][0].update(id="Logo-1"),
            "id is used twice": lambda d: d["assets"][1].update(id=d["assets"][0]["id"]),
            "must be an SVG below": lambda d: d["assets"][0].update(source="../outside.svg"),
            "does not exist": lambda d: d["assets"][0].update(source="branding/none.svg"),
            "not in the asset list": lambda d: d["assets"].pop(),
            "unknown extra": lambda d: d["assets"][0].update(extra=1),
            "width and height": lambda d: output(d).update(width=100000),
            "listed twice": lambda d: d["assets"][0]["outputs"].append(output(d)),
            "max_bytes is 31": lambda d: output(d).update(max_bytes=31),
            "tier 1: pictures have": lambda d: d["tier_max_bytes"].update({"1": 100}),
            "LVGL starts at tier 2": lambda d: output(d).update(format="lvgl_a8"),
            "background is for": lambda d: output(d).update(format="rgb565"),
            "does not use": lambda d: output(d).update(recolor={"#123456": "#000000"}),
        }
        original = json.dumps(self.data)
        for message, change in cases.items():
            self.data = json.loads(original)
            change(self.data)
            with self.subTest(message), self.assertRaisesRegex(va.AssetError, message):
                self.compile()

    def test_command_reports_errors_and_deletes_old_pictures(self):
        out = self.dir / "out"
        out.mkdir()
        (out / "bh_image_old.c").write_text("old")
        args = ["images", "--tier", "1", "--output-dir", str(out), "--manifest", str(self.path)]
        self.assertEqual(ca.main(args), 0)
        self.assertFalse((out / "bh_image_old.c").exists())
        before = {p: p.stat().st_mtime_ns for p in out.glob("*.c")}
        self.assertEqual(ca.main(args), 0)
        self.assertEqual(before, {p: p.stat().st_mtime_ns for p in out.glob("*.c")})
        self.path.write_text("{")
        with contextlib.redirect_stderr(io.StringIO()) as err:
            self.assertEqual(ca.main(args), 1)
        self.assertIn("[FAIL]", err.getvalue())


class Theme(unittest.TestCase):
    def load(self, name: str, change) -> dict:
        with tempfile.TemporaryDirectory() as directory:
            themes = Path(directory) / "themes"
            shutil.copytree(gt.THEMES_DIR, themes)
            path = themes / f"{name}.json"
            data = json.loads(path.read_text(encoding="utf-8"))
            change(data)
            path.write_text(json.dumps(data), encoding="utf-8")
            return gt.load_themes(themes)

    def test_header(self):
        header = gt.theme_header(self.load("dark", lambda d: None))
        self.assertIn("#define BH_THEME_COLOR_PRIMARY 0x19B9A6u\n", header)
        self.assertIn("#define BH_THEME_HIGH_CONTRAST_COLOR_BACKGROUND 0x000000u\n", header)

    def test_rejected_themes(self):
        cases = {
            # The brand green is for areas. As text on navy it is too dark.
            "dark.text_success: contrast": ("dark", lambda d: d["colors"].update(text_success="#138808")),
            "needs 7.0": ("high-contrast", lambda d: d["colors"].update(text_dim="#777777")),
            "only #000000": ("monochrome", lambda d: d["colors"].update(accent="#FF0000")),
            "colour must look like": ("light", lambda d: d["colors"].update(primary="orange")),
            "accent missing": ("light", lambda d: d["colors"].pop("accent")),
            "no quotes": ("tokens", lambda d: d.update(tagline='a"b')),
            "size_px": ("tokens", lambda d: d["text_styles"]["body"].update(size_px=2)),
        }
        for message, (name, change) in cases.items():
            with self.subTest(message), self.assertRaisesRegex(ValueError, message):
                self.load(name, change)

    def test_missing_theme(self):
        with tempfile.TemporaryDirectory() as directory:
            themes = Path(directory) / "themes"
            shutil.copytree(gt.THEMES_DIR, themes)
            (themes / "light.json").unlink()
            with self.assertRaisesRegex(va.AssetError, "themes: expected"):
                gt.load_themes(themes)


if __name__ == "__main__":
    unittest.main()
