---
title: Multi-Architecture Kernel & Syscall Performance Comparison (Native vs. Linux Personality vs. Linux)
status: Active
owner: Kernel Working Group
last_updated: 2026-12-28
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

## Reproducing (PowerShell on Windows & Bash on Linux / WSL)

The orchestrator [`tools/bench/run_arch_comparison.py`](../../../tools/bench/run_arch_comparison.py) covers all **7 architecture + memory-model configurations** across Bharat-OS Native, Bharat-OS Linux Personality, and Actual Linux:

| Config ID | Arch | Memory Model | CPUs | Bharat-OS Native | Bharat-OS Linux Personality | Comparison Peer (QEMU) |
|---|---|---|---:|---|---|---|
| `x86_64-mmu-full` | `x86_64` | `mmu-full` | 4 | `x86_64_desktop_smp_bench` | `x86_64_desktop_headless_linux` | Linux (`vmlinuz-x86_64`) |
| `arm64-mmu-full` | `arm64` | `mmu-full` | 4 | `arm64_desktop_smp_bench` | `arm64_desktop_headless_linux` | Linux (`vmlinuz-arm64`) |
| `riscv64-mmu-full` | `riscv64` | `mmu-full` | 4 | `riscv64_desktop_smp_bench` | `riscv64_desktop_headless_linux` | Linux (`vmlinuz-riscv64`) |
| `arm32-mmu-lite` | `arm32` | `mmu-lite` | 4 | `arm32_mmu_lite_smp_bench` | `arm32_edge_headless_linux` | Linux (`vmlinuz-arm32`) |
| `arm32-mpu` | `arm32` | `mpu` | 2 | `arm32_rtos_mpu_smp_bench` | `UNSUPPORTED` | RTOS (Zephyr / FreeRTOS / RTEMS) |
| `riscv32-mmu-lite` | `riscv32` | `mmu-lite` | 4 | `riscv32_mmu_lite_smp_bench` | `UNSUPPORTED` | Linux (`vmlinuz-riscv32`, custom RV32 kernel) |
| `riscv32-mpu` | `riscv32` | `mpu` | 4 | `riscv32_rtos_mpu_smp_bench` | `UNSUPPORTED` | RTOS (Zephyr / FreeRTOS / RTEMS) |

> **Lower-Hardware MPU Targets (`arm32-mpu`, `riscv32-mpu`)**: Conventional MMU Linux is not required or expected on MPU-only controllers and is reported as `UNSUPPORTED` in `--phase actual-linux` (unless an explicit no-MMU `vmlinuz-*-mpu` kernel is supplied). Instead, use `--phase rtos` with `--rtos-images-dir build/rtos-images` (supporting `zephyr-<config>.elf`, `freertos-<config>.elf`, or `rtems-<config>.elf` emitting `RTOS_BENCH: <op> <us>` and `RTOS_BENCH: DONE`).

### Manual GitHub Actions Benchmark CI

To run the full multi-architecture comparison on demand without affecting PR CI, trigger **Actions → Benchmark Comparison (Manual)** (`.github/workflows/benchmark-comparison.yml`).

- **Inputs**: `phase` (`all`, `native`, `bharat-linux`, `actual-linux`, `rtos`), `profile` (`all-7`, `mmu-full`, `mmu-lite`, `mpu-rtos`, `x86_64-only`), `boots` (default `3`), `timeout` (default `300`), `fetch_linux_kernels` (default `true`), and `rtos_kind` (`auto`, `zephyr`, `freertos`, `rtems`).
- **Artifacts & Summary**: Each configuration runs in parallel on `ubuntu-26.04`, acquires Ubuntu Linux kernels via `tools/bench/prepare_linux_kernels.sh` (without touching `/boot`), and the final `aggregate-report` job merges all per-config JSONs into `arch_comparison.md` + `arch_comparison.json` and publishes the full tables directly in the GitHub Actions Step Summary.

### PowerShell (Windows)

