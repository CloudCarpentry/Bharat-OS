#!/usr/bin/env python3
"""Turns the small part of SVG that our artwork uses into pixels.

It needs only the Python standard library, and works on integer coordinates, so every
machine produces the same bytes. Anything outside the supported part is an error, because
artwork that is drawn differently from what the designer sees is worse than a failed build.

Supported: <svg viewBox>, <g fill>, <path d fill fill-rule>, <rect>, <circle>, <title>, <desc>.
"""

from __future__ import annotations

import math
import re
import xml.etree.ElementTree as ET
from typing import Dict, List, Optional, Tuple

MAX_SOURCE_BYTES = 64 * 1024
MAX_SHAPES = 1000
MAX_POINTS = 100_000
MAX_SIDE = 512

SUB = 256  # units per pixel
LINES = 16  # sample lines per pixel row
CURVE_STEPS = 32  # per Bezier curve, and per quarter of an ellipse

Point = Tuple[float, float]
Color = Tuple[int, int, int]


class SvgError(ValueError):
    """The artwork is malformed or uses something that is not supported."""


class Shape:
    def __init__(self, color: Color, evenodd: bool, contours: List[List[Point]]):
        self.color = color
        self.evenodd = evenodd
        self.contours = contours


class Drawing:
    def __init__(self, view_box: Tuple[float, float, float, float], shapes: List[Shape]):
        self.view_box = view_box
        self.shapes = shapes


ATTRIBUTES = {
    "svg": {"viewBox"},
    "g": {"fill"},
    "title": set(),
    "desc": set(),
    "path": {"d", "fill", "fill-rule"},
    "rect": {"x", "y", "width", "height", "rx", "fill"},
    "circle": {"cx", "cy", "r", "fill"},
}
NUMBER = re.compile(r"[+-]?(?:\d+\.?\d*|\.\d+)(?:[eE][+-]?\d+)?")
ARGUMENTS = {"M": 2, "L": 2, "H": 1, "V": 1, "C": 6, "A": 7, "Z": 0}


def parse_color(text: str) -> Color:
    if not re.fullmatch(r"#[0-9A-Fa-f]{6}", text):
        raise SvgError(f"colour must look like #RRGGBB, not {text!r}")
    return int(text[1:3], 16), int(text[3:5], 16), int(text[5:7], 16)


def _number(text: str) -> float:
    if not NUMBER.fullmatch(text.strip()):
        raise SvgError(f"not a plain number: {text!r}")
    value = float(text)
    if not abs(value) <= 1e6:
        raise SvgError(f"number is too large: {text!r}")
    return value


def _arc(p0: Point, rx: float, ry: float, rotation: float, large: bool, sweep: bool, p1: Point) -> List[Point]:
    """Endpoint to centre conversion of the SVG specification, appendix B.2.4."""
    if p0 == p1:
        return []
    rx, ry = abs(rx), abs(ry)
    if rx == 0 or ry == 0:
        return [p1]
    phi = math.radians(rotation)
    cos_phi, sin_phi = math.cos(phi), math.sin(phi)
    dx, dy = (p0[0] - p1[0]) / 2, (p0[1] - p1[1]) / 2
    x1, y1 = cos_phi * dx + sin_phi * dy, -sin_phi * dx + cos_phi * dy
    scale = (x1 / rx) ** 2 + (y1 / ry) ** 2
    if scale > 1:
        rx, ry = rx * math.sqrt(scale), ry * math.sqrt(scale)
    below = (rx * y1) ** 2 + (ry * x1) ** 2
    factor = math.sqrt(max(0.0, (rx * ry) ** 2 / below - 1))
    if large == sweep:
        factor = -factor
    cx1, cy1 = factor * rx * y1 / ry, -factor * ry * x1 / rx
    cx = cos_phi * cx1 - sin_phi * cy1 + (p0[0] + p1[0]) / 2
    cy = sin_phi * cx1 + cos_phi * cy1 + (p0[1] + p1[1]) / 2
    start = math.atan2((y1 - cy1) / ry, (x1 - cx1) / rx)
    delta = math.atan2((-y1 - cy1) / ry, (-x1 - cx1) / rx) - start
    if sweep and delta < 0:
        delta += 2 * math.pi
    elif not sweep and delta > 0:
        delta -= 2 * math.pi
    steps = max(1, math.ceil(abs(delta) / (math.pi / 2) * CURVE_STEPS))
    points = []
    for i in range(1, steps):
        a = start + delta * i / steps
        x, y = rx * math.cos(a), ry * math.sin(a)
        points.append((cx + cos_phi * x - sin_phi * y, cy + sin_phi * x + cos_phi * y))
    return points + [p1]


