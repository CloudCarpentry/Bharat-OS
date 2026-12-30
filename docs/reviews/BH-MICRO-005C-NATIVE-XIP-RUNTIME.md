# BH-MICRO-005C — End-to-End Native XIP Boot and Trusted Image Packaging

**Status:** Implemented & Runtime-Verified (`RT_FLASH_XIP: PASS` on RV32 QEMU `virt` with `pflash1`)  
**Branch:** `feature/bh-micro-005c-native-xip-runtime` (rebased onto `developer` @ `cfe542a`)

![BH-MICRO-005C End-to-End Native XIP Architecture](../assets/architecture/memory/xip-end-to-end-pipeline.svg)

---

## 1. Summary of Changes

### WP1 — Full-Kernel Simulation Target with Genuine Read-Only Flash
- Selected `qemu-system-riscv32 -machine virt` with `pflash1` (`0x22000000..0x23FFFFFF`, 32 MiB) attached via `-drive if=pflash,format=raw,unit=1,readonly=on,file=flash_xip.bin` and DRAM at `0x80000000` (`-m 8M`).
- Added board-authorized Flash XIP configuration parameters `BHARAT_FLASH_XIP_BASE` and `BHARAT_FLASH_XIP_SIZE` (default `0`, disabled) in `CMakeLists.txt` and `core/kernel/include/bharat_config.h.in` (`BHARAT_CONFIG_FLASH_XIP_BASE`, `BHARAT_CONFIG_FLASH_XIP_SIZE`).

### WP2 — Board-Aware Executable Flash Packaging
- Added `tools/package/flash_xip_packager.py` (`package_flash_xip_images`) and integrated `package_flash_xip_modules()` into `tools/package/packager.py` without altering RAM-resident boot module packaging when XIP is disabled.
- Validates every XIP ELF with `validate_xip_application_image()` (W^X, Flash/SRAM bounds, alignment, MPU/PMP region budget), verifies each non-writable `PT_LOAD` `vaddr` matches its packaged Flash address, places a 128-byte `0xB4A2D1A5` container header (`BH_BOOT_MOD_FLAG_FLASH_XIP = 1 << 0`, SHA-256 payload digest) at `slot - 128` before each 4 KiB-aligned payload slot, and emits `flash-xip-manifest.json`.
- Added unit and negative tests in `quality/tests/tools/test_flash_xip_packager.py`.

### WP3 — Trusted XIP Backing in the Kernel Boot & Launch Path
- Added `BH_BOOT_MOD_FLAG_FLASH_XIP` and `uint32_t flags` to `boot_module_t` in `core/boot/include/boot/boot_contract.h`.
- Implemented `boot_info_discover_flash_xip()` in `core/boot/src/boot_info.c` and invoked it during RV32 boot (`core/arch/riscv/riscv32/boot/entry.c`) only when `BHARAT_CONFIG_FLASH_XIP_BASE != 0 && BHARAT_CONFIG_FLASH_XIP_SIZE != 0`.
- Updated `sys_program_launch()` in `core/kernel/src/init/bootstrap_launch.c` so `BH_IMAGE_BACKING_FLASH_XIP` and `BH_USER_IMAGE_XIP_TRUSTED` are granted exclusively by kernel boot authority when `module->flags & BH_BOOT_MOD_FLAG_FLASH_XIP` is set and `[module->phys_start, module->phys_start + module->size)` lies strictly within `[BHARAT_CONFIG_FLASH_XIP_BASE, BHARAT_CONFIG_FLASH_XIP_BASE + BHARAT_CONFIG_FLASH_XIP_SIZE)`.

### WP4 — Compiled Application Addressing for Relocated Private SRAM
- Enforced the 4 KiB `gp`-relative private SRAM window check (`sram_aligned_min == 0ULL && sram_span > 4096ULL` -> `K_ERR_UNSUPPORTED`) in `loader_place_xip_image()` (`core/kernel/src/process/user_image_loader.c`).
- Added negative test case 10 in `quality/tests/host/process/test_user_image_loader.c` verifying oversized `gp`-relative SRAM spans are rejected.
- Added `core/services/core/xip_demo/` (`xip_demo.c`, `xip_demo.ld`, `CMakeLists.txt`), placing `.text` (`R-X`) at `0x22002000`, `.rodata` (`R--`) at `0x22003000`, and `.sdata`/`.sbss` (`RW`) at `0x00000000` (Flash LMA `0x22004000`), with `_start` setting `gp = sp - XIP_SRAM_CLAIM_BYTES` to address rebased private SRAM cleanly under `-mcmodel=medany`.

### WP5 — Full-Kernel Native XIP Runtime Qualification
- Added `rt_verify_flash_xip()` in `core/services/core/rt-supervisor/rt_supervisor.c` (skips cleanly when no `apps/xip_demo` Flash module is attached).
- Verified on `qemu-system-riscv32 -machine virt -m 8M -bios none` with `pflash1` (`readonly=on`):
  - `PMM_RES: MOD start=22001000 end=22004000`
  - Two concurrent `apps/xip_demo` instances (`1001`, `1002`) executed directly from Flash (`PC` in `[0x22002000, 0x24000000)`), verified `.rodata` in Flash (`0x22003000`), initialized `.sdata` and zeroed `.sbss` in independent private SRAM, verified stack in RAM (`>= 0x80000000`), and reported `BH_BOOTSTRAP_EVENT_READY` via native IPC.
  - Fault-probe instance (`role=1009`, `pid=334`) executed at `ip=0x22002114` and attempted a store to `address=0x22003000` (`.rodata` in Flash), triggering `USER_EXCEPTION: program stopped, pid=334 code=0x7 ip=0x22002114 address=0x22003000` (Store/AMO access fault).
  - Third instance (`1003`) launched and exited cleanly after reaping, confirming SRAM quota reclamation, printing `RT_FLASH_XIP: PASS` and `RT_RUNTIME: STABLE`.

---

## 2. Verification Summary

| Check | Result | Notes |
|---|---|---|
| `./nirmaan doctor` | PASS | All tools including `qemu-arm32-mpu` (`mps3-an536` QEMU 11.2.0) |
| `test_flash_xip_packager.py` + `test_footprint.py` | PASS | 11/11 pytest tests passed |
| `host_test_user_image_loader_mmu` / `_mpu` | PASS | 2/2 CTest suites passed (ASan + UBSan) |
| RV32 full-kernel `pflash1` XIP boot (`qemu-system-riscv32`) | PASS | `RT_FLASH_XIP: PASS`, `RT_RUNTIME: STABLE`, Flash write fault `code=0x7` at `0x22003000` |
| `riscv32_rtos_mpu_2p5m_headless` (`--smoke`) | PASS | All 20 boot contract markers observed |
| `tools/abi/syscall_abi.py --check` | PASS | Zero ABI changes |
| `tools/run_qemu_matrix.py --headless --smoke --all-arch` | PASS | 5/5 canonical targets (`x86_64`, `arm64`, `arm32`, `riscv64`, `riscv32`) |
| `tools/agents/verify.py --smp-smoke` | PASS | 5/5 linters + 15/15 SMP targets (including ARM32 MPU `mps3-an536`) |
