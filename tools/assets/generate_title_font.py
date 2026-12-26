#!/usr/bin/env python3
"""Make a small table of ASCII letters from a font of LVGL.

The display broker writes the titles of windows. It is a freestanding program that does not
link LVGL, so it gets the letters alone: 4 bits for each pixel, without gaps between rows.
"""
import argparse
import re
import sys
from pathlib import Path

FIRST, LAST = 32, 126
FIELDS = ("bitmap_index", "adv_w", "box_w", "box_h", "ofs_x", "ofs_y")


def body(source: str, name: str) -> str:
    match = re.search(re.escape(name) + r"\[\] = \{(.*?)\n\};", source, re.S)
    if match is None:
        raise ValueError(f"no table {name}")
    return re.sub(r"/\*.*?\*/", "", match.group(1), flags=re.S)


def number(source: str, field: str) -> int:
    match = re.search(rf"\.{field} = (\d+)", source)
    if match is None:
        raise ValueError(f"no field {field}")
    return int(match.group(1))


def font_header(source: str) -> str:
    if number(source, "bpp") != 4 or number(source, "bitmap_format") != 0:
        raise ValueError("needs a font with 4 bits for each pixel, not compressed")
    if number(source, "range_start") != FIRST or number(source, "range_length") <= LAST - FIRST:
        raise ValueError("the first letters of the font must be ASCII")
    bitmap = [int(value, 0) for value in re.findall(r"0x[0-9a-fA-F]+", body(source, "glyph_bitmap"))]
    entries = re.findall(r"\{([^{}]*)\}", body(source, "glyph_dsc"))
    first = number(source, "glyph_id_start")
    glyphs = []
    for entry in entries[first:first + LAST - FIRST + 1]:
        glyphs.append([int(re.search(rf"\.{field} = (-?\d+)", entry).group(1)) for field in FIELDS])
    if len(glyphs) != LAST - FIRST + 1:
        raise ValueError("letters are missing")
    used = max(start + (width * height + 1) // 2 for start, _, width, height, _, _ in glyphs)
    if used > len(bitmap):
        raise ValueError("the bitmap is too short")
    line_height, base_line = number(source, "line_height"), number(source, "base_line")
    lines = ["/* Made by tools/assets/generate_title_font.py. Do not edit. */",
             "#ifndef BHARAT_UI_TITLE_FONT_H", "#define BHARAT_UI_TITLE_FONT_H", "#include <stdint.h>", "",
             f"#define BH_TITLE_FONT_FIRST {FIRST}u", f"#define BH_TITLE_FONT_LAST {LAST}u",
             f"#define BH_TITLE_FONT_HEIGHT {line_height}", f"#define BH_TITLE_FONT_BASE_LINE {base_line}", "",
             "/* advance: 1/16 pixel. left, bottom: from the pen on the base line to the box. */",
             "typedef struct {", "    uint16_t bitmap, advance;", "    uint8_t width, height;",
             "    int8_t left, bottom;", "} bh_title_glyph_t;", "",
             "static const bh_title_glyph_t bh_title_glyphs[] = {"]
    lines += ["    {" + ", ".join(map(str, glyph)) + "}," for glyph in glyphs]
    lines += ["};", "", "static const uint8_t bh_title_bitmap[] = {"]
    lines += ["    " + " ".join(f"0x{value:02x}," for value in bitmap[at:min(at + 16, used)])
              for at in range(0, used, 16)]
    return "\n".join(lines + ["};", "", "#endif", ""])


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--font", type=Path, required=True, help="a lv_font_*.c of LVGL")
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    try:
        header = font_header(args.font.read_text(encoding="utf-8"))
    except (OSError, ValueError) as error:
        print(f"{args.font}: {error}", file=sys.stderr)
        return 1
    # Untouched when nothing changed, so that nothing is built again
    if not args.output.is_file() or args.output.read_text(encoding="utf-8") != header:
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(header, encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
