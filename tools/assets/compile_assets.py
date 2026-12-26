#!/usr/bin/env python3
"""Turns the artwork and colours in delivery/assets into C sources, at build time.

    compile_assets.py check                               verify the files, write nothing
    compile_assets.py theme --output theme_tokens.h       colours and text styles
    compile_assets.py images --tier 2 --output-dir DIR    pictures for one display tier

Tier 0 (headless) has no pictures. A higher tier also gets the pictures of the lower ones.
Every problem in the input is an error and stops the build.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import re
import sys
from pathlib import Path
from typing import Any, Dict, List, Tuple

sys.path.insert(0, str(Path(__file__).resolve().parent))
import svg_raster  # noqa: E402

REPO_ROOT = Path(__file__).resolve().parents[2]
ASSETS_DIR = REPO_ROOT / "delivery" / "assets"
MANIFEST = ASSETS_DIR / "asset-manifest.json"
TOKENS = ASSETS_DIR / "themes" / "tokens.json"

COLORS = ("background", "surface", "primary", "accent", "text", "text_dim", "text_success", "error")
TEXT_COLORS = ("text", "text_dim", "text_success", "error")
TEXT_STYLES = ("title", "heading", "body", "caption")
MIN_CONTRAST = 4.5  # WCAG 2 level AA for normal text
FORMATS = ("mono1", "rgb565", "xrgb8888", "lvgl")
MONO_THRESHOLD = 128
GENERATED = "/* SPDX-License-Identifier: {} */\n/* Made by tools/assets/compile_assets.py. Do not edit. */\n"


class AssetError(ValueError):
    pass


def require(condition: bool, message: str) -> None:
    if not condition:
        raise AssetError(message)


def load_json(path: Path) -> Any:
    def unique(pairs: List[Tuple[str, Any]]) -> Dict[str, Any]:
        result = dict(pairs)
        require(len(result) == len(pairs), f"{path.name}: a key is used twice in one object")
        return result

    try:
        data = json.loads(path.read_text(encoding="utf-8"), object_pairs_hook=unique)
    except (OSError, ValueError) as error:
        raise AssetError(f"{path}: {error}") from None
    require(isinstance(data, dict) and data.get("schema_version") == 1, f"{path.name}: schema_version must be 1")
    return data


def check_keys(what: str, data: Any, required: Tuple[str, ...], optional: Tuple[str, ...] = ()) -> None:
    require(isinstance(data, dict), f"{what}: must be an object")
    missing = [k for k in required if k not in data]
    unknown = [k for k in data if k not in required + optional]
    require(not missing, f"{what}: {', '.join(missing)} missing")
    require(not unknown, f"{what}: unknown {', '.join(unknown)}")


def is_count(value: Any, low: int, high: int) -> bool:
    return type(value) is int and low <= value <= high


# Colours and text styles


def contrast(a: svg_raster.Color, b: svg_raster.Color) -> float:
    def luminance(color: svg_raster.Color) -> float:
        parts = [c / 255 for c in color]
        r, g, b_ = (p / 12.92 if p <= 0.04045 else ((p + 0.055) / 1.055) ** 2.4 for p in parts)
        return 0.2126 * r + 0.7152 * g + 0.0722 * b_

    high, low = sorted((luminance(a), luminance(b)), reverse=True)
    return (high + 0.05) / (low + 0.05)


def load_tokens(path: Path) -> Dict[str, Any]:
    tokens = load_json(path)
    check_keys("tokens", tokens, ("schema_version", "brand_name", "tagline", "colors", "text_styles"))
    for key in ("brand_name", "tagline"):
        require(isinstance(tokens[key], str) and re.fullmatch(r'[ -~]{1,64}', tokens[key]) is not None
                and not set(tokens[key]) & set('"\\'), f"{key}: 1 to 64 plain ASCII characters, no quotes")
    check_keys("colors", tokens["colors"], COLORS)
    colors = {}
    for name, value in tokens["colors"].items():
        require(isinstance(value, str), f"colors.{name}: must be text")
        colors[name] = svg_raster.parse_color(value)
    for name in TEXT_COLORS:
        ratio = contrast(colors[name], colors["background"])
        require(ratio >= MIN_CONTRAST, f"colors.{name}: contrast on the background is {ratio:.2f}, needs {MIN_CONTRAST}")
    check_keys("text_styles", tokens["text_styles"], TEXT_STYLES)
    for name, style in tokens["text_styles"].items():
        check_keys(f"text_styles.{name}", style, ("size_px", "weight"))
        require(is_count(style["size_px"], 8, 96), f"text_styles.{name}: size_px must be 8 to 96")
        require(style["weight"] in (400, 700), f"text_styles.{name}: weight must be 400 or 700")
    return {**tokens, "colors": colors}


def theme_header(tokens: Dict[str, Any]) -> str:
    lines = [GENERATED.format("MIT") + "#ifndef BHARAT_UI_THEME_TOKENS_H\n#define BHARAT_UI_THEME_TOKENS_H\n",
             f'#define BH_THEME_BRAND_NAME "{tokens["brand_name"]}"',
             f'#define BH_THEME_TAGLINE "{tokens["tagline"]}"', ""]
    for name in COLORS:
        lines.append(f"#define BH_THEME_COLOR_{name.upper()} 0x{bytes(tokens['colors'][name]).hex().upper()}u")
    lines.append("")
    for name in TEXT_STYLES:
        style = tokens["text_styles"][name]
        lines.append(f"#define BH_THEME_TEXT_{name.upper()}_PX {style['size_px']}u")
        lines.append(f"#define BH_THEME_TEXT_{name.upper()}_WEIGHT {style['weight']}u")
    return "\n".join(lines) + "\n\n#endif /* BHARAT_UI_THEME_TOKENS_H */\n"


# Pictures


def image_size(output: Dict[str, Any]) -> Tuple[int, int]:
    """Bytes per row and in total."""
    width = output["width"]
    stride = {"mono1": (width + 7) // 8, "rgb565": width * 2, "xrgb8888": width * 4, "lvgl": width * 4}[output["format"]]
    return stride, stride * output["height"]


def image_name(asset: Dict[str, Any], output: Dict[str, Any]) -> str:
    return f"bh_image_{asset['id']}_{output['width']}x{output['height']}_{output['format']}"


def load_manifest(path: Path) -> Dict[str, Any]:
    root = path.resolve().parent
    manifest = load_json(path)
    check_keys("asset list", manifest, ("schema_version", "licences", "tier_max_bytes", "assets"))
    for name, licence in manifest["licences"].items():
        check_keys(f"licence {name}", licence, ("url", "attribution"))
    budgets = manifest["tier_max_bytes"]
    check_keys("tier_max_bytes", budgets, ("1", "2", "3"))
    require(all(is_count(b, 0, 1 << 26) for b in budgets.values()), "tier_max_bytes: must be whole numbers")
    require(isinstance(manifest["assets"], list) and manifest["assets"], "assets: must be a list with entries")

    ids, names, sources = set(), set(), set()
    used = {tier: 0 for tier in (1, 2, 3)}
    for asset in manifest["assets"]:
        check_keys("asset", asset, ("id", "source", "sha256", "licence", "outputs"))
        what = f"asset {asset['id']}"
        require(isinstance(asset["id"], str) and re.fullmatch(r"[a-z][a-z0-9_]{0,31}", asset["id"]) is not None,
                f"{what}: id must be lower case letters, digits and _")
        require(asset["id"] not in ids, f"{what}: id is used twice")
        ids.add(asset["id"])
        require(asset["licence"] in manifest["licences"], f"{what}: licence {asset['licence']!r} is not in the list")
        source = (root / str(asset["source"])).resolve()
        require(root in source.parents and source.suffix == ".svg", f"{what}: source must be an SVG below {root.name}/")
        require(source.is_file(), f"{what}: {asset['source']} does not exist")
        sources.add(source)
        # Git may change line ends on Windows, so they do not count.
        digest = hashlib.sha256(source.read_bytes().replace(b"\r\n", b"\n")).hexdigest()
        require(digest == asset["sha256"], f"{what}: the file changed, its sha256 is now {digest}")
        require(isinstance(asset["outputs"], list) and asset["outputs"], f"{what}: outputs must be a list with entries")
        for output in asset["outputs"]:
            check_keys(f"{what} output", output, ("tier", "format", "width", "height", "max_bytes"),
                       ("background", "recolor"))
            require(output["format"] in FORMATS, f"{what}: format must be one of {', '.join(FORMATS)}")
            require(is_count(output["width"], 1, svg_raster.MAX_SIDE) and is_count(output["height"], 1, svg_raster.MAX_SIDE),
                    f"{what}: width and height must be 1 to {svg_raster.MAX_SIDE}")
            name = image_name(asset, output)
            require(name not in names, f"{name}: listed twice")
            names.add(name)
            require(is_count(output["tier"], 1, 3), f"{name}: tier must be 1, 2 or 3; tier 0 has no pictures")
            require(output["format"] != "lvgl" or output["tier"] >= 2, f"{name}: LVGL starts at tier 2")
            opaque = output["format"] in ("rgb565", "xrgb8888")
            require(opaque == ("background" in output), f"{name}: background is for rgb565 and xrgb8888, which need it")
            require(output.get("background", "background") in COLORS, f"{name}: background must name a colour")
            require(isinstance(output.get("recolor", {}), dict), f"{name}: recolor must be an object")
            size = image_size(output)[1]
            require(is_count(output["max_bytes"], 1, 1 << 26), f"{name}: max_bytes must be a whole number")
            require(size <= output["max_bytes"], f"{name}: has {size} bytes, max_bytes is {output['max_bytes']}")
            for tier in range(output["tier"], 4):
                used[tier] += size
    for tier, size in used.items():
        require(size <= budgets[str(tier)], f"tier {tier}: pictures have {size} bytes, the limit is {budgets[str(tier)]}")
    unlisted = sorted(p.relative_to(root).as_posix() for p in (root / "branding" / "logos").glob("*.svg")
                      if p.resolve() not in sources)
    require(not unlisted, f"not in the asset list: {', '.join(unlisted)}")
    return manifest


def encode(rgba: bytes, output: Dict[str, Any], background: svg_raster.Color) -> bytes:
    kind, width = output["format"], output["width"]
    out = bytearray()
    if kind == "mono1":
        stride = image_size(output)[0]
        for y in range(output["height"]):
            row = bytearray(stride)
            for x in range(width):
                if rgba[(y * width + x) * 4 + 3] >= MONO_THRESHOLD:
                    row[x // 8] |= 0x80 >> (x % 8)
            out += row
        return bytes(out)
    for i in range(0, len(rgba), 4):
        r, g, b, a = rgba[i:i + 4]
        if kind == "lvgl":
            out += bytes((b, g, r, a))
            continue
        r, g, b = ((c * a + back * (255 - a) + 127) // 255 for c, back in zip((r, g, b), background))
        if kind == "xrgb8888":
            out += bytes((b, g, r, 0xFF))
        else:
            value = (r * 31 + 127) // 255 << 11 | (g * 63 + 127) // 255 << 5 | (b * 31 + 127) // 255
            out += value.to_bytes(2, "little")
    return bytes(out)


def image_source(name: str, licence: str, attribution: str, output: Dict[str, Any], data: bytes) -> str:
    stride, size = image_size(output)
    require(len(data) == size, f"{name}: made {len(data)} bytes instead of {size}")
    rows = "\n".join("    " + " ".join(f"0x{b:02X}," for b in data[i:i + 16]) for i in range(0, size, 16))
    text = GENERATED.format(licence) + f"/* {attribution} */\n#include \"bharat/ui/images.h\"\n\n"
    text += f"static const uint8_t g_pixels[{size}] __attribute__((aligned(4))) = {{\n{rows}\n}};\n\n"
    if output["format"] == "lvgl":
        return text + (
            f"const lv_image_dsc_t {name} = {{\n    .header.magic = LV_IMAGE_HEADER_MAGIC,\n"
            f"    .header.cf = LV_COLOR_FORMAT_ARGB8888,\n    .header.w = {output['width']},\n"
            f"    .header.h = {output['height']},\n    .header.stride = {stride},\n"
            "    .data_size = sizeof(g_pixels),\n    .data = g_pixels,\n};\n")
    return text + (
        f"const bh_ui_image_t {name} = {{\n    .format = BH_UI_IMAGE_{output['format'].upper()},\n"
        f"    .width = {output['width']},\n    .height = {output['height']},\n    .stride_bytes = {stride},\n"
        "    .size_bytes = sizeof(g_pixels),\n    .pixels = g_pixels,\n};\n")


def compile_images(manifest_path: Path, tokens: Dict[str, Any], tier: int) -> Dict[str, str]:
    """File names and contents of everything that the tier needs."""
    root = manifest_path.resolve().parent
    manifest = load_manifest(manifest_path)
    files: Dict[str, str] = {}
    declarations: Dict[bool, List[str]] = {False: [], True: []}
    for asset in manifest["assets"]:
        drawing = None
        for output in asset["outputs"]:
            if output["tier"] > tier:
                continue
            name = image_name(asset, output)
            try:
                if drawing is None:
                    drawing = svg_raster.parse_svg((root / asset["source"]).read_bytes())
                recolor = {svg_raster.parse_color(k): svg_raster.parse_color(v)
                           for k, v in output.get("recolor", {}).items()}
                unknown = set(recolor) - {s.color for s in drawing.shapes}
                require(not unknown, "recolor names a colour that the drawing does not use")
                rgba = svg_raster.render(drawing, output["width"], output["height"], recolor)
            except ValueError as error:
                raise AssetError(f"{name}: {error}") from None
            data = encode(rgba, output, tokens["colors"][output.get("background", "background")])
            files[f"{name}.c"] = image_source(name, asset["licence"],
                                              manifest["licences"][asset["licence"]]["attribution"], output, data)
            lvgl = output["format"] == "lvgl"
            declarations[lvgl].append(f"extern const {'lv_image_dsc_t' if lvgl else 'bh_ui_image_t'} {name};")
    header = GENERATED.format("MIT") + "#ifndef BHARAT_UI_IMAGES_H\n#define BHARAT_UI_IMAGES_H\n\n#include \"bharat/ui/image.h\"\n"
    if declarations[True]:
        header += "#include \"lvgl.h\"\n"
    header += "\n" + "\n".join(declarations[False] + declarations[True]) + "\n\n#endif /* BHARAT_UI_IMAGES_H */\n"
    files["bharat/ui/images.h"] = header
    return files


def write_if_changed(path: Path, text: str) -> None:
    data = text.encode("utf-8")
    if not path.is_file() or path.read_bytes() != data:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)


def main(argv: List[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("command", choices=("check", "theme", "images"))
    parser.add_argument("--manifest", type=Path, default=MANIFEST)
    parser.add_argument("--tokens", type=Path, default=TOKENS)
    parser.add_argument("--output", type=Path, help="header that 'theme' writes")
    parser.add_argument("--output-dir", type=Path, help="directory that 'images' owns: old pictures in it are deleted")
    parser.add_argument("--tier", type=int, choices=(1, 2, 3))
    args = parser.parse_args(argv)
    try:
        tokens = load_tokens(args.tokens)
        if args.command == "theme":
            require(args.output is not None, "theme needs --output")
            write_if_changed(args.output, theme_header(tokens))
        elif args.command == "images":
            require(args.output_dir is not None and args.tier is not None, "images needs --output-dir and --tier")
            files = compile_images(args.manifest, tokens, args.tier)
            for old in args.output_dir.glob("bh_image_*.c"):
                if old.name not in files:
                    old.unlink()
            for name, text in files.items():
                write_if_changed(args.output_dir / name, text)
        else:
            files = compile_images(args.manifest, tokens, 3)
            print(f"[PASS] {len(files) - 1} pictures, the asset list and the theme are valid.")
    except (AssetError, svg_raster.SvgError) as error:
        print(f"[FAIL] {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
