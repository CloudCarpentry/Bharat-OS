---
title: FB-007G Real Product SBOM and Release Evidence Review
status: Draft
owner: Tooling & Verification Working Group
last_updated: 2026-12-30
tags:
  - review
  - sbom
  - supply-chain
  - release
  - qualification
see_also:
  - ../guides/product-qualification.md
  - ../guides/product-sbom.md
  - ../guides/release-evidence.md
---

# FB-007G Real Product SBOM and Release Evidence Review

## Scope

FB-007G qualifies the existing FB-007E/F product SBOM and release evidence
pipeline against genuine builds of two direct target profiles:

- `x86_64_desktop_gui` (`delivery/targets/qemu/x86_64_desktop_gui.yaml`)
- `riscv32_rtos_mpu_headless`
  (`delivery/targets/qemu/riscv32_rtos_mpu_headless.yaml`)

The implementation adds only:

- `tools/product/manifest.py`: `generate_target_product_manifest` and an
  optional `pack_report_required` / `emulator_status` path in the existing
  generator;
- `tools/verify/qualify_product_evidence.py`: bounded runner over existing
  build, manifest, SBOM, release bundle and verifier interfaces;
- `quality/tests/product/test_target_product_manifest.py` and
  `quality/tests/tools/test_qualify_product_evidence.py`.

No kernel, allocator, scheduler, linker, bootloader, driver, personality,
crypto, LVGL, build-pipeline, pack-resolver or product-builder behavior was
changed. No generated build artifacts are committed.

## Toolchain and builds

Real release builds and packaging were run with a local LLVM/clang/lld 18.1.3,
CMake 4.5.2, Ninja 1.13.2 and QEMU 8.2.2 toolchain. Both `tools/build.py build`
and `tools/build.py package` returned exit code 0 for both targets.

## Clean-tree qualification results

This section is filled by the clean-tree qualification run after the
implementation commit. See `build/qualification/qualification-summary.json`
from that run; build outputs remain local and are not committed.

## Tests

- `python -m pytest -q quality/tests/product/test_target_product_manifest.py
  quality/tests/tools/test_qualify_product_evidence.py
  quality/tests/product/test_product_builder.py` passes.
- `python -m unittest discover -s tools/verify/tests -p 'test_*.py'` passes
  (140 tests, unchanged existing synthetic suite).

## Honest limitations

- Full strict release verification does not pass: licensing review, host and
  real-hardware testing, memory/resource budgets and link-map coverage remain
  incomplete. This PR does not weaken strict checks or relabel missing
  evidence.
- `init_module` and some userspace components have no linker map emitted by
  the existing build system, so product SBOM completeness remains `PARTIAL`.
  No synthetic map was added.
- `third_party/tf-psa-crypto` has no compiled sources because the vendored
  generator script is absent; its exclusion is proven from the compile
  database and the TF-PSA-Crypto 1.2.0 advisory remains tracked without
  product suppression.
- x86_64 GUI QEMU execution is BLOCKED in this environment (no display
  backend and QEMU runtime module path unavailable). RV32 smoke testing passes.
- Real hardware was not tested. No safety certification, legal compliance or
  commercial release claim is made.
