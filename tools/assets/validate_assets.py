#!/usr/bin/env python3
"""Reads the asset list and checks every entry, before anything is drawn."""

from __future__ import annotations

import hashlib
import json
import re
import sys
from pathlib import Path
from typing import Any, Dict, List, Tuple

sys.path.insert(0, str(Path(__file__).resolve().parent))
import rasterize_svg as svg_raster  # noqa: E402

REPO_ROOT = Path(__file__).resolve().parents[2]
ASSETS_DIR = REPO_ROOT / "delivery" / "assets"
MANIFEST = ASSETS_DIR / "asset-manifest.json"

COLORS = ("background", "surface", "primary", "on_primary", "accent", "text", "text_dim", "text_success", "error")
LVGL_FORMATS = ("lvgl_a8", "lvgl_i8")
FORMATS = ("mono1", "rgb565", "xrgb8888") + LVGL_FORMATS
PALETTE_BYTES = 256 * 4  # an lvgl_i8 picture starts with its colours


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


def image_size(output: Dict[str, Any]) -> Tuple[int, int]:
    """Bytes per row and in total."""
    width = output["width"]
    kind = output["format"]
    stride = {"mono1": (width + 7) // 8, "rgb565": width * 2, "xrgb8888": width * 4}.get(kind, width)
    return stride, stride * output["height"] + (PALETTE_BYTES if kind == "lvgl_i8" else 0)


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
            require(output["format"] not in LVGL_FORMATS or output["tier"] >= 2, f"{name}: LVGL starts at tier 2")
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
    folders = ("branding/*/*.svg", "icons/*/*.svg")
    unlisted = sorted(p.relative_to(root).as_posix() for pattern in folders for p in root.glob(pattern)
                      if p.resolve() not in sources)
    require(not unlisted, f"not in the asset list: {', '.join(unlisted)}")
    return manifest
