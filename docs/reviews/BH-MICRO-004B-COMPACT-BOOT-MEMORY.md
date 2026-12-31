# BH-MICRO-004B — 2 MiB Embedded Runtime Qualification and Memory Layout Optimization

**Branch:** `feature/bh-micro-004b-compact-boot-memory`  
**Base:** `origin/developer` (`9a8ac81`)  
**Date:** 2026-12-30  

---

## 1. Executive Summary

- **Work Package 1 (Complete Physical Memory Accounting — `PASS`)**: Extended [`tools/build/elf_measurement.py`](../../tools/build/elf_measurement.py) with `account_physical_memory()` and `format_physical_memory_report()` to account for physical RAM bounds, kernel ELF load segments, `.text`/`.rodata`/`.data`/`.bss`/`.pstore`, alignment padding, boot stack, PMM metadata, kernel heap, DTB, boot modules, MPU user window, reclaimable boot memory, peak simultaneous RAM, and free headroom, with overlap/out-of-range/overflow/headroom checks.
- **Work Package 2 (Compact Boot Memory Placement & 2 MiB QEMU `virt` Diagnosis — `BLOCKED`)**: Reproduced the 2 MiB (`2048K`) QEMU `virt` failure and verified the exact mechanism:
  - QEMU 8.2.2 `hw/riscv/virt.c` aligns the FDT address down to a 2 MiB boundary (`0x80000000` for `-m 2048K`).
  - Linking at `0x80000000` triggers QEMU ROM overlap (`segment 0` vs `fdt 0x80000000..0x8000113e`).
  - Added configurable `BHARAT_KERNEL_LOAD_BASE` in [`core/kernel/CMakeLists.txt`](../../core/kernel/CMakeLists.txt) and tested `0x80004000` at `-m 2048K`: `virt` `mrom` still jumps to `0x80000000` (FDT header -> illegal instruction), and bypassing `mrom` with `-device loader,addr=0x80004000,cpu-num=0` clears `a1` (`g_boot_fdt_ptr == 0`), causing `hal_secure_boot_arch_check()` to fail closed (`secure-boot verification failed`) after passing early self-tests.
- **Work Package 3 (SRAM & Image Savings — `PASS`)**: Excluded `src/mm/zswap.c` when `BHARAT_ENABLE_DEMAND_PAGING=OFF` in [`core/kernel/CMakeLists.txt`](../../core/kernel/CMakeLists.txt) and [`core/kernel/src/kernel_boot.c`](../../core/kernel/src/kernel_boot.c), saving **10,200 bytes (`10.0 KiB`)** in `load_segment_memory_bytes_raw` (`8,192 B` `.bss`, `1,896 B` `.text`, `112 B` `.rodata`, `24 B` `.sbss`).
- **Work Package 4 (Canonical 2 MiB Target)**: **NOT ADDED (`BLOCKED`)** — per requirement, no misleading passing target was created; **`2.5 MiB` (`2560K`)** remains the minimum genuinely qualified RAM configuration (`riscv32_rtos_mpu_2p5m_headless.yaml`).
- **Work Package 5 (Microcontroller Flash/XIP Design)**: Documented in Section 5 without permanent syscall or executable capability ABI changes.

---

## 2. Before / After Measurements (`riscv32_rtos_mpu_2p5m_headless`)

Measured on `build/riscv32-qemu-mmu-lite-headless/kernel/kernel.elf` (`BHARAT_MAX_CORES=1`, `BHARAT_PROFILE_MPU_ONLY=ON`, `BHARAT_ENABLE_DEMAND_PAGING=OFF`):

| Metric | Before (BH-MICRO-004A) | After (BH-MICRO-004B) | Delta |
|---|---:|---:|---:|
| Kernel `.text` | 469,800 B | 467,904 B | -1,896 B |
| Kernel `.rodata` | 37,240 B | 37,128 B | -112 B |
| Kernel `.data` + `.sdata` + `.got` | 740 B | 740 B | 0 B |
| Kernel `.bss` + `.sbss` | 365,656 B | 357,440 B | -8,216 B |
| Kernel `.pstore` | 4,096 B | 4,096 B | 0 B |
| `alloc_section_memory_bytes` | 877,533 B | 867,309 B | -10,224 B |
| `load_segment_memory_bytes_raw` | 883,920 B | 873,720 B | -10,200 B |
| Alignment padding (load − alloc) | 6,387 B | 6,411 B | +24 B |
| Boot modules (`init_module.bin`) | 124 KiB (122 KiB file) | 124 KiB (122 KiB file) | 0 B |
| MPU user window (`BHARAT_MPU_USER_SIZE`) | 896 KiB (`0xE0000`) | 896 KiB (`0xE0000`) | 0 B |
| Minimum qualified RAM | 2,560 KiB (`2.5 MiB`) | 2,560 KiB (`2.5 MiB`) | — |
| 2.5 MiB Free RAM after kernel + initrd + MPU window | ~690 KiB | ~700 KiB | +10 KiB |

---

## 3. Remaining Largest Static SRAM Consumers (Coordination Candidates)

Inspected via `llvm-nm --size-sort -r kernel.elf` (1-CPU RV32 MPU build):

