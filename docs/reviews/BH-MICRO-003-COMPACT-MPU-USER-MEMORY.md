# BH-MICRO-003 — Compact MPU User Memory Allocation and 2 MiB Runtime Qualification

**Branch:** `feature/bh-micro-003-compact-mpu-user-memory`  
**Base:** `developer` (`82fa9e7`)  
**Priority:** P0 — Embedded runtime memory efficiency  

---

## 1. Latest Baseline (`riscv32_rtos_mpu_3m_headless.yaml` on `developer` `82fa9e7`)

| Component / Region | Size (bytes) | Notes |
|---|---:|---|
| Kernel ELF `.text` | 506,064 | `llvm-size` on `kernel/kernel.elf` |
| Kernel ELF `.data` | 740 | `llvm-size` on `kernel/kernel.elf` |
| Kernel ELF `.bss` | 369,305 | `llvm-size` on `kernel/kernel.elf` |
| Kernel ELF Total (`0x80000000..0x800D8000`) | 876,109 (~855.6 KiB) | 4 `PT_LOAD` segments ending at `0x800D8000` (864 KiB) |
| Boot Modules (`packaged/init_module.bin`) | ~124 KiB (`0x80180000..0x8019F000`) | `init` (69,845 B), `rt-supervisor` (25,721 B), `rt_task` (29,317 B), `rt_libc` (53,927 B) |
| Per-program stack + guard/startup pages | 76 KiB | `BH_USER_STACK_DEFAULT_SIZE` (64 KiB) + `3 * PAGE_SIZE` (12 KiB) |
| `mpu_user_window.c.obj` (RV32, after change) | 2,316 `.text` / 780 `.bss` | `llvm-size` (`3,096` B total) |

---

## 2. Diagnosis of `RT_SUPERVISOR_ERROR: memory step 059` (at `768 KiB` / `0xC0000`)

Reproduced directly on `qemu-system-riscv32` (`BHARAT_MPU_USER_SIZE=0xC0000`, `BHARAT_USER_IMAGE_BASE=0x801C0000`):
- At `memory step 059` (`bh_limit_run_parent()` in `core/lib/include/memory_limit_check.h:235`), the parent (`rt-supervisor`) calls `bh_shared_create(p->self_process_cap, BH_LIMIT_BLOCK, &memory)` (`64 KiB`) while its child (`rt_task` greedy) is holding `2 * 64 KiB` (`128 KiB`) and `rt-supervisor` still has `WORKERS = 3U` (`rt_supervisor.c:26`) running concurrently.
- **Root Cause**: Physical window exhaustion (`K_ERR_NO_RESOURCES`), not a parent/child quota bug:
  - **Simultaneously live allocations at step 059**: `init` + `rt-supervisor` + `3 * workers` + `greedy child` (6 programs) + `2 * 64 KiB` child blocks + `1 * 64 KiB` parent block.
  - **Old 64 KiB power-of-two allocator**: Each of the 6 programs requested ~104–108 KiB (`~28–32 KiB` image + `12 KiB` guard/startup + `64 KiB` stack) and was rounded up to **128 KiB**, totaling `6 * 128 + 128 + 64 = 960 KiB` (> `768 KiB`).
  - **New 16 KiB contiguous allocator**: Each of the 6 programs packs into **112 KiB** (`7 * 16 KiB`), reducing peak simultaneous MPU user-window demand from **960 KiB to 864 KiB** (`-96 KiB`, `-10%`). Because `864 KiB > 768 KiB`, a `768 KiB` (`0xC0000`) window still cannot hold all 6 concurrent programs + `192 KiB` of test blocks without shrinking `WORKERS` or `BH_USER_STACK_DEFAULT_SIZE` (which we did not alter).

---

## 3. Compact MPU Allocation Algorithm & Alignment Fix

Implemented in [`core/kernel/src/mm/mpu_user_window.c`](../../core/kernel/src/mm/mpu_user_window.c):
1. **16 KiB Contiguous Granule Bitmap (`WINDOW_GRANULE = 0x4000U`, `uint64_t g_window_used`)**:
   - Guarded by a 32-bit atomic lock (`g_window_lock`) so RV32 (`-Werror=atomic-alignment`) never emits 64-bit atomic instructions.
   - Non-power-of-two requests (e.g., `108 KiB` ELF + stack) pack at `16 KiB` granularity (`112 KiB` reserved instead of `128 KiB`), decomposed into power-of-two PMP regions by `loader_piece()` in `user_image_loader.c`.
