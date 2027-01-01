# BH-MICRO-005A — Protected Native Application Flash/XIP Foundation

**Branch:** `feature/bh-micro-005a-user-xip-foundation`  
**Base:** `origin/developer` (`dec4dd8`, including PR #1313)  
**Date:** 2026-12-30  

---

## 1. Executive Summary

BH-MICRO-005A establishes the validated foundation for executing native Bharat-OS applications directly in place from immutable executable Flash (`R+X` / `R`), with separate private SRAM (`R+W`, non-executable) for writable `.data`, `.bss`, and stacks.

![Current MPU execution vs Proposed XIP execution](../assets/architecture/memory/app-xip-vs-ram-execution.svg)

---

## 2. WP1 — Application Loader Architecture Analysis

Audited [`core/kernel/src/process/user_image_loader.c`](../../core/kernel/src/process/user_image_loader.c), [`core/lib/elf/elf_load_plan.c`](../../core/lib/elf/elf_load_plan.c), and [`core/kernel/src/mm/mpu_user_window.c`](../../core/kernel/src/mm/mpu_user_window.c):

| Loader Responsibility | Current Implementation | Assumption Blocking Separate Flash + SRAM |
|---|---|---|
| Address-range validation | `bh_elf_generate_load_plan_for_machine()` (`elf_load_plan.c:151`) | Requires every `PT_LOAD` segment to lie inside a single contiguous `[user_base, user_limit)` range |
| RAM reservation | `loader_place_image()` (`user_image_loader.c:116-133`) | Requires `ET_DYN` (`position_independent`), sums `0..image_end` (including `.text` & `.rodata`) + `3 * PAGE_SIZE` + `64 KiB` stack into one `mpu_user_window_claim()`, and shifts all segments + `entry_point` by `aspace->user_base` |
| Code/rodata/data copy & BSS clear | `loader_back_piece()` -> `loader_fill()` (`user_image_loader.c:96-110, 145-151`) | Copies all segments (including `PF_R | PF_X` `.text` and `PF_R` `.rodata`) into RAM and calls `hal_cpu_write_back_code()` |
| MPU/PMP mapping | `loader_piece()` + `prot_domain_map_region()` (`user_image_loader.c:136-151`) | Maps 1:1 `phys == virt` pieces inside `aspace->user_base..user_limit` only |
| Release & rollback | `loader_free_piece()` (`user_image_loader.c:153-155`) | Unmaps MPU regions on rollback; `aspace->user_base` block released on `aspace` destruction |

- **MMU_FULL / MMU_LITE vs. MPU_ONLY**: Non-MPU builds allocate 4 KiB physical pages via `pmm_alloc_page_ex()`, charge `mem_account_charge()`, and map virtual -> physical with `VM_REGION_FLAG_OWNS_PAGES`. MPU builds use 1:1 physical=virtual addressing and power-of-two PMP/MPU regions.

---

## 3. WP2 — Native XIP Image Format & Reusable Validation

Implemented [`validate_xip_application_image()`](../../tools/build/elf_measurement.py) in `tools/build/elf_measurement.py` using standard ELF32/ELF64 `PT_LOAD` conventions (no new executable format or syscall ABI):
- **Flash segments (`!PF_W`)**: VMA must lie inside `[flash_origin, flash_origin + flash_size)`, and `entry_point` must lie inside an executable (`PF_X`) Flash segment.
- **SRAM segments (`PF_W`)**: VMA must lie inside `[sram_origin, sram_origin + sram_size)`; if `file_bytes > 0` (initialized `.data`), LMA (`paddr`) must lie inside Flash.
- **Hard rejections**: W^X violations (`PF_W | PF_X`), entry points outside executable Flash, out-of-range Flash/SRAM segments, overlapping VMA or Flash LMA intervals, integer overflow, `p_vaddr % p_align != p_offset % p_align` or `min_region_align` violations, and exceeding `max_mpu_regions` (segments + SRAM stack region).
- **PIC / GOT / Relocations**: XIP applications with multiple private SRAM instances require PIC/GOT-relative or `gp`-relative (`-msmall-data-limit` / GOT in SRAM) data addressing so immutable Flash `.text` never embeds hardcoded SRAM addresses.

---

## 4. WP3 — Protected Native Application Execution Fixture (`sifive_e`)

Implemented [`rv32_user_xip_fixture.S`](../../quality/tests/board/fixtures/rv32_user_xip_fixture.S), [`rv32_user_xip_fixture.c`](../../quality/tests/board/fixtures/rv32_user_xip_fixture.c), and [`test_user_xip_fixture.py`](../../quality/tests/board/test_user_xip_fixture.py) on `qemu-system-riscv32 -machine sifive_e` (`hifive1_rev_b`: Flash `0x20000000`, DTIM SRAM `0x80000000`).

> **Scope Note**: This is a minimal freestanding bare-metal Flash/XIP + PMP protection fixture, **not** a complete Bharat-OS process-runtime qualification.

Verified properties observed at runtime:
1. `USER_XIP_FIXTURE: FLASH_EXEC_OK` — `auipc` confirms U-mode execution directly from Flash (`0x20000000+`).
2. `USER_XIP_FIXTURE: RODATA_FLASH_OK` — `const` data resides in Flash (`>= 0x20000000`), outside SRAM.
3. `USER_XIP_FIXTURE: DATA_COPY_OK` & `BSS_ZERO_OK` — initialized data and zeroed BSS live in private SRAM.
4. `USER_XIP_FIXTURE: STACK_SRAM_OK` — U-mode stack lives inside the active instance's 4 KiB SRAM window.
5. `USER_XIP_FIXTURE: UMODE_EXEC_OK` — executes in unprivileged RISC-V U-mode (`mret` with `MPP=0`).
6. `USER_XIP_FIXTURE: DUAL_INSTANCE_OK` — two independent 4 KiB SRAM instances (`0x80001000`, `0x80002000`) share the single immutable Flash `xip_app_entry()` with isolated writable state.
7. `USER_XIP_FIXTURE: PMP_FAULTS_ENFORCED_OK` — U-mode attempts to write immutable Flash (`0x20000000`), read the other instance's SRAM (`0x80002000`), and execute writable SRAM (`W^X`) all trap with RISC-V PMP access faults (`mcause` 7, 5, 1).

---

## 5. WP4 — Kernel Integration Design (BH-MICRO-005B)

1. **Executable-Image Capability**: Extend `bh_user_image_t` metadata (internal kernel struct, no syscall ABI change) to distinguish `FLASH_XIP` vs `RAM_COPIED` backing, keeping Flash assets immutable (`VM_PROT_READ | VM_PROT_EXEC`).
2. **Load Plan (`elf_load_plan.c`)**: Allow two-window plans on `MPU_ONLY`: immutable Flash segments verified in-place against board Flash bounds, and writable `.data`/`.bss`/stack segments placed in `mpu_user_window_claim()`.
3. **Loader & Process Manager**: Map Flash segments directly (`prot_domain_map_region` with `R+X` / `R`, zero RAM copy), allocate only `.data` + `.bss` + stack in `mpu_user_window`, copy initialized `.data` from Flash LMA, and charge `mem_account_charge()` only for SRAM bytes.
4. **Transactional Rollback**: On any PMP/MPU exhaustion or fault, unmap Flash + SRAM regions and release the `mpu_user_window` block; never silently fall back to `R+W+X` or unisolated mappings.

---

## 6. WP5 — Memory & Startup Measurements (`rv32_user_xip_fixture.elf`)

| Metric | Copied-RAM Model | Flash/XIP Model | Savings / Notes |
|---|---:|---:|---|
| Application `.text` (code) | 802 B (RAM) | 802 B (Flash XIP) | **-802 B SRAM** |
| Application `.rodata` (constants) | 308 B (RAM) | 308 B (Flash XIP) | **-308 B SRAM** |
| Initialized `.data` | 0 B | 0 B (app instances: 8 B) | Only `.data` copied at startup |
| `.bss` | 8 B (SRAM) | 8 B (SRAM) | Same |
| Stack (per instance in fixture) | 4,096 B (SRAM) | 4,096 B (SRAM) | Same |
| Total Flash consumed | 1,454 B | 1,454 B | — |
| Total SRAM consumed (1 instance) | 5,214 B+ | 4,104 B | **-1,110 B** (`-21.3%` on tiny fixture; scales to `-100%` of `.text`/`.rodata` on real apps) |
| PMP regions required | 2–3 | 4 (`Flash R+X`, `Flash R`, `SRAM R+W`, `Stack`) | Within 8-region RV32 PMP limit |

*Performance note*: Flash XIP avoids copying `.text`/`.rodata` into RAM at launch, but physical hardware Flash wait states and instruction-cache hit rates (unlike zero-wait-state SRAM) must be benchmarked per MCU.

---

## 7. WP6 — Verification Evidence

| Gate | Command | Status | Detail |
|---|---|---|---|
| Protected XIP fixture, handoff, board & footprint pytest | `python3 -m pytest quality/tests/board/ tools/build/tests/test_footprint.py -v` | `PASS` | 37/37 passed (including `sifive_e` U-mode PMP XIP fixture & negative XIP validator tests) |
| Host loader & MPU regression | `ctest --test-dir build/host-test -R "user_image_loader\|mpu_user_window" --output-on-failure -V` | `PASS` | 4/4 passed (`host_test_user_image_loader_mmu`, `host_test_user_image_loader_mpu`, `host_test_mpu_user_window`, `host_test_mpu_user_window_small`) |
| RV32 3 MiB regression | `python3 tools/build.py all --target-yaml delivery/targets/qemu/riscv32_rtos_mpu_3m_headless.yaml --smoke` | `PASS` | All 20 required boot contract markers observed |
| RV32 2.5 MiB regression | `python3 tools/build.py all --target-yaml delivery/targets/qemu/riscv32_rtos_mpu_2p5m_headless.yaml --smoke` | `PASS` | All 20 required boot contract markers observed (`online_cpu_count: 1`) |
| 5-Arch QEMU smoke matrix | `python3 tools/run_qemu_matrix.py --headless --smoke --all-arch` | `PASS` | `x86_64`, `arm64`, `arm32`, `riscv64`, `riscv32` all `BOOT_PASS (PASS)` |
| Syscall ABI check | `python3 tools/abi/syscall_abi.py --check` | `PASS` | Clean |
| Agent verification linters | `python3 tools/agents/verify.py --changed-files ...` | `PASS` | `VERDICT: Verification PASSED` |
