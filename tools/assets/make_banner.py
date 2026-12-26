#!/usr/bin/env python3
"""Draws the README banner and the social preview picture from the logo and mascot SVG files.

    make_banner.py [--font-dir DIR]     needs Pillow and the Inter font (Inter-Bold.otf, Inter-Regular.otf)

Not part of the build. Run it by hand after the logo, the mascot or the tagline changes, and commit
the pictures in delivery/assets/branding/. The animation plays three times and ends on the full banner.
"""

from __future__ import annotations

import argparse
import sys
from pathlib import Path
from typing import List, Tuple

from PIL import Image, ImageDraw, ImageFont

sys.path.insert(0, str(Path(__file__).resolve().parent))
import generate_theme  # noqa: E402
import rasterize_svg as sr  # noqa: E402

BRANDING = generate_theme.ASSETS_DIR / "branding"
WIDTH, HEIGHT = 1200, 360
FRAME_MS = 50
CHIP_ON_LIGHT, CHIP_ON_DARK = (0x2D, 0x3A, 0x4A), (0xD7, 0xDE, 0xE8)
LOGO_HEIGHT, MASCOT_SIZE = 260, 220
LOGO_X, TEXT_X, MASCOT_X = 60, 330, 930
MASCOT_Y = HEIGHT - MASCOT_SIZE - 62


def picture(drawing: sr.Drawing, shapes: List[sr.Shape], width: int, height: int) -> Image.Image:
    # On the dark background the chip is light, and the squares on it are dark.
    colors = {CHIP_ON_LIGHT: CHIP_ON_DARK, (0x8A, 0x9B, 0xB0): CHIP_ON_LIGHT}
    data = sr.render(sr.Drawing(drawing.view_box, shapes), width, height, colors)
    return Image.frombytes("RGBA", (width, height), data)


def faded(image: Image.Image, amount: float) -> Image.Image:
    copy = image.copy()
    copy.putalpha(image.getchannel("A").point(lambda a: round(a * amount)))
    return copy


def progress(frame: float, start: float, length: float) -> float:
    """From 0 to 1, fast at first and slow at the end."""
    t = min(1.0, max(0.0, (frame - start) / length))
    return 1 - (1 - t) ** 3


class Banner:
    def __init__(self, font_dir: Path):
        self.tokens = generate_theme.load_themes(generate_theme.THEMES_DIR)
        self.colors = self.tokens["themes"]["dark"]
        self.fonts = font_dir
        logo = sr.parse_svg((BRANDING / "logos" / "bharat-full.svg").read_bytes())
        size = (round(LOGO_HEIGHT * logo.view_box[2] / logo.view_box[3]), LOGO_HEIGHT)
        self.top = picture(logo, logo.shapes[:1], *size)
        self.bottom = picture(logo, logo.shapes[1:2], *size)
        self.chip = picture(logo, logo.shapes[2:], *size)
        self.mascot = {}
        for state in ("booting", "ready"):
            drawing = sr.parse_svg((BRANDING / "mascots" / f"anku-{state}.svg").read_bytes())
            data = sr.render(drawing, MASCOT_SIZE, MASCOT_SIZE)
            self.mascot[state] = Image.frombytes("RGBA", (MASCOT_SIZE, MASCOT_SIZE), data)
        self.words = self.text(92, 26)

    def text(self, title_px: int, tagline_px: int) -> Tuple[Image.Image, Image.Image]:
        colors = self.colors
        title_font = ImageFont.truetype(str(self.fonts / "Inter-Bold.otf"), title_px)
        tag_font = ImageFont.truetype(str(self.fonts / "Inter-Regular.otf"), tagline_px)
        title = Image.new("RGBA", (round(title_px * 6.2), round(title_px * 1.3)))
        draw = ImageDraw.Draw(title)
        draw.text((0, 0), "Bharat-", font=title_font, fill=colors["text"])
        draw.text((title_font.getlength("Bharat-"), 0), "OS", font=title_font, fill=colors["primary"])
        tagline = Image.new("RGBA", (round(tagline_px * 20), round(tagline_px * 1.5)))
        ImageDraw.Draw(tagline).text((0, 0), self.tokens["tagline"], font=tag_font, fill=colors["text_dim"])
        return title, tagline

    def canvas(self, width: int = WIDTH, height: int = HEIGHT) -> Image.Image:
        return Image.new("RGBA", (width, height), self.colors["background"])

    def frame(self, n: float) -> Image.Image:
        image = self.canvas()

        def put(layer: Image.Image, x: float, y: float, amount: float) -> None:
            if amount > 0:
                image.alpha_composite(faded(layer, amount) if amount < 1 else layer, (round(x), round(y)))

        logo_y = (HEIGHT - LOGO_HEIGHT) // 2
        top, bottom, chip = progress(n, 0, 12), progress(n, 4, 12), progress(n, 14, 10)
        put(self.top, LOGO_X + 40 * (1 - top), logo_y, top)
        put(self.bottom, LOGO_X + 40 * (1 - bottom), logo_y, bottom)
        put(self.chip, LOGO_X, logo_y, chip)
        title, tagline = progress(n, 18, 10), progress(n, 24, 10)
        put(self.words[0], TEXT_X + 24 * (1 - title), 112, title)
        put(self.words[1], TEXT_X + 5, 226, tagline)
        # Anku comes in with closed eyes, and opens them when everything is there.
        mascot = progress(n, 26, 12)
        put(self.mascot["ready" if n >= 48 else "booting"], MASCOT_X, MASCOT_Y + 30 * (1 - mascot), mascot)
        return image.convert("RGB")

    def social(self) -> Image.Image:
        image = self.canvas(1280, 640)
        image.alpha_composite(self.top, (100, 130))
        image.alpha_composite(self.bottom, (100, 130))
        image.alpha_composite(self.chip, (100, 130))
        title, tagline = self.text(108, 32)
        image.alpha_composite(title, (370, 175))
        image.alpha_composite(tagline, (376, 310))
        image.alpha_composite(self.mascot["ready"], (960, 370))
        return image.convert("RGB")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--font-dir", type=Path, default=Path("/usr/share/fonts/opentype/inter"))
    parser.add_argument("--output-dir", type=Path, default=BRANDING)
    args = parser.parse_args()

    banner = Banner(args.font_dir)
    last = banner.frame(1000)
    # Viewers that do not animate show the first frame, so it is the full banner.
    frames, times = [last], [1000]
    for n in range(49):
        frames.append(banner.frame(n))
        times.append(FRAME_MS)
    times[-1] = 3000
    # One palette for all frames, so that the colours do not flicker.
    palette = last.quantize(96)
    frames = [f.quantize(palette=palette, dither=Image.Dither.NONE) for f in frames]
    frames[0].save(args.output_dir / "banner.gif", save_all=True, append_images=frames[1:], duration=times,
                   loop=2, optimize=False, disposal=1)
    last.quantize(128).save(args.output_dir / "banner.png")
    banner.social().quantize(128).save(args.output_dir / "social-preview.png")
    return 0


if __name__ == "__main__":
    sys.exit(main())
