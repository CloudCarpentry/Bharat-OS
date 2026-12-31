# BH-MICRO-006A — Measured Profile-Aware Application Stack Optimization

**Status:** Implemented & Runtime-Verified (`RT_RUNTIME: STABLE`, `RT_FLASH_XIP: PASS` with 16 KiB opt-in native embedded stack)  
**Branch:** `feature/bh-micro-006a-app-stack-sizing` (based on `developer` @ `5c10c0c`)

![Bharat-OS Profile-Aware Application Stack & XIP Memory Layout](../assets/architecture/memory/app-stack-sizing-comparison.svg)

---

## 1. Existing Stack Architecture & Identified Stack Categories (WP1)

| # | Stack Category | Default Size | Allocation Mechanism | Alignment | Guard Mechanism | Granularity | Lifetime | Accounting / Owner |
|---|---|---|---|---|---|---|---|---|
| 1 | Kernel boot stack | Platform linker `stack_top` (`core/arch/riscv/riscv32/boot/boot.S`) | Static BSS | 16 B | Linker region | Static | Boot -> idle | Kernel arch boot |
| 2 | Interrupt / exception stacks | Shared kernel / per-CPU (`g_per_core_stacks`) | Static per-core | 16 B | Trap entry frame | Static | Kernel lifetime | Arch / HAL |
| 3 | Kernel thread stacks | `KERNEL_STACK_SIZE` = `16384U` (`sched_internal.h`) | `kmalloc` / bootstrap array | 16 B | Kernel bounds | 16 KiB | Thread lifetime | `sched.c` (`stack_account`) |
| 4 | Native app initial stacks | `64U * 1024U` (`user_image_loader.c`) | `mpu_user_window_claim` / `aspace` | 4 KiB + Po2 (MPU) | Unmapped guard page below `stack_base` | Page / 16 KiB MPU | Process lifetime | `aspace->account` |
| 5 | Additional app thread stacks | Caller-supplied (`bh_thread_request_t.stack_top`) | App-allocated RAM | 16 B | App-managed | App-managed | Thread lifetime | Process memory quota |
| 6 | Linux personality stacks | `64 KiB` initial, `8 MiB` (`BHARAT_USER_STACK_LARGE_SIZE`) | Demand-paged VMA | 4 KiB | Guard VMA | 4 KiB page | Process lifetime | `aspace->account` |
| 7 | XIP application stacks | `BH_USER_STACK_DEFAULT_SIZE` (previously hardcoded 64 KiB in `xip_demo.c`) | `mpu_user_window_claim` (`BH_XIP_SRAM_CLAIM_BYTES`) | 4 KiB + Po2 (MPU) | Unmapped guard page + PMP `W^X` | Page / 16 KiB MPU | Process lifetime | `aspace->account` |
| 8 | Idle & supervisor stacks | Idle: `KERNEL_STACK_SIZE`; Supervisor (`rt-supervisor`): category 4 | Static / Loader | 16 B / 4 KiB | Guard page | 16 KiB / 64 KiB | System lifetime | Kernel / `aspace->account` |

---

## 2. Measured Stack Consumption (WP2 & WP3)

### Static Compiler Stack Frames (`-fstack-usage` on RV32 `-O3`)
- `apps/xip_demo`: `_start` (0 B) -> `xip_demo_main` (16 B) -> `report_event` (64 B) / `bh_process_exit` (16 B) -> **80 B** worst-case static call chain.
- `rt_libc`: `main` (416 B) -> `bh_thread_run` (96 B) -> `bh_libc_worker` (192 B) -> `bh_thread_exit` (16 B) -> **720 B** static call chain.
- `rt_task`: `_start` (128 B) -> `run_shared_check` (400 B) -> `bh_thread_run_child` (~288 B) -> `bh_thread_use_kernel` (288 B) -> **~1,200–1,400 B** static call chain.
- `rt-supervisor`: `_start` (720 B) -> `rt_check_memory` (192 B) -> `bh_limit_run_parent` (224 B) -> `bh_limit_use_objects` (224 B) -> **~1,360–1,500 B** static call chain.

### Runtime Stack Watermark Instrumentation (`BHARAT_ENABLE_STACK_WATERMARK=ON`)
Diagnostic-only instrumentation (compiled out completely when `BHARAT_ENABLE_STACK_WATERMARK=OFF`) fills `[stack_base, user_sp - 64)` with `0x5A5A5A5AU` at load time and scans on `BH_PROCESS_OP_REAP` across **325** child processes in QEMU RV32:

| Workload | Processes Measured | 64 KiB Reserved (`used` / `headroom`) | 16 KiB Opt-In (`used` / `headroom`) |
|---|---|---|---|
| `rt_task` (fault/intruder/basic) | 141 + 81 | 64 – 192 B / 65,344 – 65,472 B | 64 – 192 B / 16,192 – 16,320 B |
| `rt_task` (`SHARE`/`GREEDY`/`PRIVATE`/`THREADS`) | 80 | 1,048 – 1,272 B / 64,264 – 64,488 B | 1,048 – 1,272 B / 15,112 – 15,336 B |
| `rt_libc` (freestanding libc + threads) | 20 | 2,392 B / 63,144 B | 2,392 B / 13,992 B (**6.8× peak headroom**) |
| `xip_demo` (Flash XIP + private SRAM + IPC) | 3 + 1 fault | 64 – 80 B / 65,456 – 65,472 B | 64 – 80 B / 16,304 – 16,320 B |

