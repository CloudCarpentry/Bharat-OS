# BH-MICRO-004C — Secure Compact Boot Handoff and 2 MiB Runtime Qualification

**Branch:** `feature/bh-micro-004c-secure-compact-boot`  
**Base:** `origin/developer` (`f9324d6`, including PR #1310 and PR #1312)  
**Emulator:** `qemu-system-riscv32` 8.2.2 (`Debian 1:8.2.2+ds-0ubuntu1.20`)  
**Date:** 2026-12-30  

---

## 1. Executive Summary

- **WP1 (Latest `developer` Footprint & Failure Reproduction)**: After BH-KMEM-002 (`f9324d6`), the RV32 MPU kernel ELF shrunk by `15,136 B` (`load_segment_memory_bytes_raw`: `873,720 B` -> `858,584 B`; `.bss`: `356,728 B` -> `345,528 B`). Reproducing `-m 2048K` on QEMU `virt` confirmed that QEMU places FDT at `0x80000000..0x8000113e`, `initrd` at `0x80100000..0x80123000`, and `mrom` jumps to `0x80000000` with `a0=mhartid`, `a1=0x80000000`.
- **WP2 & WP3 (Validated Compact Boot Handoff & Fixture — `PASS`)**: Implemented a 36-byte RV32 machine-mode boot handoff ([`rv32_compact_boot_handoff.S`](../../quality/tests/board/fixtures/rv32_compact_boot_handoff.S)) at `0x80002000` that reads `csrr a0, mhartid`, validates the QEMU-generated FDT header (`magic == 0xedfe0dd0` and `totalsize != 0`) at `0x80000000` (failing closed via `wfi` loop on invalid/missing FDT), and jumps to the relocated kernel at `0x80004000` with `a0` and `a1` intact.
  - Verified with an isolated RV32 QEMU `virt` (`-m 2048K`) fixture ([`rv32_handoff_target_fixture.c`](../../quality/tests/board/fixtures/rv32_handoff_target_fixture.c), [`test_compact_boot_handoff.py`](../../quality/tests/board/test_compact_boot_handoff.py)) and end-to-end with the relocated `kernel.elf`: `kernel.elf` booted past `hal_secure_boot_arch_check()`, PMM initialization, boot-module reservation, memory self-tests, IRQ, Timer, and DMA initialization, reaching `[SCHED] Initializing global scheduler`.
- **WP4 & WP5 (2 MiB Qualification Status — `BLOCKED`)**: Full `2048 KiB` runtime remains **BLOCKED** at `sched_reset_core_runqueues kmalloc failed`: after kernel (`844 KiB`), FDT/handoff (`16 KiB`), `init_module.bin` (`140 KiB`), and MPU user window (`880–896 KiB`), only **`164 KiB` (`41` pages)** remains for PMM/SLAB/kernel stacks, whereas `sched_reset_core_runqueues()` alone allocates `~120+ KiB` (`48 KiB` bootstrap stacks + `threads`/`processes`/`mutex_owners`/`pending_suggestions`) before spawning `init`, `rt-supervisor`, `rt_task`, `rt_libc`, and worker kernel stacks (`16 KiB` each). Per WP5, no misleading `riscv32_rtos_mpu_2m_headless.yaml` target was added; **`2.5 MiB` (`2560K`)** remains the minimum qualified RAM configuration.

---

## 2. 2 MiB Compact Boot Memory Layout

![RV32 2 MiB Compact Boot Memory Layout](../assets/architecture/memory/compact-2m-boot-layout.svg)

---

## 3. Before / After Footprint & Physical Memory Budget (`f9324d6`)

Measured on `build/riscv32-qemu-mmu-lite-headless/kernel/kernel.elf` (`BHARAT_MAX_CORES=1`, `BHARAT_PROFILE_MPU_ONLY=ON`):

| Metric | BH-MICRO-004B (`c53e4c8`) | Latest `developer` (`f9324d6`) | Delta |
|---|---:|---:|---:|
| Kernel `.text` | 467,904 B | 465,064 B | -2,840 B |
| Kernel `.rodata` | 37,128 B | 37,120 B | -8 B |
| Kernel `.data` + `.sdata` + `.got` | 740 B | 724 B | -16 B |
| Kernel `.bss` + `.sbss` | 357,440 B | 346,176 B | -11,264 B |
| Kernel `.pstore` | 4,096 B | 4,096 B | 0 B |
| `alloc_section_memory_bytes` | 867,309 B | 853,181 B | -14,128 B |
| `load_segment_memory_bytes_raw` | 873,720 B | 858,584 B | -15,136 B |
| Boot modules (`init_module.bin`) | 124 KiB (122 KiB file) | 124 KiB (122 KiB file) | 0 B |
| PMM-reserved initrd span (`0x80104000..0x80123000`) | — | 124 KiB (3 modules) | — |
| Minimum qualified RAM | 2,560 KiB (`2.5 MiB`) | 2,560 KiB (`2.5 MiB`) | — |

### Optional Independent SRAM Candidates (Documented, Not Shrunk)

| Symbol | Size (B) | Notes |
|---|---:|---|
| `g_mon_vm_core_states` | 16,216 | Monitor VM state allocated on `MPU_ONLY` |
| `g_console_ring` | 15,888 | `BHARAT_CONSOLE_RING_CAPACITY=64` (reducing to `16` saves `11,904 B` while preserving panic diagnostics, but `28 KiB` total savings still leaves `2048 KiB` ~`130+ KiB` short of scheduler/stack demand) |

---

## 4. Verification Evidence

| Gate | Command | Status | Detail |
|---|---|---|---|
| Compact boot handoff & board/footprint pytest | `python3 -m pytest quality/tests/board/ tools/build/tests/test_footprint.py -v` | `PASS` | 35/35 passed (positive 2 MiB handoff, fail-closed invalid FDT, layout accounting) |
| RV32 3 MiB regression | `python3 tools/build.py all --target-yaml delivery/targets/qemu/riscv32_rtos_mpu_3m_headless.yaml --smoke` | `PASS` | All 20 required boot contract markers observed |
| RV32 2.5 MiB regression | `python3 tools/build.py all --target-yaml delivery/targets/qemu/riscv32_rtos_mpu_2p5m_headless.yaml --smoke` | `PASS` | All 20 required boot contract markers observed (`online_cpu_count: 1`) |
| RV32 2 MiB full runtime | `qemu-system-riscv32 -machine virt -m 2048K ... -device loader,file=handoff.bin,addr=0x80002000` | `BLOCKED` | Passes handoff, secure-boot, PMM, VMM, IRQ, Timer, DMA; panics at `sched_reset_core_runqueues kmalloc failed` (only 164 KiB PMM RAM available) |
| 5-Arch QEMU smoke matrix | `python3 tools/run_qemu_matrix.py --headless --smoke --all-arch` | `PASS` | `x86_64`, `arm64`, `arm32`, `riscv64`, `riscv32` all `BOOT_PASS (PASS)` |
| Syscall ABI check | `python3 tools/abi/syscall_abi.py --check` | `PASS` | Clean |
| Agent verification linters | `python3 tools/agents/verify.py --changed-files ...` | `PASS` | `VERDICT: Verification PASSED` |
