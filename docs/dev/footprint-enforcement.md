---
title: Footprint Enforcement
status: Draft
owner: Documentation Working Group
last_updated: 2026-12-27
tags:
  - docs
  - dev
see_also:
  - README.md
---
# Footprint Enforcement

Footprint enforcement is performed as part of target validation.

## Build-time checks

For a target with a `footprint_profile`, the build pipeline (`tools/build/footprint.py`) enforces:

1. `profile_id` exists in `delivery/configs/footprint/footprint_matrix.csv`.
2. Target `arch` matches the matrix row.
3. Target memory (from run config) satisfies `boot_min_ram_kb`.

It does not compare the protection model, and it does not measure the kernel: the numbers
in the matrix are goals. An industry pack with a `footprint` is also checked for the
protection model (`tools/pack_resolver/`).

## Rejection rules

A target is rejected when any of the following is true:

- The matrix file is missing.
- Unknown profile id.
- Arch/profile mismatch.
- RAM lower than `boot_min_ram_kb`.

## CI guidance

CI should run target validation across the ISA/profile matrix and fail fast on any footprint contract violations.

Suggested command:

```bash
python3 tools/build.py build --target-yaml delivery/targets/qemu/arm32_micro.yaml
```
