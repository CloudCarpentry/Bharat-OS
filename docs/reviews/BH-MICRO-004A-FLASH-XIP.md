# BH-MICRO-004A — Flash/XIP Execution, ROM/RAM Separation and Compact Embedded Boot Layout

**Branch:** `feature/bh-micro-004a-flash-xip`  
**Base:** `origin/developer` (`d7b279ff`)  
**Date:** 2026-12-30  

---

## 1. Executive Summary

BH-MICRO-004A establishes ROM/Flash and SRAM separation across Bharat-OS linker templates and RV32 startup assembly, promotes the **2.5 MiB (`2560K`) RISC-V 32 MPU** configuration to a canonical repository target, validates a genuine **Flash/XIP startup fixture** on `qemu-system-riscv32 -machine sifive_e`, adds SMP concurrency stress tests for `mpu_user_window`, and documents the exact remaining blockers for 2 MiB QEMU `virt` and MCU boards.

Key outcomes:
- **Canonical 2.5 MiB Target (`PASS`)**: [`delivery/targets/qemu/riscv32_rtos_mpu_2p5m_headless.yaml`](../../delivery/targets/qemu/riscv32_rtos_mpu_2p5m_headless.yaml) boots and passes all 20 `riscv32_rtos_mpu_headless` boot contract markers (`RT_RUNTIME: STABLE`, duration `11.14s`), while preserving `riscv32_rtos_mpu_3m_headless.yaml`.
- **Genuine Flash/XIP Startup Fixture (`PASS`)**: [`quality/tests/board/fixtures/rv32_xip_startup.S`](../../quality/tests/board/fixtures/rv32_xip_startup.S) + [`rv32_xip_startup_fixture.c`](../../quality/tests/board/fixtures/rv32_xip_startup_fixture.c) linked with the generated `hifive1_rev_b` (`riscv32_mcu.ld.in`) script executes `.text`/`.rodata` from Flash (`0x20000000`), copies `.data` from Flash LMA (`__data_load`) to DTIM SRAM VMA (`0x80000000`), clears `.bss`, and prints `XIP_FIXTURE: FLASH_TEXT_OK`, `XIP_FIXTURE: DATA_COPY_OK`, `XIP_FIXTURE: BSS_ZERO_OK`, `XIP_FIXTURE: PASS` on `qemu-system-riscv32 -machine sifive_e`.
  - **Explicit Scope Label**: This is a minimal bare-metal Flash/XIP startup fixture, **not** a full Bharat-OS kernel boot on 16 KiB DTIM.
- **2 MiB (`2048K`) QEMU `virt` Target (`BLOCKED`)**: Remains blocked by QEMU FDT placement collision and insufficient contiguous SRAM headroom (see Section 5).
- **Renode MCU Simulation (`BLOCKED`)**: `renode` is not installed in this environment.

---

## 2. Canonical 2.5 MiB RV32 MPU Qualification & ELF Footprint

Measured from `build/riscv32-qemu-mmu-lite-headless/kernel/kernel.elf` built for `delivery/targets/qemu/riscv32_rtos_mpu_2p5m_headless.yaml` (`memory: 2560K`, `BHARAT_USER_IMAGE_BASE: 0x80160000`, `BHARAT_MPU_USER_SIZE: 0xE0000`):

| Metric | Measured Value (Bytes) | Measured Value (KiB) |
|---|---:|---:|
| `.text` (executable code) | 469,800 | 458.8 |
| `.rodata` | 37,240 | 36.4 |
| `.got` | 48 | 0.0 |
| `.data` | 540 | 0.5 |
| `.sdata` | 152 | 0.1 |
| `.sbss` | 736 | 0.7 |
| `.bss` | 364,920 | 356.4 |
| `.pstore` (NOLOAD) | 4,096 | 4.0 |
| `alloc_section_memory_bytes` | 877,533 | 857.0 |
| `load_segment_memory_bytes_raw` | 883,920 | 863.2 |
| Alignment padding (load segments − alloc sections) | 6,387 | 6.2 |
| `kernel.elf` file size | 630,784 | 616.0 |

- **Kernel physical span**: `0x80000000` – `0x800D1000` (`836 KiB` end address).
- **Flash/XIP potential savings**: Moving `.text` + `.rodata` (`507,040` bytes = `495.2 KiB`) to executable Flash leaves `370,492` bytes (`361.8 KiB`) of static SRAM (`.got`, `.data`, `.sdata`, `.sbss`, `.bss`, `.pstore`), with `692` bytes of initialized data copied from Flash LMA to SRAM VMA at startup.
- **Evidence JSON**: `build/evidence/riscv32_rtos_mpu_2p5m_headless_evidence.json` (`final_classification: PASS`, `online_cpu_count: 1`, `duration: 11.14s`).

---

## 3. ROM/Flash vs. SRAM Separation & Startup Changes

1. **Linker Templates**:
   - [`delivery/linker/templates/riscv32_mcu.ld.in`](../../delivery/linker/templates/riscv32_mcu.ld.in): Added `.app_images` (Flash-resident immutable application image section), `.pstore` (NOLOAD persistent storage), `.heap` (NOLOAD), `PROVIDE(__global_pointer$ = __data_start + 0x800)`, `__flash_end`, Flash overflow assertion (`__flash_end <= ORIGIN(FLASH) + LENGTH(FLASH)`), and LMA/VMA overlap assertion (`__data_load + (__data_end - __data_start) <= ORIGIN(RAM)` or `>= ORIGIN(RAM) + LENGTH(RAM)`).
   - [`delivery/linker/templates/cortex_m.ld.in`](../../delivery/linker/templates/cortex_m.ld.in): Added `.app_images`, `__flash_end`, Flash overflow assertion, and LMA/VMA overlap assertion.
   - [`delivery/linker/templates/riscv32_sv32.ld.in`](../../delivery/linker/templates/riscv32_sv32.ld.in) & [`core/kernel/linker_riscv32.ld`](../../core/kernel/linker_riscv32.ld): Exported `__data_start`, `__data_end`, and `__data_load = LOADADDR(.data)`.