def _curve(p0: Point, p1: Point, p2: Point, p3: Point) -> List[Point]:
    points = []
    for i in range(1, CURVE_STEPS):
        t = i / CURVE_STEPS
        a, b, c, d = (1 - t) ** 3, 3 * t * (1 - t) ** 2, 3 * t * t * (1 - t), t ** 3
        points.append((a * p0[0] + b * p1[0] + c * p2[0] + d * p3[0], a * p0[1] + b * p1[1] + c * p2[1] + d * p3[1]))
    return points + [p3]


def parse_path(data: str) -> List[List[Point]]:
    contours: List[List[Point]] = []
    here: Point = (0.0, 0.0)
    pos = 0
    command: Optional[str] = None
    closed = False

    def skip() -> None:
        nonlocal pos
        while pos < len(data) and data[pos] in " \t\r\n,":
            pos += 1

    def argument(flag: bool) -> float:
        nonlocal pos
        skip()
        # The two flags of an arc may be written without a space after them.
        match = re.compile("[01]").match(data, pos) if flag else NUMBER.match(data, pos)
        if not match:
            raise SvgError(f"path: number expected at {data[pos:pos + 12]!r}")
        pos = match.end()
        return _number(match.group())

    while True:
        skip()
        if pos >= len(data):
            break
        if data[pos].isalpha():
            command = data[pos]
            pos += 1
            if command.upper() not in ARGUMENTS:
                raise SvgError(f"path: command {command!r} is not supported")
        elif command is None or command in "Zz":
            raise SvgError(f"path: command expected at {data[pos:pos + 12]!r}")
        elif command in "Mm":
            command = "L" if command == "M" else "l"
        kind = command.upper()
        args = [argument(kind == "A" and i in (3, 4)) for i in range(ARGUMENTS[kind])]
        ox, oy = here if command.islower() else (0.0, 0.0)
        if kind == "M":
            here = (ox + args[0], oy + args[1])
            contours.append([here])
            closed = False
            continue
        if not contours:
            raise SvgError("path must start with M")
        if kind == "Z":
            here = contours[-1][0]
            closed = True
            continue
        if closed:
            contours.append([here])
            closed = False
        if kind == "L":
            new = [(ox + args[0], oy + args[1])]
        elif kind == "H":
            new = [(ox + args[0], here[1])]
        elif kind == "V":
            new = [(here[0], oy + args[0])]
        elif kind == "C":
            new = _curve(here, *((ox + args[i], oy + args[i + 1]) for i in (0, 2, 4)))
        else:
            new = _arc(here, args[0], args[1], args[2], args[3] == 1, args[4] == 1, (ox + args[5], oy + args[6]))
        contours[-1].extend(new)
        if new:
            here = new[-1]
    return contours


def _rect(a: Dict[str, float]) -> List[List[Point]]:
    x, y, w, h = a.get("x", 0), a.get("y", 0), a["width"], a["height"]
    r = min(a.get("rx", 0), w / 2, h / 2)
    if w <= 0 or h <= 0 or r < 0:
        raise SvgError("rect: width and height must be positive, and rx must not be negative")
    if r == 0:
        return [[(x, y), (x + w, y), (x + w, y + h), (x, y + h)]]
    points: List[Point] = []
    for start, end in (((x, y + r), (x + r, y)), ((x + w - r, y), (x + w, y + r)),
                       ((x + w, y + h - r), (x + w - r, y + h)), ((x + r, y + h), (x, y + h - r))):
        points += [start] + _arc(start, r, r, 0, False, True, end)
    return [points]


def _circle(a: Dict[str, float]) -> List[List[Point]]:
    cx, cy, r = a.get("cx", 0), a.get("cy", 0), a["r"]
    if r <= 0:
        raise SvgError("circle: r must be positive")
    left, right = (cx - r, cy), (cx + r, cy)
    return [[left] + _arc(left, r, r, 0, False, True, right) + _arc(right, r, r, 0, False, True, left)]


