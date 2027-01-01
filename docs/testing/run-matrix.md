---
title: Unified Multi-Arch SMP Run Matrix
status: Draft
owner: Documentation Working Group
last_updated: 2026-04-25
tags:
  - docs
  - testing
see_also:
  - README.md
---
# Unified Multi-Arch SMP Run Matrix

Bharat-OS supports a systematic execution matrix to test Single-core (UP) and Multi-core (SMP) operations across varying architectures and execution profiles.

## Architecture & Board Support

The runtime behavior and SMP capability differ based on the target architecture and the underlying machine/board selected:

| Arch    | Board           | Runner                | SMP Supported | Notes                                      |
| ------- | --------------- | --------------------- | ------------- | ------------------------------------------ |
| x86_64  | qemu-virt       | `qemu-system-x86_64`  | ✅           | Four CPUs.                                 |
| arm64   | virt            | `qemu-system-aarch64` | ✅           | Four CPUs.                                 |
| riscv64 | virt            | `qemu-system-riscv64` | ✅           | Four CPUs.                                 |
| arm32   | virt            | `qemu-system-arm`     | ✅           | Four CPUs with MMU-Lite.                   |
| arm32   | mps3-an536      | `qemu-system-arm`     | ✅           | Two Cortex-R52 CPUs with an MPU.           |
| arm32   | avh-corstone310 | `VHT_Corstone_SSE-310`| ❌           | Cortex-M single-core board. No SMP support.|
| riscv32 | virt            | `qemu-system-riscv32` | ✅           | Four CPUs with MMU-Lite or MPU.            |

SMP support means that the `*_smp_headless` targets of that row pass in QEMU. In all of them programs
can compute on any CPU and can have their home, where their system calls run, on any CPU.

Four more targets stop one of the four CPUs on purpose: `x86_64_desktop_smp_fault_headless`,
`riscv64_desktop_smp_fault_headless`, `arm64_rtos_mmu_lite_smp_fault_headless` and
`riscv32_rtos_mpu_smp_fault_headless`. See `docs/architecture/kernel/cpu-failure-handling.md`.

Ten targets are built with `BHARAT_SCHED_BUDGET_REQUIRED`: programs get a real-time priority only with
a time budget. Two of them run a conveyor belt, see below. Of the eight in the table, those with * also keep time
for the system, and those with † keep time for threads that have a lock. See `docs/architecture/kernel/scheduler/realtime.md`.

| Profile | Targets | When |
| ------- | ------- | ---- |
| RT      | `arm64_rtos_mmu_lite_smp_budget_headless`†, `arm64_rtos_mmu_lite_budget_headless`*† with one CPU | Every pull request |
| RT      | `x86_64_rtos_mmu_lite_smp_budget_headless`, `riscv64_rtos_mmu_lite_smp_budget_headless`, `riscv32_rtos_mpu_smp_budget_headless`*†, `arm32_rtos_mpu_smp_budget_headless`*† | Gate 4, which is started by hand today |
| MIX     | `riscv32_mmu_lite_smp_budget_headless`* | Every pull request |
| MIX     | `arm32_mmu_lite_smp_budget_headless` | Gate 4, which is started by hand today |

Three targets show the watchdog: `arm64_rtos_mmu_lite_watchdog_headless` and
`riscv32_rtos_mpu_watchdog_headless` hang on purpose and are restarted by a watchdog device,
and `x86_64_rtos_mmu_lite_watchdog_headless` shows the virtual one. See
`docs/architecture/kernel/watchdog-and-supervision.md`.

`arm64_rtos_mmu_lite_conveyor_headless` runs a simulated conveyor belt and breaks its sensor and its
programs one after the other, and lets other programs overload the CPU, with required time budgets. `arm64_edge_smp_conveyor_headless` does it on one of four
CPUs, beside services and programs in the background (MIX). `arm64_industrial_conveyor_headless` runs
the belt with the image of a pack. See `docs/architecture/services/sensor-to-actuator.md`.

## Usage

The centralized runner is `tools/build.py` (which powers the wrappers `./build.sh` and `.\build.ps1`).

### Specify CPUs

To test an SMP configuration, you can pass the `--cpus` option alongside the run flags. Note that SMP must be supported by the run target as defined in the matrix above.

```bash
# Run on 1 CPU
./build.sh run --target x86_64_desktop_mmu

# Run on 4 CPUs
./build.sh run --target x86_64_desktop_mmu

# Run ARM32 with SMP (virt path)
./build.sh run --target arm32_virt_mmu
```

If you specify `--cpus N` (where N > 1) for a board without SMP support (like `avh-corstone310`), the runner will intentionally fail rather than pretending to provide SMP capabilities.

### Matrix Mode

For a powerful, automated approach, you can run a pre-curated test matrix using the `--matrix` option:

```bash
./build.sh all --matrix
```

This sequentially configures, builds, and runs headless tests against a curated list of build configurations and CPU counts, including single-core and multi-core configurations across architectures. At the conclusion of the matrix execution, a summary is provided showing the pass/fail status of each configuration.
