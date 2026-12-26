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
import sys
from pathlib import Path
from typing import Any, Dict, List

sys.path.insert(0, str(Path(__file__).resolve().parent))
import rasterize_svg as svg_raster  # noqa: E402
from generate_theme import THEMES_DIR, load_themes, theme_header  # noqa: E402
from quantize import encode  # noqa: E402
from validate_assets import LVGL_FORMATS, MANIFEST, AssetError, image_name, image_size, load_manifest, require  # noqa: E402

GENERATED = "/* SPDX-License-Identifier: {} */\n/* Made by tools/assets/compile_assets.py. Do not edit. */\n"


def image_source(name: str, licence: str, attribution: str, output: Dict[str, Any], data: bytes) -> str:
    stride, size = image_size(output)
    require(len(data) == size, f"{name}: made {len(data)} bytes instead of {size}")
    rows = "\n".join("    " + " ".join(f"0x{b:02X}," for b in data[i:i + 16]) for i in range(0, size, 16))
    text = GENERATED.format(licence) + f"/* {attribution} */\n#include \"bharat/ui/images.h\"\n\n"
    text += f"static const uint8_t g_pixels[{size}] __attribute__((aligned(4))) = {{\n{rows}\n}};\n\n"
    if output["format"] in LVGL_FORMATS:
        return text + (
            f"const lv_image_dsc_t {name} = {{\n    .header.magic = LV_IMAGE_HEADER_MAGIC,\n"
            f"    .header.cf = LV_COLOR_FORMAT_{output['format'][5:].upper()},\n    .header.w = {output['width']},\n"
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
                data = encode(rgba, output, tokens["themes"]["dark"][output.get("background", "background")])
            except ValueError as error:
                raise AssetError(f"{name}: {error}") from None
            files[f"{name}.c"] = image_source(name, asset["licence"],
                                              manifest["licences"][asset["licence"]]["attribution"], output, data)
            lvgl = output["format"] in LVGL_FORMATS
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
    parser.add_argument("--themes", type=Path, default=THEMES_DIR, help="directory with tokens.json and the themes")
    parser.add_argument("--output", type=Path, help="header that 'theme' writes")
    parser.add_argument("--output-dir", type=Path, help="directory that 'images' owns: old pictures in it are deleted")
    parser.add_argument("--tier", type=int, choices=(1, 2, 3))
    args = parser.parse_args(argv)
    try:
        tokens = load_themes(args.themes)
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
            print(f"[PASS] {len(files) - 1} pictures, the asset list and the themes are valid.")
    except (AssetError, svg_raster.SvgError) as error:
        print(f"[FAIL] {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
