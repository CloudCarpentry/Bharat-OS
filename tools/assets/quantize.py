#!/usr/bin/env python3
"""Turns R, G, B, A pixels into the bytes of a display format."""

from __future__ import annotations

import sys
from pathlib import Path
from typing import Any, Dict, Tuple

sys.path.insert(0, str(Path(__file__).resolve().parent))
from rasterize_svg import Color  # noqa: E402
from validate_assets import AssetError, image_size  # noqa: E402

MONO_THRESHOLD = 128
MAX_COLORS = 256


def distance(a: Tuple[int, ...], b: Tuple[int, ...]) -> int:
    """How different two pixels look: colour matters less in a more transparent pixel."""
    return sum((x * a[3] - y * b[3]) ** 2 for x, y in zip(a[:3], b[:3])) // 65025 + 2 * (a[3] - b[3]) ** 2


def encode_palette(rgba: bytes) -> bytes:
    """256 colours as B, G, R, A, then one byte per pixel. Rare colours become the nearest frequent one."""
    pixels = [(0, 0, 0, 0) if rgba[i + 3] == 0 else tuple(rgba[i:i + 4]) for i in range(0, len(rgba), 4)]
    count: Dict[Tuple[int, ...], int] = {}
    for pixel in pixels:
        count[pixel] = count.get(pixel, 0) + 1
    ordered = sorted(count, key=lambda c: (-count[c], c))
    palette = ordered[:MAX_COLORS]
    index = {color: i for i, color in enumerate(palette)}
    for color in ordered[MAX_COLORS:]:
        index[color] = min(range(MAX_COLORS), key=lambda i: (distance(color, palette[i]), i))
    colors = b"".join(bytes((b, g, r, a)) for r, g, b, a in palette)
    return colors.ljust(MAX_COLORS * 4, b"\0") + bytes(index[pixel] for pixel in pixels)


def encode(rgba: bytes, output: Dict[str, Any], background: Color) -> bytes:
    kind, width = output["format"], output["width"]
    if kind == "lvgl_i8":
        return encode_palette(rgba)
    if kind == "lvgl_a8":
        if len({rgba[i:i + 3] for i in range(0, len(rgba), 4) if rgba[i + 3]}) > 1:
            raise AssetError("lvgl_a8 keeps only the shape, so the drawing must have one colour")
        return rgba[3::4]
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
        r, g, b = ((c * a + back * (255 - a) + 127) // 255 for c, back in zip((r, g, b), background))
        if kind == "xrgb8888":
            out += bytes((b, g, r, 0xFF))
        else:
            value = (r * 31 + 127) // 255 << 11 | (g * 63 + 127) // 255 << 5 | (b * 31 + 127) // 255
            out += value.to_bytes(2, "little")
    return bytes(out)