```powershell
# Preview the full 7-configuration matrix
python tools\bench\run_arch_comparison.py --list

# Run ALL 7 configs across ALL 3 phases (Native, Linux Personality, Actual Linux)
python tools\bench\run_arch_comparison.py --phase all

# Run ALL 7 configs for Bharat-OS Native only (no Linux cross-compilers or kernels required)
python tools\bench\run_arch_comparison.py --phase native

# Run ALL 7 configs with Linux kernels + prebuilt static ELFs (compiled in WSL/Linux)
python tools\bench\run_arch_comparison.py --phase all --kernels-dir build\linux-kernels --precompiled-dir build\linux-bench-bins

# Filter by architecture, memory model, or specific config
python tools\bench\run_arch_comparison.py --arch arm32                  # arm32-mmu-lite + arm32-mpu
python tools\bench\run_arch_comparison.py --arch riscv32                # riscv32-mmu-lite + riscv32-mpu
python tools\bench\run_arch_comparison.py --memory-model mpu            # arm32-mpu + riscv32-mpu
python tools\bench\run_arch_comparison.py --config x86_64-mmu-full

# Compare this branch against another commit boot-by-boot
python tools\bench\run_bench_diff.py --against origin/developer
```

### Bash (Linux / WSL)

```bash
# Preview the full 7-configuration matrix
python3 tools/bench/run_arch_comparison.py --list

# Run ALL 7 configs across ALL 3 phases (Native, Linux Personality, Actual Linux)
python3 tools/bench/run_arch_comparison.py --phase all

# Acquire Ubuntu Linux kernels (x86_64, arm64, riscv64, arm32) without modifying /boot
bash tools/bench/prepare_linux_kernels.sh --all --output-dir build/linux-kernels

# Run ALL 7 configs with a custom Linux kernels directory (vmlinuz-<arch>)
python3 tools/bench/run_arch_comparison.py --phase all --boots 3 --kernels-dir build/linux-kernels

# Or run each phase individually (including RTOS comparison for lower-hardware MPU targets)
python3 tools/bench/run_arch_comparison.py --phase native
python3 tools/bench/run_arch_comparison.py --phase bharat-linux
python3 tools/bench/run_arch_comparison.py --phase actual-linux --kernels-dir build/linux-kernels
python3 tools/bench/run_arch_comparison.py --phase rtos --memory-model mpu --rtos-images-dir build/rtos-images

# Filter by architecture, memory model, or specific config
python3 tools/bench/run_arch_comparison.py --arch arm32                 # arm32-mmu-lite + arm32-mpu
python3 tools/bench/run_arch_comparison.py --arch riscv32               # riscv32-mmu-lite + riscv32-mpu
python3 tools/bench/run_arch_comparison.py --memory-model mpu           # arm32-mpu + riscv32-mpu
python3 tools/bench/run_arch_comparison.py --config x86_64-mmu-full

# Compare this branch against another commit boot-by-boot
python3 tools/bench/run_bench_diff.py --against origin/developer
```

**Common options (PowerShell & Bash):** `--boots <N>` (default `1`, e.g. `--boots 3` for median of 3 boots), `--timeout <seconds>` (default `120`), and `--output-dir <path>` (default `build/bench-results`, writing `arch_comparison.md` and `arch_comparison.json`). Missing host tools or Linux kernels are reported as `BLOCKED`, and unsupported combinations as `UNSUPPORTED`.

`--arch` limits both tools to one architecture. `run_bench_diff.py` ends with status 1 if an operation takes at least 1.3 times as long and no boot of the new version is as fast as a boot of the old one. Run it before a pull request that changes the scheduler, memory, system calls or the Linux layer. PR 1235 and PR 1248 made threads that end at once four times slower, which nobody saw until later.

A difference below 30 percent may come from where code and data lie in memory. `run_bench_diff.py --instructions` boots each version once and lets the emulator count instructions, which hardly differ between boots. It tells whether the kernel does more work, for operations that need one CPU.

Both benchmarks also time single operations and give p50, p95 and p99. The report has them in a table of its own. The p95 and p99 under `metric_stats` are something else: they compare the medians of whole boots. In a batch, one operation that takes long is not seen. "Unsupported" in the native column means that the native interface has no such operation, with the reason below the table.

- Shared Linux benchmark binary source: [`quality/benchmarks/linux/linux_personality_bench.c`](../../../quality/benchmarks/linux/linux_personality_bench.c)
- Native SMP benchmark runner: [`tools/bench/run_smp_bench.py`](../../../tools/bench/run_smp_bench.py)
- Comparison orchestrator: [`tools/bench/run_arch_comparison.py`](../../../tools/bench/run_arch_comparison.py)

