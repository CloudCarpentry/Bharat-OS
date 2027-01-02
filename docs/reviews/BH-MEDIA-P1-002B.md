---
title: BH-MEDIA-P1-002B Camera Frame Processing, YUV Conversion and AI Preprocessing
status: Implemented (host-verified)
owner: Media Working Group
last_updated: 2027-01-02
---

# BH-MEDIA-P1-002B Review

## Summary

Added a portable camera-frame processing library under `core/lib/camera/`. It provides
camera frame metadata validation, YUV conversion (NV12, NV21, YUYV, UYVY, I420),
configurable color matrices with full/limited range, frame transforms reusing image
mechanisms, AI tensor preprocessing (HWC/CHW, RGB/BGR, UINT8/INT8/FLOAT32, scale/zero point),
bounded frame queue with drop accounting, synthetic frame generation and host demo.

## Files

- `core/lib/camera/camera.h`, `camera.c`
- `core/lib/camera/CMakeLists.txt`
- `core/lib/CMakeLists.txt` (registration)
- `quality/tests/host/camera/*`
- `quality/tests/host/CMakeLists.txt` (registration)
- `docs/testing/BH-MEDIA-P1-002B-perf.md`

## Verification

- Host GCC build: PASS.
- ASan/UBSan: PASS.
- Functional tests: PASS.
- Benchmark: see perf report.
"""