def parse_svg(source: bytes) -> Drawing:
    if len(source) > MAX_SOURCE_BYTES:
        raise SvgError(f"file has {len(source)} bytes, at most {MAX_SOURCE_BYTES} are allowed")
    # A document type can define entities that grow without limit.
    if b"<!DOCTYPE" in source or b"<!ENTITY" in source:
        raise SvgError("document types and entities are not allowed")
    try:
        text = source.decode("utf-8")
        root = ET.fromstring(text)
    except (UnicodeDecodeError, ET.ParseError) as error:
        raise SvgError(f"not well-formed XML in UTF-8: {error}") from None

    shapes: List[Shape] = []

    def visit(element: ET.Element, fill: Optional[str], depth: int) -> None:
        name = element.tag.replace("{http://www.w3.org/2000/svg}", "")
        if name not in ATTRIBUTES or (name == "svg") != (depth == 0):
            raise SvgError(f"element <{name}> is not supported here")
        unknown = set(element.attrib) - ATTRIBUTES[name]
        if unknown:
            raise SvgError(f"<{name}>: attribute {sorted(unknown)[0]!r} is not supported")
        if depth > 8:
            raise SvgError("groups are nested too deeply")
        if name in ("title", "desc"):
            return
        fill = element.get("fill", fill)
        if name in ("svg", "g"):
            for child in element:
                visit(child, fill, depth + 1)
            return
        if len(element):
            raise SvgError(f"<{name}> must not contain other elements")
        if fill is None:
            raise SvgError(f"<{name}> has no fill")
        rule = element.get("fill-rule", "nonzero")
        if rule not in ("nonzero", "evenodd"):
            raise SvgError(f"fill-rule {rule!r} is not supported")
        if name == "path":
            contours = parse_path(element.get("d", ""))
        else:
            values = {k: _number(v) for k, v in element.attrib.items() if k != "fill"}
            missing = ({"width", "height"} if name == "rect" else {"r"}) - set(values)
            if missing:
                raise SvgError(f"<{name}> needs {sorted(missing)[0]!r}")
            contours = _rect(values) if name == "rect" else _circle(values)
        if not contours:
            raise SvgError(f"<{name}> draws nothing")
        shapes.append(Shape(parse_color(fill), rule == "evenodd", contours))
        if len(shapes) > MAX_SHAPES or sum(len(c) for s in shapes for c in s.contours) > MAX_POINTS:
            raise SvgError("the drawing has too many shapes or points")

    visit(root, None, 0)
    box = [_number(v) for v in root.get("viewBox", "").replace(",", " ").split()]
    if len(box) != 4 or box[2] <= 0 or box[3] <= 0:
        raise SvgError("viewBox must have four numbers, with a positive width and height")
    if not shapes:
        raise SvgError("the drawing is empty")
    return Drawing((box[0], box[1], box[2], box[3]), shapes)


def _coverage(contours: List[List[Tuple[int, int]]], evenodd: bool, width: int, height: int) -> List[int]:
    """How much of each pixel the shape covers, from 0 to SUB * LINES."""
    edges = []
    for contour in contours:
        for (x0, y0), (x1, y1) in zip(contour, contour[1:] + contour[:1]):
            if y0 != y1:
                edges.append((x0, y0, x1, y1, 1) if y0 < y1 else (x1, y1, x0, y0, -1))
    cover = [0] * (width * height)
    step = SUB // LINES
    for line in range(height * LINES):
        y = line * step + step // 2
        crossings = sorted((x0 + (x1 - x0) * (y - y0) // (y1 - y0), direction)
                           for x0, y0, x1, y1, direction in edges if y0 <= y < y1)
        row = line // LINES * width
        winding = 0
        for (x, direction), (following, _) in zip(crossings, crossings[1:]):
            winding += 1 if evenodd else direction
            if not (winding & 1 if evenodd else winding):
                continue
            left, right = max(x, 0), min(following, width * SUB)
            for px in range(left // SUB, (right + SUB - 1) // SUB):
                cover[row + px] += max(0, min(right, (px + 1) * SUB) - max(left, px * SUB))
    return cover


def _snap(value: float) -> int:
    # Math libraries differ in the last digit. Dropping it first keeps the result the same everywhere.
    return math.floor(round(value * SUB, 6) + 0.5)


def render(drawing: Drawing, width: int, height: int, colors: Optional[Dict[Color, Color]] = None) -> bytes:
    """Draws into width x height pixels of R, G, B, A. The picture keeps its proportions, in the middle."""
    if not (0 < width <= MAX_SIDE and 0 < height <= MAX_SIDE):
        raise SvgError(f"image is {width}x{height}, at most {MAX_SIDE}x{MAX_SIDE} is allowed")
    x0, y0, w, h = drawing.view_box
    scale = min(width / w, height / h)
    dx, dy = (width - w * scale) / 2 - x0 * scale, (height - h * scale) / 2 - y0 * scale
    full = SUB * LINES
    pixels = [(0, 0, 0, 0)] * (width * height)  # colour is multiplied by alpha; everything counts up to 255 * full
    for shape in drawing.shapes:
        color = (colors or {}).get(shape.color, shape.color)
        contours = [[(_snap(x * scale + dx), _snap(y * scale + dy)) for x, y in contour] for contour in shape.contours]
        for i, cover in enumerate(_coverage(contours, shape.evenodd, width, height)):
            if cover:
                old = pixels[i]
                rest = full - cover
                pixels[i] = tuple((c * full * cover + o * rest + full // 2) // full  # type: ignore[assignment]
                                  for c, o in zip((*color, 255), old))
    out = bytearray()
    for r, g, b, a in pixels:
        out += bytes(min(255, (c * 255 + a // 2) // a) if a else 0 for c in (r, g, b))
        out.append((a + full // 2) // full)
    return bytes(out)
