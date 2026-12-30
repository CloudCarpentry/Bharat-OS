---
title: Real Product Qualification (FB-007G)
status: Draft
owner: Tooling & Verification Working Group
last_updated: 2026-12-30
tags:
  - docs
  - guides
  - sbom
  - supply-chain
  - release
see_also:
  - ../reviews/FB-007G-REAL-PRODUCT-EVIDENCE.md
  - ../guides/product-sbom.md
  - ../guides/release-evidence.md
  - ../guides/sbom-generation.md
  - ../guides/vulnerability-assessment.md
  - ../roadmap/PRODUCT-DELIVERY-ROADMAP.md
---

# Real Product Qualification (FB-007G)

`tools/verify/qualify_product_evidence.py` is a bounded automation wrapper that
runs the existing product supply-chain tools against genuine target builds:

- `tools/build.py` for target build and packaging (optional, `--build`)
- `tools/product/manifest.py` output for a target-bound product manifest
- `tools/verify/generate_sbom.py` for the repository-level SPDX SBOM
- `tools/verify/generate_product_sbom.py` for the per-target product SBOM
- `tools/verify/generate_release_bundle.py` for the release evidence bundle
- `tools/verify/verify_release_bundle.py` for integrity verification

It does not introduce a second SBOM, licensing or vulnerability authority. It
does not sign or publish a release, and it does not turn missing evidence into
`PASS`.

> **Scope statement:** The output is factual build and repository evidence only.
> It is not a safety certification, legal compliance conclusion or commercial
> release approval.

## Prerequisites

Generate real builds first with the normal repository toolchain, for example:

```bash
python tools/build.py build \
    --target-yaml delivery/targets/qemu/x86_64_desktop_gui.yaml --mode release
python tools/build.py package \
    --target-yaml delivery/targets/qemu/x86_64_desktop_gui.yaml
python tools/build.py build \
    --target-yaml delivery/targets/qemu/riscv32_rtos_mpu_headless.yaml --mode release
python tools/build.py package \
    --target-yaml delivery/targets/qemu/riscv32_rtos_mpu_headless.yaml
```

If you want component-selection evidence derived from the compile database, run:

```bash
ninja -C build/x86_64-dev -t compdb > build/x86_64-dev/compile_commands.json
ninja -C build/riscv32-qemu-mmu-lite-headless -t compdb > \
    build/riscv32-qemu-mmu-lite-headless/compile_commands.json
```

The qualification script requires PyYAML because the target manifest helper
reads the target YAML. The SBOM, release bundle and verifier tools remain
stdlib-only.

## Usage

Run from the repository root on a clean checkout for clean provenance:

```bash
python tools/verify/qualify_product_evidence.py \
    --target delivery/targets/qemu/x86_64_desktop_gui.yaml \
    --target delivery/targets/qemu/riscv32_rtos_mpu_headless.yaml \
    --output-root build/qualification \
    --now 2026-12-30T00:00:00Z \
    --include-qemu-evidence
```

Options:

- `--build` runs `tools/build.py build` and `tools/build.py package` for each
  target before evidence generation.
- `--compdb` writes `compile_commands.json` with `ninja -t compdb`.
- `--include-qemu-evidence` converts existing
  `build/evidence/<target>_evidence.json` smoke results into the release
  bundle `test-results.json` input.
- `--repository-sbom PATH` reuses an existing repository SBOM instead of
  generating one.
- `--release-version VERSION` overrides the release version passed to the
  release bundle generator.
- `--output-root` must be absent or empty; the tool refuses to mix runs.

Exit status is `0` only when every target produced a release bundle whose
integrity verifies and whose ZIP has no findings. Verification integrity is
separate from release readiness: a bundle can verify with `integrity_verified:
true` while its overall qualification is `PARTIAL` or `BLOCKED` and strict
mode is `false`.

## Target-bound product manifest

`tools/product/manifest.py` keeps the existing pack-backed
`generate_product_manifest` behavior and adds
`generate_target_product_manifest` for direct target profiles that have no
industry pack. The new helper:

- reuses existing artifact collection, configuration hashing, git provenance
  and toolchain version helpers;
- uses the target YAML as the `product.pack` and `provenance.pack_sha256`
  source, and records `compatibility: NOT_APPLICABLE_TARGET_ONLY`;
- derives the memory model from `generated/include/bharat_config.h`, and
  execution, personality and runtime values from the target YAML or
  `generated/build-configuration.json`;
- reads the release version from `delivery/release/manifest/os-release.json`;
- sets `pack_report_required=False` because non-pack target packaging emits
  `run-manifest.json` and `init_module` without `pack-report.json`.

A target-bound manifest is not a substitute for `nirmaan product verify`, which
remains the pack-backed verifier.

## Supplemental evidence

`qualify_product_evidence.py` derives supplemental evidence only from facts
present in the real build:

- an explicit `linker_maps` entry when a real `kernel/kernel.map` exists and
  the manifest does not already declare a map (resolves `kernel.elf` versus
  `kernel.elf32` ambiguity);
- a `component_selection` `EXCLUDED` entry for `third_party/lvgl` only when
  `CMakeCache.txt` sets `BHARAT_UI_LVGL=OFF` and `compile_commands.json`
  contains no LVGL source;
- a `component_selection` `EXCLUDED` entry for `third_party/tf-psa-crypto`
  only when the compile database has no TF-PSA-Crypto sources and the vendored
  `upstream/scripts/generate_driver_wrappers.py` is absent (the source tree
  configures an empty INTERFACE target in that case).

No map, symbol or classification is invented. If build outputs do not support
a claim, the corresponding evidence stays missing and the product SBOM remains
`PARTIAL`.

## QEMU and test evidence

When `--include-qemu-evidence` is set, existing `tools/build.py run --smoke`
evidence is mapped to `qemu_testing`:

- passing smoke evidence becomes `PASS`;
- output showing a missing display backend or missing QEMU runtime module
  becomes `BLOCKED`, not a product failure;
- other failures become `FAIL`;
- no evidence becomes `NOT_RUN`.

`host_testing` is `NOT_RUN` and `real_hardware_testing` is `NOT_TESTED` unless
real host and hardware runs are added separately.

## Output layout

```text
build/qualification/
  qualification-summary.json
  repository-sbom.spdx.json
  logs/repository-sbom.log
  <target_name>/
    logs/
    supplemental-evidence.json
    product.spdx.json
    product-evidence.json
    test-results.json          # with --include-qemu-evidence
    release-evidence/
    release-evidence.zip
    verifier-report.json
```

Each target summary records artifact SHA-256 values, product identity and
configuration hashes, component classifications, TF-PSA-Crypto 1.2.0 advisory
tracking, gate statuses, strict violation count and verifier results.
