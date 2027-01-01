# BH-KDS-001C — Production Footprint Enforcement and Embedded Memory Qualification

**Branch:** `feature/bh-kds-001c-footprint-qualification` (base: `developer` at `ccebf03`)  
**Status:** Ready for Review  
**Scope:** ELF32/ELF64 segment & section measurement, LLD linker-map consumer attribution, board RAM/Flash region validation, Nirmaan/product-manifest integration, regression threshold enforcement, and embedded RV32/ARM32/ARM64/x86_64/RISC-V 64 memory qualification.

---

## 1. Implementation Summary

All measurement and enforcement extends existing repository tooling without introducing a competing ELF parser, product builder, or footprint framework:

- [`tools/build/elf_measurement.py`](../../tools/build/elf_measurement.py):
  - Reuses [`tools/bench/elf_footprint.py`](../../tools/bench/elf_footprint.py) (`analyze_artifact`) for ELF32/ELF64 validation and `PT_LOAD`/section extraction, and [`tools/pack_resolver/artifacts.py`](../../tools/pack_resolver/artifacts.py) (`read_elf`, `read_map_sizes`) for LLD `.map` parsing.
  - `measure_elf_regions()` separates:
    1. `packaged_file_bytes` (actual ELF file size)
    2. `flash_storage_bytes` (non-volatile load image bytes, including XIP `.text`/`.rodata` + `.data` LMA)
    3. `physically_occupied_ram_bytes` (deduplicated `PT_LOAD` RAM span)
    4. `static_lower_bound_ram_bytes` (RAM + external boot modules if known)
    5. `linker_padding_bytes` (alignment padding inside `PT_LOAD` segments)
    6. `configured_reservations` vs `observed_runtime_allocations` (`None`, never guessed) and `unknown_requirements`
  - `attribute_kernel_memory()` ranks the top 10 kernel memory consumers by RAM and file bytes.
  - `validate_board_memory_regions()` validates `PT_LOAD` segments against declared RAM/Flash and forbidden/MMIO regions, emitting explicit status codes: `PASS`, `FAIL`, `BLOCKED`, `NOT_RUN`, `NOT_VERIFIED`, `REPORT_ONLY`.
  - `compare_footprint_measurements()` enforces regression thresholds on `text_bytes`, `bss_bytes`, `per_cpu_storage_bytes`, `packaged_file_bytes`, and `static_lower_bound_ram_bytes`.
- [`tools/build/footprint.py`](../../tools/build/footprint.py): Preserves `validate_footprint_contract()` and adds `evaluate_target_footprint()`.
- [`tools/package/packager.py`](../../tools/package/packager.py): `_write_footprint_report()` now populates `footprint-report.json` with `status`, `elf_measurement`, `top_10_consumers`, and `region_validation`.
- [`tools/product/manifest.py`](../../tools/product/manifest.py): `generate_product_manifest()` embeds `footprint` in `resource_budgets` and `qualification.footprint`; `verify_product_manifest()` rejects manifests with `qualification.footprint == "FAIL"`.

---

## 2. Measured Architecture & Profile Matrix

All measurements below were collected from actual `configure -> build -> package` runs on this host (`clang` 18.1.3 / `ld.lld` 18.1.3):

| Target | Arch / Model | Packaged ELF (B) | Flash / Load (B) | Static RAM (B) | `.text` (B) | `.rodata` (B) | `.data` (B) | `.bss` (B) | Padding (B) | Configured RAM (B) | Remaining Headroom (B) | Boot Status |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|
| `riscv32_rtos_mpu_small_headless` | `riscv32` MPU | 710,804 | 528,100 | 1,338,404 | 486,868 | 40,480 | 752 | 742,392 | 63,127 | 3,932,160 (3.75 MiB) | 2,593,756 | **BOOT_PASS** (20/20 markers) |
| `arm32_rtos_mpu_headless` | `arm32` MPU | 697,212 | 521,216 | 1,216,648 | 480,612 | 37,016 | 888 | 687,724 | 6,311 | 268,435,456 | 267,218,808 | Not run (MPS3-AN536 requires QEMU >= 9.0; host has 8.2.2 -> `BLOCKED`) |
| `arm32_mmu_lite_headless` | `arm32` MMU-Lite | 713,860 | 541,088 | 4,575,008 | 500,448 | 36,656 | 640 | 4,025,580 | 7,587 | 536,870,912 | 532,295,904 | **BOOT_PASS** (5-target matrix) |
| `riscv32_mmu_lite_headless` | `riscv32` MMU-Lite | 731,084 | 545,220 | 4,636,492 | 504,588 | 39,952 | 676 | 4,045,408 | 41,187 | 536,870,912 | 532,234,420 | **BOOT_PASS** (5-target matrix) |
| `arm64_industrial_monitor_headless` | `arm64` MMU-Lite RT | 677,240 | 471,768 | 1,556,008 | 428,720 | 41,760 | 1,288 | 1,031,296 | 48,847 | 67,108,864 | 65,552,856 | **BOOT_PASS** (17/17 markers) |
| `x86_64_desktop_headless` | `x86_64` Full MMU | 675,536 | 537,890 | 6,852,550 | 486,218 | 50,296 | 1,372 | 6,305,328 | 5,239 | 536,870,912 | 530,018,362 | **BOOT_PASS** (5-target matrix) |
| `arm64_desktop_headless` | `arm64` Full MMU | 705,312 | 497,560 | 6,845,160 | 452,720 | 43,552 | 1,288 | 6,319,696 | 23,807 | 1,073,741,824 | 1,066,896,664 | **BOOT_PASS** (5-target matrix) |
| `riscv64_desktop_headless` | `riscv64` Full MMU | 612,112 | 391,648 | 6,743,036 | 341,252 | 48,792 | 1,604 | 6,282,000 | 64,531 | 536,870,912 | 530,127,876 | **BOOT_PASS** (5-target matrix) |
| `x86_64_desktop_headless_linux` | `x86_64` Full MMU (Linux) | 776,528 | 629,938 | 7,173,974 | 547,674 | 80,888 | 1,372 | 6,534,704 | 5,239 | 536,870,912 | 529,696,938 | Packaged (`NOT_RUN` in QEMU) |
| `arm64_desktop_smp_headless` | `arm64` Full MMU SMP | 705,312 | 497,560 | 6,845,160 | 452,720 | 43,552 | 1,288 | 6,319,696 | 23,807 | 1,073,741,824 | 1,066,896,664 | Packaged (`NOT_RUN` in QEMU) |