2. **RV32 Startup (`core/arch/riscv/riscv32/boot/boot.S`)**:
   - Added Flash LMA (`__data_load`) to SRAM VMA (`__data_start`..`__data_end`) word copy loop prior to `.bss` clearing, guarded by `beq t0, t1, .Ldata_copy_done` so RAM-loaded `virt` images incur zero copy overhead.
3. **Flash-Resident Executable Images**:
   - Existing `vm_object` / `cap_cspace` executable-image capabilities require no permanent ABI changes in this PR. Direct Flash XIP for userland applications requires W^X-compliant MPU/PMP region programming (`R+X` Flash window + separate private SRAM `.data`/`.bss`/stack window) and is deferred to a dedicated loader design review.

---

## 4. MPU User-Window SMP & Lifecycle Validation

Extended [`quality/tests/host/mm/test_mpu_user_window.c`](../../quality/tests/host/mm/test_mpu_user_window.c) with a 4-thread `pthread` SMP contention test exercising concurrent `bh_mpu_window_claim_range` / `bh_mpu_window_release_range`, spin-guard serialization, reuse of recently released blocks, and zero-leak accounting across 200 iterations per thread.
- Host CTest (`host_test_mpu_user_window`, `host_test_mpu_user_window_small`): `PASS` (`mpu_window_claim_release_ns: p50=52 p95=64 p99=82 max=170`).
- Host ASan + UBSan (`-fsanitize=address,undefined -lpthread`): `PASS` (`mpu_window_claim_release_ns: p50=112 p95=1817 p99=3421 max=51528`).

---

## 5. Remaining 2 MiB & MCU Board Blockers

| Target / Board | Status | Exact Blocker |
|---|---|---|
| `riscv32` QEMU `virt` `2048K` (`2 MiB`) | `BLOCKED` | Kernel (`0x80000000..0x800D1000`, 836 KiB) + `BHARAT_MPU_USER_SIZE=0xE0000` (896 KiB) leaves 316 KiB for PMM/heap, initrd boot modules, and QEMU's auto-placed FDT (`~0x801FE000`), which collides with `user_window` (`0x80120000..0x80200000`). |
| `hifive1_rev_b` (4 MiB Flash, 16 KiB DTIM) | `BLOCKED` (full kernel) / `PASS` (XIP fixture) | Full kernel static SRAM (`.got` + `.data` + `.sdata` + `.sbss` + `.bss` + `.pstore` = `361.8 KiB`) exceeds 16 KiB DTIM by `345.8 KiB`. Minimal XIP startup fixture passes on QEMU `sifive_e`. |
| `stm32f407_discovery` (1 MiB Flash, 128 KiB SRAM, 64 KiB CCM) | `BLOCKED` | Full kernel static SRAM (`361.8 KiB`) exceeds 128 KiB SRAM + 64 KiB CCM (`192 KiB` total) by `169.8 KiB`; Renode is also not installed (`BLOCKED`). |

---

## 6. Verification Evidence

| Gate / Check | Command | Status | Detail |
|---|---|---|---|
| Board & XIP layout tests | `python3 -m pytest quality/tests/board/ -v` | `PASS` | 23/23 passed (including `sifive_e` XIP fixture & negative linker/layout tests) |
| Footprint tests | `python3 -m pytest tools/build/tests/test_footprint.py -v` | `PASS` | 8/8 passed |
| Host MPU user-window tests | `ctest --test-dir build/host-test -R "mpu_user_window" --output-on-failure -V` | `PASS` | 2/2 passed (`host_test_mpu_user_window`, `host_test_mpu_user_window_small`) |
| Host MPU ASan + UBSan | `gcc -fsanitize=address,undefined ... test_mpu_user_window.c -lpthread` | `PASS` | 0 sanitizer errors |
| 3 MiB RV32 MPU smoke | `python3 tools/build.py all --target-yaml delivery/targets/qemu/riscv32_rtos_mpu_3m_headless.yaml --smoke` | `PASS` | All 20 boot contract markers observed |
| 2.5 MiB RV32 MPU smoke | `python3 tools/build.py all --target-yaml delivery/targets/qemu/riscv32_rtos_mpu_2p5m_headless.yaml --smoke` | `PASS` | All 20 boot contract markers observed (`online_cpu_count: 1`) |
| 5-Arch QEMU smoke matrix | `python3 tools/run_qemu_matrix.py --headless --smoke --all-arch` | `PASS` | `x86_64`, `arm64`, `arm32`, `riscv64`, `riscv32` all `BOOT_PASS (PASS)` |
| Syscall ABI check | `python3 tools/abi/syscall_abi.py --check` | `PASS` | Clean |
| Agent linters & SMP smoke | `python3 tools/agents/verify.py --smp-smoke --changed-files ...` | `BLOCKED` (partial) | All linters `PASS`; 13/14 SMP targets `PASS` (`online_cpu_count: 4`); `SMP: ARM32 MPU` `BLOCKED` (QEMU 8.2.2 < 9.0) |
| Renode board simulation | `./nirmaan verify --all-boards` | `BLOCKED` | Board manifests `PASS`; `renode` binary not installed |
