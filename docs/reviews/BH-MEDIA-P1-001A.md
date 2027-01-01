---
title: BH-MEDIA-P1-001A Portable Image Decoding, Pixel Conversion and Image Viewer Foundation
status: Implemented
owner: Media Working Group
last_updated: 2027-01-01
---

# BH-MEDIA-P1-001A Review

## 1. Summary

Added a portable, scalar C image library under `core/lib/image/`. It supports
header-based identification and bounded decoding of BMP (24/32-bit), binary PPM
(P6) and QOI. It provides checked pixel conversion between RGB888, XRGB8888,
ARGB8888, RGBA8888, RGB565 and Gray8, plus nearest-neighbour and bilinear
resize, crop, flips, 90/180/270 rotation and grayscale conversion. All arithmetic
is checked and all buffers are caller-owned.

## 2. Files

- `core/lib/image/image.h` - public API and bounds.
- `core/lib/image/image.c` - implementation.
- `core/lib/image/CMakeLists.txt` - build target.
- `core/lib/CMakeLists.txt` - subdirectory registration.
- `quality/tests/host/image/test_image_basic.c` - basic decode/reference tests.
- `quality/tests/host/image/test_image_transforms.c` - conversion and transform tests.
- `quality/tests/host/image/test_image_malformed.c` - 100,000 malformed/random parser cases.
- `quality/tests/fixtures/image/*` - synthetic fixtures.
- `quality/tests/host/CMakeLists.txt` - host test registration.
- `docs/reviews/BH-MEDIA-P1-001A.md` - this document.

## 3. Security and malformed input

- 100,000 deterministic randomized parser cases were executed.
- ASan and UBSan runs completed without findings.
- Checked: truncated headers, invalid dimensions, overflow, bad strides, bad
  crops, excessive sizes, overlap rejection and insufficient output buffers.

## 4. Measurements (host, GCC -O2, 640x480)

- Decode throughput: ~296 Mpix/s (1.04 ms per 640x480 frame).
- Conversion RGB888 to Gray8: ~272 Mpix/s (1.13 ms).
- Nearest resize 640x480 to 320x240: ~0.46 ms.
- Output memory: 921,600 bytes for 640x480 RGB888; 307,200 bytes Gray8.
- No full-image temporary copies in conversion/transforms; decoders write the
  requested format directly.

## 5. Pixel format byte order

- RGB888: bytes R, G, B.
- XRGB8888 and ARGB8888: little-endian word order, bytes B, G, R, X/A.
- RGBA8888: bytes R, G, B, A.
- RGB565: little-endian, 5-6-5.
- Gray8: single luminance byte.

## 6. Verification

- GCC host build: PASS.
- ASan/UBSan: PASS.
- 100,000 malformed cases: PASS.
- git diff --check: PASS.

QEMU, cross-compilation and repository verifier: BLOCKED (tools unavailable in
this environment).
