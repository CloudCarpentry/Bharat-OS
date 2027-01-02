#!/usr/bin/env python3
"""Generate independent baseline JPEG fixtures and reference pixels.

Fixtures are encoded by Pillow (libjpeg-turbo), not by the Bharat-OS decoder.
Reference RGB888/Gray8 pixel files are decoded by the same independent codec.
Run from the repository root:
    python3 quality/tests/fixtures/image/generate_jpeg_fixtures.py
"""
import shutil
import subprocess
from pathlib import Path

from PIL import Image

OUT = Path(__file__).resolve().parent


def pattern_rgb(w, h, seed=0):
    pix = []
    for y in range(h):
        for x in range(w):
            r = (x * 37 + y * 11 + seed * 17) % 256
            g = (x * 13 + y * 53 + seed * 29) % 256
            b = ((x ^ y) * 19 + seed * 41) % 256
            if (x // 3 + y // 2) % 5 == 0:
                r = min(255, r + 90)
            pix.append((r, g, b))
    img = Image.new("RGB", (w, h))
    img.putdata(pix)
    return img


def pattern_gray(w, h, seed=0):
    pix = []
    for y in range(h):
        for x in range(w):
            v = (x * 29 + y * 17 + seed * 23 + ((x * y) % 31)) % 256
            pix.append(v)
    img = Image.new("L", (w, h))
    img.putdata(pix)
    return img


def save(name, img, **kwargs):
    path = OUT / name
    img.save(path, format="JPEG", **kwargs)
    # Reference pixels from the independent decoder.
    rgb = Image.open(path).convert("RGB")
    (OUT / (path.stem + ".rgb")).write_bytes(rgb.tobytes())
    gray = Image.open(path).convert("L")
    (OUT / (path.stem + ".gray")).write_bytes(gray.tobytes())
    ffmpeg = shutil.which("ffmpeg")
    if ffmpeg is None and Path("/opt/freebuff/ffmpeg/bin/ffmpeg").exists():
        ffmpeg = "/opt/freebuff/ffmpeg/bin/ffmpeg"
    if ffmpeg is not None:
        # Raw luma (Y) plane from an independent decoder (FFmpeg).
        raw = subprocess.run(
            [ffmpeg, "-v", "error", "-i", str(path),
             "-pix_fmt", "gray", "-f", "rawvideo", "-"],
            stdout=subprocess.PIPE, check=True,
        ).stdout
        (OUT / (path.stem + ".y")).write_bytes(raw)
    else:
        ych = Image.open(path).convert("YCbCr").split()[0]
        (OUT / (path.stem + ".y")).write_bytes(ych.tobytes())
    return path


def main():
    # Grayscale, odd dimensions.
    save("jpeg_gray_17x13.jpg", pattern_gray(17, 13, 1), quality=85)
    save("jpeg_gray_17x13_restart.jpg", pattern_gray(17, 13, 2),
         quality=82, restart_marker_blocks=1)

    # Color sampling variants, including odd dimensions.
    save("jpeg_rgb_4x3_444.jpg", pattern_rgb(4, 3, 3), quality=90, subsampling=0)
    save("jpeg_rgb_17x13_422.jpg", pattern_rgb(17, 13, 4),
         quality=88, subsampling=1)
    save("jpeg_rgb_19x17_420.jpg", pattern_rgb(19, 17, 5),
         quality=86, subsampling=2)

    # Different quantization tables.
    save("jpeg_rgb_32x24_q10.jpg", pattern_rgb(32, 24, 6),
         quality=10, subsampling=2, optimize=True)
    save("jpeg_rgb_32x24_q95.jpg", pattern_rgb(32, 24, 7),
         quality=95, subsampling=2, optimize=True)

    # Restart markers with 4:2:0 (33x17 gives 3x2 MCUs).
    save("jpeg_rgb_33x17_restart.jpg", pattern_rgb(33, 17, 8),
         quality=84, subsampling=2, restart_marker_blocks=2)

    # Metadata segment (COM) plus APP0.
    save("jpeg_rgb_9x7_comment.jpg", pattern_rgb(9, 7, 9),
         quality=80, subsampling=0, comment=b"Bharat-OS JPEG fixture")

    # Throughput benchmark fixture.
    save("jpeg_bench_128x128.jpg", pattern_rgb(128, 128, 11),
         quality=80, subsampling=2)

    # Progressive variant must be rejected by the baseline decoder.
    prog = pattern_rgb(16, 16, 10)
    prog.save(OUT / "jpeg_progressive_16x16.jpg", format="JPEG",
              quality=80, progressive=True)


if __name__ == "__main__":
    main()