---

## 3. Top-10 Kernel Memory Consumers (`riscv32_rtos_mpu_small_headless`)

Attributed from `kernel.map` (1,275,348 bytes of attributed+unattributed ELF sections):

| Rank | Subsystem Category | RAM (B) | % of Kernel Sections | File (B) |
|---:|---|---:|---:|---:|
| 1 | `per_cpu_storage` (`g_cpu_locals`) | 299,340 | 23.47% | 76 |
| 2 | `unattributed` (linker/arch/core misc) | 201,842 | 15.83% | 858,151 |
| 3 | `pmm_vmm_metadata` (`g_pmm_cores`, `g_mon_vm_core_states`, `slab_caches`) | 201,298 | 15.78% | 116,724 |
| 4 | `ipc_endpoints` (`g_endpoints`, `g_channels`, `g_urpc_channels`) | 109,124 | 8.56% | 35,800 |
| 5 | `interrupt_descriptors` (`g_irq_descriptors`, HAL IRQ) | 98,609 | 7.73% | 11,112 |
| 6 | `scheduler_structures` | 84,570 | 6.63% | 69,578 |
| 7 | `boot_and_fdt` | 61,552 | 4.83% | 32,036 |
| 8 | `capability_metadata` (`g_cap_bootstrap_cspaces`) | 50,605 | 3.97% | 44,856 |
| 9 | `test_support` (`k_test_support`) | 36,372 | 2.85% | 35,888 |
| 10 | `drivers_and_services` | 33,173 | 2.60% | 25,436 |

On desktop/full-MMU builds (`x86_64_desktop_headless`, `arm64_desktop_headless`), `g_cpu_locals` scales to ~2.39 MiB and `g_trace_rings` + `g_console_ring` add ~677 KiB.

---

## 4. Embedded Memory Qualification (`riscv32_rtos_mpu_small_headless`)

Probing the built `riscv32_rtos_mpu_small_headless` ELF (`1,338,404` bytes static kernel RAM + `124,864` bytes `init_module.bin`) across QEMU RAM sizes:

| Memory Config | Outcome | Exact Blocking Mechanism Observed |
|---|---|---|
| **3.75 MiB (`3840K`)** | **BOOT_PASS** | All 20 boot markers observed. |
| **3 MiB (`-m 3M`)** | **FAIL (Halt)** | Kernel boots early init but halts/panics because `BHARAT_USER_IMAGE_BASE=0x80280000` + `BHARAT_MPU_USER_SIZE=0x100000` (1 MiB) extends to `0x80380000` (3.5 MiB above `0x80000000`), exceeding 3 MiB RAM. |
| **2 MiB (`-m 2M`)** | **FAIL (QEMU ROM overlap)** | QEMU rejects load before execution: FDT at `0x80000000..0x8000113e` overlaps `kernel.elf` segment 0 (`0x80000000..0x80076dd4`), and `init_module.bin` at `0x80100000..0x8011e7c0` overlaps `kernel.elf` `.bss` segment 3 (`0x80081000..0x80147000`). |
| **1 MiB (`-m 1M`)** | **FAIL (Exceeds RAM)** | Static kernel RAM alone is `1.28 MiB` (`1,338,404` B > `1,048,576` B); `init_module.bin` also collides with `kernel.elf` segments 1 & 2. |
| **512 KiB (`-m 512K`)** | **FAIL (Exceeds RAM)** | `.text` alone (`486,868` B) + `.rodata` (`40,480` B) + `.bss` (`742,392` B) exceeds 512 KiB by >2.5x. |

---

## 5. Ranked Next Optimization Recommendations

1. **Profile-size `g_cpu_locals` (`per_cpu_storage`, 299 KiB on RV32 MPU / 2.39 MiB on MMU-Lite/Full)**: Gate `MAX_CPUS` and per-CPU array sizes (`g_core_fabrics`, `g_mon_vm_core_states`) to `BHARAT_MAX_CPUS=1` on single-CPU embedded MPU profiles.
2. **Profile-size `g_endpoints` / `g_channels` (`ipc_endpoints`, 109 KiB on RV32 MPU / 1.14 MiB on desktop)**: Introduce an embedded IPC endpoint/channel capacity profile knob (`S0`/`S1` vs `S3`).
3. **Exclude `k_test_support` from release/micro builds (36 KiB on RV32 MPU)**: Gate `k_test_support` on `BHARAT_ENABLE_KERNEL_SELFTESTS` when targeting strict S0/S1 budgets.
4. **Compact `g_irq_descriptors` (98 KiB on RV32 MPU)**: Bound IRQ descriptor table size to board-manifest IRQ count (BH-KDS-004).
5. **XIP Flash + Tighter RV32/ARM32 Linker Layout (BH-MICRO-001)**: Place `.text`/`.rodata` in XIP flash (`~527 KiB`) and relocate `BHARAT_USER_IMAGE_BASE` / `init_module.bin` so RAM only holds `.data` + `.bss` + stacks + user MPU region.
