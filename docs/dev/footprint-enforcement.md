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

## Measured ELF and Linker-Map Enforcement (BH-KDS-001C)

In addition to the profile admission check above, [`tools/build/elf_measurement.py`](../../tools/build/elf_measurement.py) and [`tools/build/footprint.py`](../../tools/build/footprint.py) (`evaluate_target_footprint`) measure actual linked artifacts during packaging (`tools/package/packager.py` -> `footprint-report.json`) and product manifest generation (`tools/product/manifest.py` -> `product-manifest.json`):

1. **ELF32/ELF64 segment & section measurement** (`measure_elf_regions`, reusing `tools/bench/elf_footprint.py`):
   - Distinguishes `packaged_file_bytes`, `flash_storage_bytes` (including XIP vs RAM-loaded `PT_LOAD` segments), `physically_occupied_ram_bytes`, `static_lower_bound_ram_bytes`, `linker_padding_bytes`, `.text`/`.rodata`/`.data`/`.bss`/other `SHT_NOBITS` sections, `configured_reservations`, and `unknown_requirements` (`observed_runtime_allocations` is never guessed or coerced to zero).
   - Rejects malformed/truncated ELF files, arithmetic overflow, and overlapping `PT_LOAD` segments.
2. **Kernel memory-consumer attribution** (`attribute_kernel_memory`, reusing `tools/pack_resolver/artifacts.py`):
   - Attributes object files and LLD `.map` symbols across kernel subsystems (`per_cpu_storage`, `ipc_endpoints`, `pmm_vmm_metadata`, `trace_buffers`, `console_buffers`, `interrupt_descriptors`, `scheduler_structures`, `kernel_stacks`, `capability_metadata`, `personality_structures`, `unattributed`, etc.) and ranks the top 10 consumers.
3. **Board-region validation** (`validate_board_memory_regions`):
   - Checks `PT_LOAD` physical/virtual spans against declared RAM/Flash regions and forbidden/MMIO regions.
   - Emits explicit statuses: `PASS`, `FAIL`, `BLOCKED`, `NOT_RUN`, `NOT_VERIFIED`, and `REPORT_ONLY` (for aspirational budgets without strict board region enforcement).
4. **Regression comparison** (`compare_footprint_measurements`):
   - Requires valid, non-negative integer section and storage measurements; missing or malformed required metrics return `BLOCKED`, never a zero-valued comparison.
   - Reports deltas for `.text`, `.rodata`, `.data`, `.bss`, per-CPU storage, Flash, physical RAM, static lower-bound RAM, and packaged file size.
   - Enforces configurable growth thresholds on `.text`, `.bss`, `per_cpu_storage_bytes`, `packaged_file_bytes`, and `static_lower_bound_ram_bytes`.
   - Requires matching ELF architecture and complete `configuration` metadata in both reports. It compares board, target, memory profile, personality, CPU count, compiler, toolchain, and build options; missing or conflicting metadata returns `BLOCKED`. Git revision is intentionally not a compatibility key.

Packaging now adds normalized `configuration` metadata to each measured ELF
report using the resolved target, CMake cache, generated compiler metadata, and
generated configuration header. Git revision and tracked-worktree state are
recorded separately as provenance and are not compatibility keys. If required
build evidence is absent or contradictory, the package report records an
unavailable configuration rather than inventing values.

Developers can compare two package reports with
`python3 -m tools.build.footprint_comparison --baseline <report> --candidate
<report>`. The command invokes `compare_footprint_measurements()` directly,
prints text or deterministic JSON, and accepts explicit per-metric growth
limits. Without limits its result is `REPORT_ONLY`; incomplete or incompatible
evidence exits non-zero as `BLOCKED`, and exceeded configured limits exit
non-zero as `FAIL`. This opt-in command is not a mandatory build matrix or PR
gate. See the [BH-QA-016B review](../reviews/BH-QA-016B-FOOTPRINT-INTEGRATION.md)
for the integration evidence and current qualification status.

## Rejection rules

A target or manifest is rejected when any of the following is true:

- The matrix file is missing, profile ID is unknown, arch mismatches, or RAM is lower than `boot_min_ram_kb`.
- A strictly validated ELF crosses physical region boundaries, overlaps MMIO/forbidden regions, has overlapping `PT_LOAD` segments, or exceeds RAM/Flash budgets.
- A product manifest has `qualification.footprint == "FAIL"` or mismatched artifact hashes.

## CI guidance

CI should run target validation across the ISA/profile matrix and fail fast on any footprint contract violations:

```bash
python3 -m pytest -q tools/build/tests/ tools/bench/tests/ quality/tests/product/
python3 tools/build.py build --target-yaml delivery/targets/qemu/arm32_micro.yaml
```
