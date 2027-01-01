---
title: BH-MEDIA-P1-001B Native PNG Codec, Bounded DEFLATE Engine and Screenshot Foundation
status: Implemented (host-verified)
owner: Media Working Group
last_updated: 2027-01-01
---

# BH-MEDIA-P1-001B Review

## 1. Summary

Extended the portable image library with a reusable bounded DEFLATE (zlib)
decompressor and native PNG decode/encode support. PNG decode supports 8-bit
grayscale, RGB, RGBA, grayscale+alpha, indexed color with PLTE/tRNS,
non-interlaced files, multiple IDAT chunks, all five scanline filters, and
chunk CRC validation. PNG encode supports RGB888, RGBA8888, XRGB8888 and
RGB565 via conversion, using caller-controlled writer callbacks and stored
DEFLATE blocks.

## 2. Files

- `core/lib/deflate/deflate.c`, `deflate.h` - bounded DEFLATE engine.
- `core/lib/image/deflate.h` - include wrapper.
- `core/lib/image/image.c` - PNG identify/decode/encode, CRC, filters.
- `core/lib/image/image.h` - config toggles, writer typedef, declarations.
- `core/lib/CMakeLists.txt`, `core/lib/deflate/CMakeLists.txt` - build targets.
- `quality/tests/host/CMakeLists.txt` - host test compilation.
- `docs/reviews/BH-MEDIA-P1-001B.md` - this document.

## 3. DEFLATE support

- Uncompressed, fixed Huffman and dynamic Huffman blocks.
- Zlib header validation, Adler-32 verification.
- Sliding-window backreferences (32 KiB window).
- Caller-provided output buffer and segment list.
- Bounds checks for output overflow, invalid trees, bad distances, truncation.
- No mandatory dynamic allocation in the core engine.

## 4. PNG support

- Color types 0, 2, 3, 4, 6 at 8 bits.
- Non-interlaced only (Adam7 rejected).
- Multiple IDAT chunks collected (up to 256 segments).
- All five filters (None, Sub, Up, Average, Paeth).
- Indexed color with PLTE and tRNS.
- Unknown ancillary chunks skipped; unknown critical chunks rejected.
- CRC32 verified per chunk.

## 5. Configuration

- `BH_IMAGE_ENABLE_PNG`, `BH_IMAGE_ENABLE_PNG_DECODE`, `BH_IMAGE_ENABLE_PNG_ENCODE`.
- `BH_IMAGE_ENABLE_DEFLATE`.
- `BH_IMAGE_MAX_DIMENSION`, `BH_IMAGE_MAX_PIXELS`, `BH_IMAGE_MAX_DECODED_BYTES`.
- `BH_DEFLATE_WINDOW_BITS` / `BH_DEFLATE_WINDOW_SIZE`.

## 6. Verification

- Host GCC/CMake build: PASS (`host_test_image_basic`, `host_test_image_transforms`,
  `host_test_image_malformed`).
- 100,000 deterministic malformed-input iterations: PASS.
- ASan/UBSan (manual host compile): PASS (no findings beyond test-harness leaks).
- Python-generated PNG fixtures (filters 0-4, multiple IDAT, color types 0/2/4/6,
  indexed, CRC corruption, interlace rejection): PASS.
- Encode/decode round trips (RGB888, RGBA8888, XRGB8888, RGB565): PASS.
- zlib stream round trip (110 bytes): PASS.

## 7. Measurements (host, GCC -O2, x86_64)

- PNG decode 640x480: 18.0 ms/frame (17.1 Mpix/s).
- PNG encode 640x480: 14.0 ms/frame (21.9 Mpix/s).
- DEFLATE inflate (110-byte stream): 0.150 ms.
- Peak workspace: raw image buffer + one previous scanline in decoder; 65535-byte
  block buffer + one row in encoder.
- Output memory: 921,600 bytes for 640x480 RGB888.

## 8. Limitations

- Decoder and encoder use `malloc`/`free` for intermediate buffers; freestanding
  targets without a heap require an allocator or further work.
- Decoder allocates a full raw image buffer; scanline-only streaming is not yet
  implemented.
- Performance numbers are host-only; cross-architecture builds not run
  (BLOCKED: no cross-compilers/QEMU available).
- Advanced compression (dynamic Huffman in encoder) not implemented; stored
  DEFLATE blocks only.

## 9. Verification commands

- `cmake --build build_host --target test_image_basic test_image_transforms test_image_malformed`
- `ctest --test-dir build_host -R "host_test_image"`
