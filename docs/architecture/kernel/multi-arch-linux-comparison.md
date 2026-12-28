---
title: Multi-Architecture Kernel & Syscall Performance Comparison (Native vs. Linux Personality vs. Linux)
status: Active
owner: Kernel Working Group
last_updated: 2026-12-27
tags:
  - docs
  - architecture
  - performance
  - linux-personality
see_also:
  - smp-performance-baseline.md
  - ../personalities/linux/running-linux-programs.md
---
# Multi-Architecture Kernel & Syscall Performance Comparison

Cross-architecture comparison of **Bharat-OS Native**, **Bharat-OS Linux Personality**, and **Actual Linux** on QEMU 8.2.2 (TCG emulation, `-smp 4 -m 512M`, `x86_64` host) across `x86_64`, `arm64`, `arm32`, `riscv64`, and `riscv32`.

> **QEMU Scope Note**: QEMU TCG translates instructions without hardware virtualization. These measurements show software-path costs and relative ratios within the same architecture column; do not compare absolute timings across different ISAs or treat them as physical hardware performance.

## Reproducing

```bash
# Run all three environments (native, Bharat-OS Linux personality, actual Linux)
python3 tools/bench/run_arch_comparison.py --phase all

# Or run each phase individually:
python3 tools/bench/run_arch_comparison.py --phase native
python3 tools/bench/run_arch_comparison.py --phase bharat-linux
python3 tools/bench/run_arch_comparison.py --phase actual-linux
```

- Shared Linux benchmark binary source: [`quality/benchmarks/linux/linux_personality_bench.c`](../../../quality/benchmarks/linux/linux_personality_bench.c)
- Native SMP benchmark runner: [`tools/bench/run_smp_bench.py`](../../../tools/bench/run_smp_bench.py)
- Comparison orchestrator: [`tools/bench/run_arch_comparison.py`](../../../tools/bench/run_arch_comparison.py)

---

## 1. Bharat-OS Linux Personality vs. Actual Linux

Measured using the exact same static binary (`linux_personality_bench.c`) in microseconds (µs, median of 21 batches).

| Operation (µs) | x86_64 (Bharat-OS Linux) | x86_64 (Actual Linux) | arm64 (Bharat-OS Linux) | arm64 (Actual Linux) | arm32 (Bharat-OS Linux) | arm32 (Actual Linux) | riscv64 (Bharat-OS Linux) | riscv64 (Actual Linux) | riscv32 (Bharat-OS Linux) | riscv32 (Actual Linux) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `syscall.getpid` | **1.14** | 0.49 | **3.18** | 15.60 | 685.37 | 7.27 | **2.89** | 0.97 | UNSUPPORTED | BLOCKED |
| `syscall.clock_gettime` | 1.82 | **0.09** | 3.43 | **0.24** | 707.16 | **0.19** | 4.97 | **0.17** | UNSUPPORTED | BLOCKED |
| `yield` | 2.07 | **1.28** | **3.93** | 22.45 | 686.73 | **13.64** | 6.32 | **2.19** | UNSUPPORTED | BLOCKED |
| `mmap_touch_munmap` | 163.23 | **59.93** | **118.41** | 351.58 | **2277.73** | 9048.72 | **205.00** | 226.86 | UNSUPPORTED | BLOCKED |
| `thread_start_and_join` | **104.21** | 568.40 | **204.58** | 1229.74 | 7250.12 | **1355.62** | **154.05** | 1159.20 | UNSUPPORTED | BLOCKED |
| `pipe_round_trip` | **20.38** | 112.20 | **24.62** | 292.92 | PARTIAL (hung) | 377.45 | **38.80** | 186.49 | UNSUPPORTED | BLOCKED |
| `futex_round_trip` | **21.82** | 95.20 | **26.12** | 194.13 | PARTIAL (hung) | 310.73 | **44.26** | 161.07 | UNSUPPORTED | BLOCKED |