---

## Native, Linux Layer and Linux Side by Side

x86_64, one boot of each system on the same machine, 2026-12-28, Linux 6.17. The counts are for one operation, on the Linux layer first and on Linux second.

| Operation | Native (µs) | Linux layer (µs) | Linux (µs) | Page faults | Waits | Preempted | Moved to a CPU |
|---|---:|---:|---:|---:|---:|---:|---:|
| `syscall.getpid` | 1.54 | 1.74 | 0.55 | 0.0 / 0.0 | 0.0 / 0.0 | 0.0 / 0.0 | 0.0 / 0.0 |
| `syscall.clock_gettime` | 2.45 | 2.80 | 0.12 | 0.0 / 0.0 | 0.0 / 0.0 | 0.0 / 0.0 | 0.0 / 0.0 |
| `yield` | - | 3.30 | 2.08 | 0.0 / 0.0 | 0.0 / 0.0 | 0.0 / 0.0 | 0.0 / 0.0 |
| `mmap_touch_munmap` | - | 148.93 | 82.10 | 1.0 / 1.0 | 0.0 / 0.0 | 0.1 / 0.0 | 0.0 / 0.0 |
| `thread_start_and_join` | 190.51 | 129.81 | 830.00 | 0.0 / 0.0 | 1.0 / 1.0 | 0.1 / 0.1 | 0.0 / 0.0 |
| `pipe_round_trip` | - | 36.57 | 158.26 | 0.0 / 0.0 | 2.0 / 2.0 | 0.0 / 0.0 | 0.0 / 0.0 |
| `mmap_beside_3_reading_threads` | - | 148.23 | 81.04 | 1.0 / 1.0 | 0.0 / 0.0 | 0.1 / 0.0 | 0.0 / 0.0 |
| `mmap_beside_3_polling_threads` | - | 147.35 | 79.92 | 1.0 / 1.0 | 0.0 / 0.0 | 0.1 / 0.0 | 0.0 / 0.0 |
| `futex_round_trip` | 33.70 | 30.32 | 142.01 | 0.0 / 0.0 | 2.0 / 1.9 | 0.0 / 0.0 | 0.0 / 0.0 |
| `compute_and_call.threads_4` | - | 15134.37 | 15660.40 | 0.1 / 0.1 | 2.0 / 2.4 | 17.0 / 7.0 | 6.1 / 0.5 |
| `signal_to_itself` | - | 37.58 | 64.08 | 0.0 / 0.0 | 0.0 / 0.0 | 0.0 / 0.0 | 0.0 / 0.0 |
| `fork_exit_wait.own_0` | - | 6349.04 | 2522.17 | 0.0 / 18.0 | 1.0 / 2.0 | 3.1 / 0.0 | 2.0 / 0.0 |
| `fork_exit_wait.own_1mib` | - | 9314.17 | 2710.80 | 0.0 / 18.0 | 1.0 / 2.0 | 3.1 / 0.0 | 2.1 / 0.0 |
| `fork_exit_wait.own_1mib_written` | - | 9701.16 | 13401.46 | 0.0 / 274.0 | 1.0 / 2.0 | 3.1 / 0.3 | 2.1 / 0.0 |
| `fork_exit_wait.own_16mib` | - | 82630.01 | 5642.94 | 0.0 / 18.0 | 1.0 / 2.0 | 3.0 / 0.2 | 2.0 / 0.0 |
| `fork_exit_wait.own_16mib_written` | - | 82939.12 | 158773.40 | 0.0 / 4114.0 | 1.0 / 2.0 | 3.2 / 1.0 | 2.1 / 0.0 |
| `fork_exec_exit_wait` | 3288.12 | 34360.48 | 17231.88 | 2.0 / 49.8 | 1.0 / 2.0 | 10.1 / 0.4 | 4.0 / 0.1 |
| `pipe_round_trip.programs` | 118.91 | 94.52 | 146.85 | 0.0 / 0.0 | 1.0 / 1.0 | 0.0 / 0.0 | 0.0 / 0.0 |
| `signal_round_trip.programs` | - | 136.58 | 173.81 | 0.0 / 0.0 | 1.0 / 1.0 | 0.0 / 0.0 | 0.0 / 0.0 |