2. **Absolute-Address-Aware Natural Alignment**:
   - Power-of-two requests (e.g., `64 KiB` shared blocks, `128 KiB` `BH_PRIVATE_LENGTH` regions, `512 KiB` blocks) are aligned to their natural absolute physical address (`(base_granule + first) % align_granules == 0`), removing the artificial `WINDOW_ALIGNMENT` cap while preserving single-PMP-region mapping efficiency.
3. **Before/After Comparison**:

| Metric | Before (64 KiB Pow2) | After (16 KiB Contiguous + Abs Align) |
|---|---:|---:|
| Granule size | 64 KiB (`0x10000`) | 16 KiB (`0x4000`) |
| `108 KiB` program reservation | 128 KiB (`20 KiB` waste) | 112 KiB (`4 KiB` waste) |
| Peak simultaneous window demand (`rt-supervisor` suite) | 960 KiB | 864 KiB (`-96 KiB`) |
| Metadata BSS (`g_shared_*` + bitmap) | 388 B | 780 B (`+392 B`) |
| Claim+release host latency (`p50`/`p95`/`p99`/`max` ns) | — | `50 / 60 / 93 / 164` ns |

---

## 4. 2 MiB (`2048K`) RV32 Qualification Result & Minimum Tested RAM

A genuine **2 MiB (`2048K`)** `riscv32_rtos_mpu_2m_headless.yaml` target is **NOT qualified** and was **not added** due to two hard blockers observed in QEMU:
1. **QEMU `virt` FDT Placement Overlap (`2048K`)**:
   - Running `qemu-system-riscv32 -machine virt -m 2048K -kernel kernel.elf -initrd init_module.bin` fails before boot with:
     `kernel.elf ELF program header segment 0 (0x80000000 - 0x80072c98)` overlaps `fdt (0x80000000 - 0x8000113e)`.
2. **Physical RAM Budget**:
   - `864 KiB` kernel + `124 KiB` boot modules + `864 KiB` peak MPU window + `~192 KiB` PMM/FDT headroom = **`~2,044 KiB`**, leaving zero margin for QEMU's `ram_size / 2` initrd placement at `2048K`.
3. **Minimum Successfully Tested RAM Configuration**:
   - **`2.5 MiB` (`2560K`)** with `BHARAT_USER_IMAGE_BASE=0x80160000`, `BHARAT_MPU_USER_SIZE=0xE0000` (`896 KiB` window) booted and passed the complete `rt-supervisor` + `rt_task` + `rt_libc` workload (`RT_RUNTIME: STABLE`), down from the existing `3.0 MiB` (`3072K`) target.

---

## 5. Verification Gates

| Gate | Command | Status |
|---|---|---|
| MPU User Window Host Tests | `ctest --test-dir build/host-test -R "mpu_user_window" --output-on-failure` | `PASS` (2/2 passed) |
| MPU Host Tests (ASan + UBSan) | `clang -fsanitize=address,undefined ...` | `PASS` (0 errors) |
| RV32 3 MiB Complete Workload | `python3 tools/build.py all --target-yaml delivery/targets/qemu/riscv32_rtos_mpu_3m_headless.yaml --smoke` | `PASS` (20/20 markers) |
| RV32 2.5 MiB (`2560K`) Workload | `qemu-system-riscv32 -machine virt -m 2560K ...` | `PASS` (`RT_RUNTIME: STABLE`) |
| RV32 2.0 MiB (`2048K`) Workload | `qemu-system-riscv32 -machine virt -m 2048K ...` | `BLOCKED` (QEMU FDT overlap at `0x80000000` + RAM budget) |
| Five-Architecture QEMU Matrix | `python3 tools/run_qemu_matrix.py --headless --smoke --all-arch` | `PASS` (5/5 `BOOT_PASS`) |
| Syscall ABI Check | `python3 tools/abi/syscall_abi.py --check` | `PASS` |
| Agent Verification Linters | `python3 tools/agents/verify.py --changed-files ...` | `PASS` |
