#!/usr/bin/env python3
"""Checks the themes in delivery/assets/themes and makes the C header with their colours."""

from __future__ import annotations

import re
import sys
from pathlib import Path
from typing import Any, Dict

sys.path.insert(0, str(Path(__file__).resolve().parent))
import rasterize_svg as svg_raster  # noqa: E402
from validate_assets import ASSETS_DIR, COLORS, check_keys, is_count, load_json, require  # noqa: E402

THEMES_DIR = ASSETS_DIR / "themes"
THEMES = ("dark", "light", "high-contrast", "monochrome")
DEFAULT_THEME = "dark"
TEXT_COLORS = ("text", "text_dim", "text_success", "error")
TEXT_STYLES = ("title", "heading", "body", "caption")
MIN_CONTRAST = {"dark": 4.5, "light": 4.5, "high-contrast": 7.0, "monochrome": 7.0}  # WCAG 2 levels AA and AAA


def contrast(a: svg_raster.Color, b: svg_raster.Color) -> float:
    def luminance(color: svg_raster.Color) -> float:
        parts = [c / 255 for c in color]
        r, g, b_ = (p / 12.92 if p <= 0.04045 else ((p + 0.055) / 1.055) ** 2.4 for p in parts)
        return 0.2126 * r + 0.7152 * g + 0.0722 * b_

    high, low = sorted((luminance(a), luminance(b)), reverse=True)
    return (high + 0.05) / (low + 0.05)


def load_themes(directory: Path) -> Dict[str, Any]:
    """The shared values of tokens.json, and under "themes" the colours of each theme."""
    tokens = load_json(directory / "tokens.json")
    check_keys("tokens", tokens, ("schema_version", "brand_name", "tagline", "text_styles"))
    for key in ("brand_name", "tagline"):
        require(isinstance(tokens[key], str) and re.fullmatch(r"[ -~]{1,64}", tokens[key]) is not None
                and not set(tokens[key]) & set('"\\'), f"{key}: 1 to 64 plain ASCII characters, no quotes")
    check_keys("text_styles", tokens["text_styles"], TEXT_STYLES)
    for name, style in tokens["text_styles"].items():
        check_keys(f"text_styles.{name}", style, ("size_px", "weight"))
        require(is_count(style["size_px"], 8, 96), f"text_styles.{name}: size_px must be 8 to 96")
        require(style["weight"] in (400, 700), f"text_styles.{name}: weight must be 400 or 700")
    found = {p.stem for p in directory.glob("*.json")} - {"tokens"}
    require(found == set(THEMES), f"themes: expected {', '.join(THEMES)}, found {', '.join(sorted(found))}")
    return {**tokens, "themes": {name: load_colors(directory / f"{name}.json") for name in THEMES}}


def load_colors(path: Path) -> Dict[str, svg_raster.Color]:
    data = load_json(path)
    check_keys(path.stem, data, ("schema_version", "colors"))
    check_keys(f"{path.stem} colors", data["colors"], COLORS)
    colors = {}
    for name, value in data["colors"].items():
        require(isinstance(value, str), f"{path.stem}.{name}: must be text")
        colors[name] = svg_raster.parse_color(value)
    pairs = [(text, back) for text in TEXT_COLORS for back in ("background", "surface")] + [("on_primary", "primary")]
    for text, back in pairs:
        ratio, needed = contrast(colors[text], colors[back]), MIN_CONTRAST[path.stem]
        require(ratio >= needed, f"{path.stem}.{text}: contrast on {back} is {ratio:.2f}, needs {needed}")
    if path.stem == "monochrome":
        require(set(colors.values()) <= {(0, 0, 0), (255, 255, 255)}, "monochrome: only #000000 and #FFFFFF")
    return colors


def theme_header(tokens: Dict[str, Any]) -> str:
    lines = ["/* SPDX-License-Identifier: MIT */", "/* Made by tools/assets/generate_theme.py. Do not edit. */",
             "#ifndef BHARAT_UI_THEME_TOKENS_H", "#define BHARAT_UI_THEME_TOKENS_H", "",
             f'#define BH_THEME_BRAND_NAME "{tokens["brand_name"]}"', f'#define BH_THEME_TAGLINE "{tokens["tagline"]}"']
    for theme, colors in tokens["themes"].items():
        # The default theme has no name in its macros.
        prefix = "BH_THEME_COLOR" if theme == DEFAULT_THEME else f"BH_THEME_{theme.upper().replace('-', '_')}_COLOR"
        lines.append("")
        lines += [f"#define {prefix}_{name.upper()} 0x{bytes(colors[name]).hex().upper()}u" for name in COLORS]
    lines.append("")
    for name in TEXT_STYLES:
        style = tokens["text_styles"][name]
        lines.append(f"#define BH_THEME_TEXT_{name.upper()}_PX {style['size_px']}u")
        lines.append(f"#define BH_THEME_TEXT_{name.upper()}_WEIGHT {style['weight']}u")
    return "\n".join(lines) + "\n\n#endif /* BHARAT_UI_THEME_TOKENS_H */\n"
