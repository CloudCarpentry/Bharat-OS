#!/usr/bin/env python3
"""Turns R, G, B, A pixels into the bytes of a display format."""

from __future__ import annotations

import sys
from pathlib import Path
from typing import Any, Dict

sys.path.insert(0, str(Path(__file__).resolve().parent))
from rasterize_svg import Color  # noqa: E402
from validate_assets import image_size  # noqa: E402

MONO_THRESHOLD = 128


def encode(rgba: bytes, output: Dict[str, Any], background: Color) -> bytes:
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
