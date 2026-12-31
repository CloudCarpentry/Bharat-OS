# BH-MICRO-005B — Native Flash/XIP Application Loader Integration

**Branch:** `feature/bh-micro-005b-native-xip-loader`  
**Base:** `origin/developer` (`2dd77ba`, including PR #1314 and PR #1315)  
**Date:** 2026-12-30  

---

## 1. Executive Summary

BH-MICRO-005B integrates Flash/XIP executable backing (`BH_IMAGE_BACKING_FLASH_XIP`) and protected two-window loading into the Bharat-OS native application loader ([`user_image_loader.h`](../../core/kernel/include/process/user_image_loader.h), [`user_image_loader.c`](../../core/kernel/src/process/user_image_loader.c)), while preserving `BH_IMAGE_BACKING_RAM_COPIED` as the default path for all existing MMU, MPU, and foreign-personality targets.

![Native Flash/XIP Application Loader Architecture](../assets/architecture/memory/native-xip-loader-architecture.svg)

---

## 2. Architecture & Security Implementation (WP1–WP4)

1. **Internal Backing Representation (`user_image_loader.h`)**:
   - Added `bh_image_backing_t` (`BH_IMAGE_BACKING_RAM_COPIED = 0`, `BH_IMAGE_BACKING_FLASH_XIP = 1`), `BH_USER_IMAGE_XIP_TRUSTED`, and `flash_base` / `flash_size` fields on `bh_user_image_t`.
   - Zero-initialized callers default to `BH_IMAGE_BACKING_RAM_COPIED`. No syscall numbers, UAPI structs, or capability ABI layouts were changed.
2. **Trust & Bounds Validation (`loader_validate_xip_backing`)**:
   - Rejects untrusted backing (`!(flags & BH_USER_IMAGE_XIP_TRUSTED)` -> `K_ERR_DENIED`).
   - Rejects null/zero or out-of-bounds `[bytes, bytes + size)` outside `[flash_base, flash_base + flash_size)` with overflow-safe arithmetic.
3. **Protected Two-Window Loading (`loader_place_xip_image` & `loader_back_piece`)**:
   - Restricts `FLASH_XIP` to `BHARAT_PROFILE_MPU_ONLY` static `ET_EXEC` images (`ET_DYN` relocatable XIP rejected with `K_ERR_UNSUPPORTED`).
   - Validates immutable Flash segments (`!PF_W`) lie inside `[flash_base, flash_base + flash_size)` with `file_size == memory_size` and `entry_point` inside an executable Flash segment.
   - Maps Flash segments directly (`is_xip_flash = true`) with `VM_PROT_READ | VM_PROT_USER` (`| VM_PROT_EXEC`), **never** copying Flash code into RAM and **never** calling `hal_cpu_write_back_code()` on immutable Flash.
   - Claims `mpu_user_window_claim()` and charges `mem_account_charge()` **only** for private SRAM (`.data` + `.bss` + guards + startup + stack, mapped `R+W`, never `X`).
   - Verifies hardware MPU/PMP region count `<= BH_MPU_MAX_REGIONS` (`8`) before committing mappings.
   - Rolls back all mapped Flash/SRAM regions and uncharges `mem_account_uncharge()` on any failure.

---

## 3. Memory Savings & Multi-Instance Scaling (WP5 & WP7)

![Illustrative SRAM Savings from Shared XIP Code](../assets/architecture/memory/shared-xip-sram-savings.svg)

Measured in [`test_user_image_loader.c`](../../quality/tests/host/process/test_user_image_loader.c) (`test_user_image_loader_mpu`, `PAGE_SIZE = 4096`, `CODE_FILE = 4096`, `DATA_MEMORY = 9000`, `BH_USER_STACK_DEFAULT_SIZE = 65536`):

| Metric | `RAM_COPIED` | `FLASH_XIP` | Delta |
|---|---:|---:|---:|
| Bytes copied to RAM for `.text` | 4,096 B | 0 B | **-4,096 B** (`-100%`) |
| Bytes copied to RAM for `.data` | 100 B | 100 B | 0 B |
| Flash `.text` mapping protection | `R+X` in RAM | `R+X` in Flash (`pa == va`) | Immutable Flash |
| Private SRAM mapping protection | `R+W` in RAM | `R+W` in `mpu_user_window` | Non-executable |
| Rollback on map/quota failure | 0 leaked pages/quota | 0 leaked regions/quota | Verified |

### Full-Kernel Flash XIP Execution Gate Status (`BLOCKED`)
- **Host Integration & Protection Tests (`PASS`)**: `test_user_image_loader_mpu` (with ASan + UBSan) and `rv32_user_xip_fixture` (`sifive_e` U-mode PMP) verify the loader's two-window XIP path and hardware PMP enforcement.
- **Full-Kernel QEMU Flash XIP Demo (`BLOCKED`)**: QEMU `virt` targets (`riscv32_rtos_mpu_2p5m_headless`, `riscv32_rtos_mpu_3m_headless`) pack userland modules into RAM-resident `init_module.bin` (no physical XIP Flash bank), while `hifive1_rev_b` (`16 KiB` DTIM) and `stm32f407_discovery` (`192 KiB` SRAM) cannot host the `354 KiB` static kernel SRAM footprint yet.

---

## 4. Verification Evidence

| Gate | Command | Status | Detail |
|---|---|---|---|
| Host XIP loader & MPU tests (ASan + UBSan) | `ctest --test-dir build/host-test -R "user_image_loader\|mpu_user_window" --output-on-failure -V` | `PASS` | 4/4 passed (`test_user_image_loader_mmu`, `test_user_image_loader_mpu`, `host_test_mpu_user_window`, `host_test_mpu_user_window_small`) |
| Protected XIP fixture, handoff, board & footprint pytest | `python3 -m pytest quality/tests/board/ tools/build/tests/test_footprint.py -v` | `PASS` | 37/37 passed |
| RV32 3 MiB regression | `python3 tools/build.py all --target-yaml delivery/targets/qemu/riscv32_rtos_mpu_3m_headless.yaml --smoke` | `PASS` | All 20 required boot contract markers observed |
| RV32 2.5 MiB regression | `python3 tools/build.py all --target-yaml delivery/targets/qemu/riscv32_rtos_mpu_2p5m_headless.yaml --smoke` | `PASS` | All 20 required boot contract markers observed (`online_cpu_count: 1`) |
| Full-kernel Flash XIP execution demo | — | `BLOCKED` | No full-kernel target currently pairs `init_module` in physical XIP Flash with `>= 360 KiB` kernel SRAM |
| 5-Arch QEMU smoke matrix | `python3 tools/run_qemu_matrix.py --headless --smoke --all-arch` | `PASS` | `x86_64`, `arm64`, `arm32`, `riscv64`, `riscv32` all `BOOT_PASS (PASS)` |
| Syscall ABI check | `python3 tools/abi/syscall_abi.py --check` | `PASS` | Clean |
| Agent verification linters | `python3 tools/agents/verify.py --changed-files ...` | `PASS` | `VERDICT: Verification PASSED` |
