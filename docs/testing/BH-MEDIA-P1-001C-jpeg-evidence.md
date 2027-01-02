# BH-MEDIA-P1-001C — Native baseline JPEG decoder evidence

## Scope

- Added `core/lib/image/jpeg.h` and `core/lib/image/jpeg.c`: baseline sequential
  8-bit Huffman JPEG decoder, fixed-point IDCT, checked YCbCr-to-RGB conversion,
  MCU-row scanline processing and caller-owned workspace.
- Integrated JPEG into `core/lib/image/image.h`, `core/lib/image/image.c` and
  `core/lib/image/CMakeLists.txt`.
  `BHARAT_ENABLE_JPEG` (CMake) / `BH_IMAGE_ENABLE_JPEG` (C) keeps JPEG
  independently selectable; when off, image identify/decode returns
  `BH_IMAGE_ERR_UNSUPPORTED_FORMAT`.
- Added reference fixtures plus `generate_jpeg_fixtures.py`, host tests
  `test_image_jpeg.c` and `test_image_jpeg_disabled.c`, and benchmark
  `bench_image_jpeg.c`.

## Decoder properties

- Markers: SOI, EOI, baseline SOF0, DQT (8/16-bit), DHT, SOS, DRI, RST0-RST7,
  byte stuffing, APPn/COM skipping.
- Variants rejected explicitly with `BH_IMAGE_ERR_UNSUPPORTED_FORMAT`:
  SOF1/2/3/5/6/7/9/10/11/13/14/15, DAC (arithmetic), non-interleaved scans,
  sampling other than 4:4:4, 4:2:2, 4:2:0 or grayscale 1x1, non-8-bit precision.
- Supported components: 1 (Gray8) and 3 (YCbCr, component order Y/Cb/Cr).
- Output formats: RGB888, RGBA8888, ARGB8888, XRGB8888, RGB565, Gray8.
- Chroma upsampling selectable: `BH_JPEG_CHROMA_BILINEAR` (default, Q7
  fixed-point 1/4-3/4 weights) and `BH_JPEG_CHROMA_NEAREST`.
- No heap allocation in `jpeg.c`, no global mutable state, no floating point.
  All state and MCU-row bands come from caller-owned workspace.
- Limits configurable in `bh_jpeg_options_t`: max width/height, max pixels,
  max decoded bytes, max MCUs, upsampling mode.
- Validation: segment lengths, table identifiers, unique component IDs,
  sampling factors, dimension/pixel/byte/MCU budgets, canonical Huffman tree
  oversubscription and symbol categories, DC predictor/coefficient overflow,
  restart sequence order, marker framing inside entropy data.
- Workspace is an MCU-row band (not a full image): for 4:2:0 a band holds
  `mcu_cols*16` luma bytes * 16 rows plus two `mcu_cols*8` chroma planes * 8
  rows, plus two previous-row chroma buffers and one pending luma row.

## Pixel-error tolerance

Integer IDCT uses a direct 8x8 fixed-point transform with Q12 cosine constants
and symmetric rounding. Chroma interpolation uses Q7 fixed-point bilinear
weights. Measured against Pillow/libjpeg-turbo (RGB888) and FFmpeg (Gray8 Y):

| Content | Max per-channel RGB error | Test tolerance |
|---|---|---|
| Grayscale | 1 | 2 |
| 4:4:4 RGB | 0 to 1 | 2 |
| 4:2:2 / 4:2:0 RGB (bilinear) | 4 to 6 | 8 |
| Gray8 (Y plane) all fixtures | 0 to 1 | 2 |
| RGB565 after re-expansion | RGB tolerance + 565 quantization | +8 |

RGB565 uses 5/6/5 truncation matching `bh_image_convert`, so byte-wise
differences can cross nibble carries; tests compare re-expanded RGB values.

## Resource measurements

Host measurement environment: Ubuntu 24.04, GCC, x86_64, `-O2`.

```
$ bench_image_jpeg
fixture: 128x128 RGB888, 300 iterations
elapsed: 0.4200 s
throughput: 11.70 MP/s
peak temporary memory (workspace): 6528 bytes
MCUs per frame (4:2:0 16x16): 64
decoded MCU sample bytes (4:2:0): 384
workspace per MCU (frame-wide): 102.0 bytes
```

- Memory per 4:2:0 MCU (decoded planar samples): 16*16 + 2*(8*8) = 384 bytes.
  For 4:2:2: 16*8 + 2*(8*8) = 256 bytes. For 4:4:4: 3*(8*8) = 192 bytes.
- Peak temporary memory for 128x128 4:2:0: 6528 bytes total workspace
  (decoder state + one MCU-row band + previous chroma rows + pending luma row).
- Workspace size is reported by `bh_jpeg_workspace_size(width, height)` and
  bounded by `BH_JPEG_MAX_DIMENSION` (default 8192): worst-case 8192-wide
  4:2:0 frame is about 216 KiB.
- Compiled size (`size jpeg.o`):
  - `-O2`: text 10,811 bytes, data 0, bss 0.
  - `-Os -ffunction-sections -fdata-sections` before link GC: text 8,855
    bytes, data 0, bss 0.

## Verification run

All commands were run from the repository root.

| Gate | Command | Result |
|---|---|---|
| JPEG functional + 100k malformed fuzz, ASan+UBSan | `gcc -std=c11 -O1 -g -Wall -Wextra -fsanitize=address,undefined ... test_image_jpeg.c image.c jpeg.c deflate.c && ./a.out` | PASS (all fixtures, formats, limits, restart, invalid markers, 100000 deterministic cases) |
| JPEG disabled build | `gcc -std=c11 -Wall -Wextra -DBH_IMAGE_ENABLE_JPEG=0 ... test_image_jpeg_disabled.c image.c deflate.c` | PASS |
| BMP/PPM/QOI basic, ASan+UBSan | compile `test_image_basic.c` with `image.c jpeg.c deflate.c`; `ASAN_OPTIONS=detect_leaks=0` | PASS (existing harness leaks disabled) |
| BMP/PPM/QOI transforms, ASan+UBSan | compile `test_image_transforms.c` | PASS |
| 100k malformed image fuzz, ASan+UBSan | compile `test_image_malformed.c` | PASS (100000 cases) |
| PNG regression, ASan+UBSan | compile `quality/tests/zip/test_image_png_smoke.c` with `image.c jpeg.c deflate.c` | PASS (268-byte round trip) |
| Benchmark | compile `bench_image_jpeg.c` with `-O2` | PASS (numbers above) |
| Independent fixture generation | `python3 quality/tests/fixtures/image/generate_jpeg_fixtures.py` | PASS (Pillow/libjpeg-turbo + FFmpeg) |
| Five-target QEMU matrix / cross compiler | not run | BLOCKED (no root package install for cross/QEMU toolchains in this VM; no QEMU/cross-compiler required by the task) |

## License audit

Implementation was written in-tree; no third-party source was copied or added.
Reference fixtures were generated with separate host tools (Pillow/libjpeg-turbo
and FFmpeg) and are committed only as test data.
