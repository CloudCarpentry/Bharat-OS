"""The letters for the titles of windows."""

import re
import sys
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO / "tools/assets"))
import generate_title_font as tf  # noqa: E402

FONT = REPO / "third_party/lvgl/upstream/src/font/lv_font_montserrat_14.c"


class TitleFont(unittest.TestCase):
    def test_every_letter_stays_inside_the_tables(self):
        header = tf.font_header(FONT.read_text(encoding="utf-8"))
        glyphs = [tuple(map(int, match)) for match in re.findall(
            r"\{(\d+), (\d+), (\d+), (\d+), (-?\d+), (-?\d+)\},", header)]
        bitmap = re.findall(r"0x[0-9a-f]{2},", header)
        height = int(re.search(r"FONT_HEIGHT (\d+)", header)[1])
        base_line = int(re.search(r"BASE_LINE (\d+)", header)[1])
        self.assertEqual(len(glyphs), 95)
        for start, advance, width, rows, _, bottom in glyphs:
            self.assertLessEqual(start + (width * rows + 1) // 2, len(bitmap))
            self.assertGreater(advance, 0)
            self.assertGreaterEqual(bottom, -base_line)
            self.assertLessEqual(base_line + bottom + rows, height)

    def test_other_fonts_are_refused(self):
        source = FONT.read_text(encoding="utf-8")
        for old, new in ((".bpp = 4", ".bpp = 2"), (".range_start = 32", ".range_start = 48"),
                         ("glyph_bitmap[]", "other[]")):
            self.assertIn(old, source)
            with self.assertRaises(ValueError):
                tf.font_header(source.replace(old, new))


if __name__ == "__main__":
    unittest.main()