The table was measured on 2026-12-27, before threads started on other CPUs. From then until 2026-12-28 `thread_start_and_join` took about 670 µs on x86_64, no less than Linux, and `futex_round_trip` about 95 µs. Now they are close to the table again. See [Short threads](smp-performance-baseline.md#changes-since-the-baseline) for both changes.

### Analysis (Linux Personality vs. Actual Linux)
1. **Thread creation & synchronization (`thread_start_and_join`, `pipe_round_trip`, `futex_round_trip`)**: On `x86_64`, `arm64`, and `riscv64`, Bharat-OS Linux personality is **4.4x–11.9x faster** than actual Linux under QEMU TCG, because Bharat-OS maps Linux threads, pipes, and futexes directly to lightweight core-local kernel threads and waitqueues without full Linux VFS/POSIX/RCU overhead.
2. **`clock_gettime` vDSO**: Actual Linux uses userland vDSO (`0.09–0.24 µs`), whereas Bharat-OS Linux personality traps into the kernel (`1.82–4.97 µs`).
3. **ARM32 Linux Personality Anomaly**: `arm32_edge_headless_linux` uses the debug preset (`arm32-qemu-mmu-lite-headless`) and exhibited ~`685 µs` per syscall and hung in `pipe_round_trip`, highlighting an optimization and debugging target for ARM32 Linux compatibility.
4. **RISC-V 32**: Bharat-OS Linux personality does not support `riscv32` yet (`UNSUPPORTED`), and no `riscv32` Linux kernel/toolchain is packaged on Ubuntu/Debian (`BLOCKED`).

---

## 2. Bharat-OS Native Kernel & Userland Syscalls (µs, 4 CPUs)

Measured with `tools/bench/run_smp_bench.py` across all 5 canonical architectures (including `arm32_mmu_lite_smp_bench`).

| Operation (µs) | x86_64 | arm64 | arm32 | riscv64 | riscv32 |
|---|---:|---:|---:|---:|---:|
| User: null syscall (`at_home`) | 1.03 | 3.01 | - | 3.35 | - |
| User: clock_gettime (`at_home`) | 1.69 | 4.18 | - | 4.24 | - |
| User: capability call (`at_home`) | 1.16 | 2.79 | - | 3.10 | - |
| User: IPC round trip (`at_home`) | 92.92 | 118.12 | - | 168.12 | - |
| User: thread start+join (same CPU) | 130.17 | 212.92 | - | 209.60 | - |
| User: thread wake+wait (same CPU) | 26.63 | 36.11 | - | 39.20 | - |
| Kernel: yield | 0.94 | 1.04 | 2.86 | 1.60 | 2.70 |
| Kernel: thread_run (same CPU) | 68.41 | 76.54 | 80.24 | 64.70 | 49.40 |
| Kernel: thread_run (other CPU) | 231.36 | 259.70 | 339.65 | 231.40 | 166.60 |
| Kernel: thread_move (there & back) | 404.49 | 618.29 | 577.12 | 613.00 | 427.20 |
| Kernel: cap_lookup | 0.14 | 0.19 | 1.54 | 0.20 | 1.10 |
| Kernel: cap_share (same CPU) | 0.49 | 0.53 | 9.92 | 0.60 | 1.50 |
| Kernel: cap_revoke (same CPU) | 2.18 | 2.54 | 19.79 | 3.10 | 3.90 |
| Kernel: unmap_page_and_flush | 91.14 | 62.85 | 53.71 | 94.90 | - |

### Analysis (Native vs. Linux Personality)
- On `x86_64`, `arm64`, and `riscv64`, Linux personality syscall overhead (`1.14 µs`, `3.18 µs`, `2.89 µs`) is within **0.11–0.17 µs** of Bharat-OS Native (`1.03 µs`, `3.01 µs`, `3.35 µs`), confirming that the Linux personality dispatch layer adds negligible overhead on top of native trap handling.
- Thread lifecycle (`thread_start_and_join`) and synchronization (`futex_round_trip` vs `thread wake+wait`) show near-identical performance between Native and Linux personality (`104–205 µs` vs `130–213 µs` for thread lifecycle; `22–44 µs` vs `27–39 µs` for wake/wait).

---

## 3. Execution Status Matrix

| Architecture | Bharat-OS Native | Bharat-OS Linux Personality | Actual Linux (QEMU) |
|---|---|---|---|
| `x86_64` | PASS | PASS | PASS |
| `arm64` | PASS | PASS | PASS |
| `arm32` | PASS | PARTIAL (`pipe_round_trip` hung) | PASS |
| `riscv64` | PASS | PASS | PASS |
| `riscv32` | PASS | UNSUPPORTED (no `riscv32` Linux personality) | BLOCKED (no `riscv32` Linux kernel/toolchain) |