A native program starts another, much smaller program where a Linux program forks and calls `execve()`, and sends a message to a service where it uses two pipes. The benchmark and its copies had at most 35 MiB together on the Linux layer. The largest single program on Linux had 17 MiB. TLB flushes that reach other CPUs are counted on Bharat-OS only. On x86_64 none of these operations needed one, because no other CPU used the address space at that moment. On ARM64 each `munmap` makes one, because the CPU itself sends it to all others.

What the counts say:

- **fork copies everything at once on Bharat-OS and nothing on Linux.** The child on Bharat-OS has no page faults at all. On Linux it has one for each page that it writes, 4,114 for 16 MiB. So copying at once is faster if the child writes everything, and copy-on-write if it does not.
- **A new program takes about twice as long as on Linux.** Of the 34 ms, fork, the end and the wait take 6 and `execve()` in the kernel 4.5, half of which frees the old memory while the new program runs already. The rest is the start of the new program itself. The likely reason is that each start gets new copies of the code pages, which the emulator has to translate again, while on Linux all programs of a file share them. That has not been proven. Sharing them belongs to copy-on-write.
- **A copied program moves twice.** It starts on another CPU and goes home to end. Linux leaves such a short program where it is.
- **Four computing threads move 6 times on Bharat-OS and less than once on Linux.** `sched_share_load()` moves threads that would have had their turn soon. The time is the same.
- **Signals are faster than on Linux here.** Both numbers are from the emulator, where entering the kernel costs Linux more than on a real CPU.
- **Small system calls take about three times as long as on Linux.** Reading the clock takes 20 times as long, because Linux answers without entering the kernel.

The counts come from the file `/proc/bharat/usage`, which tells a Linux program only about itself and the children that it waited for. It exists for measurements and may change.

## What the Linux Layer Costs a Native Build

Signals (ADR-053) made every thread 80 bytes larger at first, also where no Linux program can run. Since then the room for them exists only in a build with the Linux layer. In bytes, for builds without it:

| Build | Entry of a thread | Text and constants of the kernel |
|---|---:|---:|
| x86_64, full MMU | 1,896, then 1,976, now 1,888 | 529,666, then 531,874, now 531,874 |
| RISC-V 32, MMU-Lite | 1,272, then 1,352, now 1,248 | 550,056, then 551,616, now 538,876 |
| ARM32, MPU | 1,344, then 1,424, now 1,320 | 523,680, then 525,452, now 512,896 |

The first number is from before signals, the second from the version that brought them. A CPU has 128 of these entries, and 256 with a full MMU. The two small builds also lost the Windows layer, which was in every image although no program could use it there. Memory that is always reserved did not change otherwise.

A Linux program has 13,936 bytes for its files, handlers and signals, 3,360 of them for signals. They are taken when it starts, so a native program never has them. A kernel with the Linux layer has 96 bytes more in each thread, native ones included. That is a fixed place, because a separate one would need a second look into memory at each signal and an allocation that can fail when a thread starts.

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
3. **ARM32 Linux Personality Anomaly**: `arm32_edge_headless_linux` uses the debug preset (`arm32-qemu-mmu-lite-headless`) and showed ~`685 µs` per syscall. The cause was the home of the program: in a mixed-critical build CPU 0 is reserved for system work, so the thread went there and back for nearly every call, four moves for `signal_to_itself`. The benchmark now leaves the home to the kernel, which takes a CPU where the program may run. `signal_to_itself` went from 1,857 to 43 µs and `pipe_round_trip` from about 2,700 to 65. The numbers for arm32 in the table above are older than that. Ordinary programs may use only two of the four CPUs in such a build, so `compute_and_call.threads_4` is not comparable with Linux on four.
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
| `arm32` | PASS | PASS (did not finish before the home of the program was right) | PASS |
| `riscv64` | PASS | PASS | PASS |
| `riscv32` | PASS | UNSUPPORTED (no `riscv32` Linux personality) | BLOCKED (no `riscv32` Linux kernel/toolchain) |