**Measurement limitations**: Watermark scanning does not capture asynchronous interrupt frames (which use kernel stacks), deep recursion, or unexecuted error branches.

---

## 3. Profile-Aware Stack Policy & Guardrails (WP4)

- **Default preserved**: `BHARAT_NATIVE_EMBEDDED_STACK_SIZE` defaults to `"0"` -> `65536` bytes (`64 KiB`) for all desktop, server, MMU, Linux, Windows, Android, and default builds.
- **Opt-in candidates**: `8192`, `16384`, `32768`, `65536` — permitted **only** when `BHARAT_PERSONALITY_PROFILE == "NATIVE"` and (`BHARAT_PROFILE_MPU_ONLY` or `BHARAT_PROFILE_MMU_LITE` or `BHARAT_DEVICE_PROFILE == "RTOS"`).
- **Recommended qualified embedded setting**: **16 KiB (`16384 B`)** — power-of-two (1 RV32 PMP / ARM MPU region), aligns with Bharat-OS's 16 KiB MPU allocation granule, provides **13,992 B** (6.8×) headroom above the 2,392 B observed peak, and saves **48 KiB (75%)** of stack reservation per application (**384 KiB** across 8 applications).
- **Rejected configurations**: Zero, non-power-of-two, `< 8192 B`, `> 65536 B`, or non-`NATIVE`/non-embedded profile combinations fail at CMake configure time and via `_Static_assert` in `user_image_loader.c`.

---

## 4. XIP Layout Compatibility & Protection (WP5 & WP6)

- Extracted the shared internal layout contract [`core/lib/include/bharat/xip_layout.h`](../../core/lib/include/bharat/xip_layout.h) (`BH_XIP_SRAM_CLAIM_BYTES(sram_span, stack_size)`) used by both `user_image_loader.c` and `core/services/core/xip_demo/xip_demo.c`, eliminating the hardcoded 64 KiB assumption.
- Verified with `BHARAT_NATIVE_EMBEDDED_STACK_SIZE=16384` on RV32 QEMU `pflash1`: two concurrent `xip_demo` instances, Flash write trap (`pid=333 code=0x7 ip=0x22002114 address=0x22003000`), and 3rd instance quota reuse all pass (`RT_FLASH_XIP: PASS`, `RT_RUNTIME: STABLE`).
- Added host test 11 in `quality/tests/host/process/test_user_image_loader.c` verifying the unmapped guard page below `stack_base` and `RW` (never `EXEC`) stack permissions.

---

## 5. Memory Qualification & Exploratory 2 MiB Result (WP7 & WP8)

- `riscv32_rtos_mpu_2p5m_headless` (`--smoke`): **PASS** (20/20 markers).
- `arm32_rtos_mpu_headless` (`mps3-an536`, QEMU 11.2.0): **PASS** (20/20 markers).
- **Exploratory 2 MiB (`-m 2048K`) RV32 QEMU `virt` test with 16 KiB stack**: **BLOCKED** at QEMU boot before kernel entry due to QEMU `virt` FDT placement at `0x80000000..0x8000113e` overlapping `kernel.elf` (`0x80000000..0x800731cc`, static size `text=508,796 data=724 bss=350,529 dec=860,049`). Resolving this without shrinking kernel structures requires the compact boot handoff / Flash-resident kernel XIP work in **BH-MICRO-007**.

---

## 6. Verification Summary

| Check | Result | Notes |
|---|---|---|
| `./nirmaan doctor` | PASS | All tools including `qemu-arm32-mpu` (`mps3-an536` QEMU 11.2.0) |
| `test_user_image_loader_mmu` / `_mpu` (ASan + UBSan) | PASS | 2/2 CTest suites passed (including guard-page & 4 KiB XIP checks) |
| `test_flash_xip_packager.py` + `test_footprint.py` | PASS | 11/11 pytest tests passed |
| RV32 64 KiB & 16 KiB Stack Watermark + XIP QEMU | PASS | 325 processes measured; `RT_FLASH_XIP: PASS`, `RT_RUNTIME: STABLE` |
| `riscv32_rtos_mpu_2p5m_headless` & `arm32_rtos_mpu_headless` | PASS | 20/20 boot contract markers on both |
| Exploratory 2 MiB (`-m 2048K`) RV32 QEMU | BLOCKED | QEMU `virt` FDT (`0x80000000`) overlaps `kernel.elf` |
| `tools/abi/syscall_abi.py --check` | PASS | Zero ABI changes |
| `tools/agents/verify.py` | PASS | 5/5 linters passed (ABI skipped: no ABI changes) |
| `tools/run_qemu_matrix.py --headless --smoke --all-arch` | PASS | 5/5 canonical targets (`x86_64`, `arm64`, `arm32`, `riscv64`, `riscv32`) |