| Symbol | Size (B) | Subsystem | Owner / Status |
|---|---:|---|---|
| `g_cpu_locals` | 49,600 | CPU-local storage | Claude (do not modify without approval) |
| `g_core_fabrics` | 30,400 | Multikernel IPC fabric | SMP transport (1-CPU build still allocates 30 KiB) |
| `g_irq_descriptors` | 23,552 | IRQ descriptors | Board-aware IRQ table |
| `slab_caches` | 18,088 | Kernel slab allocator | Claude (do not modify) |
| `g_per_core_stacks` | 16,384 | Per-core kernel stacks | Claude / arch |
| `g_mon_vm_core_states` | 16,216 | Monitor VM state | Compiled even when `BHARAT_PROFILE_MPU_ONLY=ON` |
| `g_console_ring` | 15,888 | Console ring buffer | Profile-aware capacity |
| `g_dma_grants` | 12,288 | DMA grant table | Compiled even when `BHARAT_ENABLE_DMA_MAP=OFF` |

---

## 4. 2 MiB (`2048K`) & 1 MiB / MCU Blockers

1. **QEMU `virt` 2 MiB (`2048K`)**:
   - **Boot Protocol Blocker**: QEMU `virt` places FDT at `0x80000000..0x8000113e` when `-m 2048K` and jumps to `0x80000000` (`-bios none`). Relocating the kernel to `0x80004000` requires bypassing `mrom` (`-device loader`), which zeros `a1` and fails `hal_secure_boot_arch_check()`.
   - **RAM Budget**: `853.2 KiB` kernel + `124 KiB` initrd + `896 KiB` MPU window = `1,873.2 KiB`, leaving `174.8 KiB` out of `2,048 KiB` for FDT (`16 KiB` slot), PMM metadata, and kernel heap.
2. **1 MiB (`1024K`) & MCU-Class Hardware (`hifive1_rev_b` 16 KiB DTIM, `stm32f407_discovery` 192 KiB SRAM)**:
   - Even with `.text` + `.rodata` (`505,032 B`) in Flash XIP, static kernel SRAM (`.got` + `.data` + `.sdata` + `.sbss` + `.bss` + `.pstore`) is **`362,277 B` (`353.8 KiB`)**, exceeding 128 KiB / 256 KiB SRAM budgets before accounting for userland stacks (`64 KiB` default per program) and PMM/heap.

---

## 5. Design for Future Microcontroller Targets (256 KiB / 128 KiB SRAM)

- **Flash-Resident Immutable Code**: Place kernel `.text`/`.rodata` and `.app_images` (immutable ELF/flat user binaries) in XIP Flash (`R+X`, never `W`), enforcing W^X via hardware PMP/MPU regions.
- **Private SRAM Separation**: Allocate only writable `.data`/`.bss`/stack windows per program in SRAM (`R+W`, never `X`), with `.data` copied from Flash LMA to SRAM VMA at startup/launch.
- **MPU/PMP Region Limits**: RV32 PMP (typically 8–16 regions) and Cortex-M MPU (8 regions) require power-of-two/NAPOT region alignment and static product composition (bounded task count, compact `<= 4–8 KiB` stacks) rather than dynamic multi-worker desktop-style tests.
- **Capability Ownership**: Immutable Flash image capabilities remain read-only/executable references owned by `init`/`rt-supervisor`, without permanent syscall or capability ABI changes in this PR.

---

## 6. Verification Evidence

| Gate | Command | Status | Detail |
|---|---|---|---|
| Footprint & layout tests | `python3 -m pytest tools/build/tests/test_footprint.py quality/tests/board/ -v` | `PASS` | 32/32 passed (including `account_physical_memory` positive/overlap/overflow/headroom tests and `sifive_e` XIP fixture) |
| Host MPU user-window tests | `ctest --test-dir build/host-test -R "mpu_user_window" --output-on-failure -V` | `PASS` | 2/2 passed |
| Host MPU ASan + UBSan | `gcc -fsanitize=address,undefined ... test_mpu_user_window.c -lpthread` | `PASS` | 0 sanitizer errors |
| RV32 3 MiB regression | `python3 tools/build.py all --target-yaml delivery/targets/qemu/riscv32_rtos_mpu_3m_headless.yaml --smoke` | `PASS` | All 20 boot contract markers observed |
| RV32 2.5 MiB regression | `python3 tools/build.py all --target-yaml delivery/targets/qemu/riscv32_rtos_mpu_2p5m_headless.yaml --smoke` | `PASS` | All 20 boot contract markers observed (`online_cpu_count: 1`) |
| RV32 2 MiB qualification | `qemu-system-riscv32 -machine virt -m 2048K ...` | `BLOCKED` | FDT at `0x80000000` (ROM overlap) / `mrom` bypass clears `a1` -> `secure-boot verification failed` |
| 5-Arch QEMU smoke matrix | `python3 tools/run_qemu_matrix.py --headless --smoke --all-arch` | `PASS` | `x86_64`, `arm64`, `arm32`, `riscv64`, `riscv32` all `BOOT_PASS (PASS)` |
| Syscall ABI check | `python3 tools/abi/syscall_abi.py --check` | `PASS` | Clean |
| Agent verification linters | `python3 tools/agents/verify.py --changed-files ...` | `PASS` | `VERDICT: Verification PASSED` |
