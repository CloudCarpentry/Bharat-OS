# Bharat-OS Embedded Real-Time Benchmark Specification (`APP_009`)

## 1. Measurement Methodology & Execution Domains

Every benchmark run of `APP_009` (`experience/apps/aries_v3/app09_rt_bench.c`) explicitly reports its `EXECUTION_DOMAIN` and never presents emulator virtual-time or host wall-clock numbers as silicon hardware performance:
- `HOST`: Host x86_64 CTest/pytest unit tests (synthetic clock).
- `SIMULATED_VIRTUAL_TIME`: Antmicro Renode RV32IM virtual-time simulation (`100 MHz` virtual clock).
- `QEMU`: QEMU system emulation (when applicable).
- `PHYSICAL_HARDWARE`: Physical C-DAC ARIES v3.0 silicon (`NOT_RUN` until board evidence is collected).

### Metrics Collected (Min / p50 / p95 / p99 / Max)
1. **Mutex lock/unlock latency** (`bh_rt_mutex_lock` + `bh_rt_mutex_unlock`)
2. **Semaphore give/take latency** (`bh_rt_sem_give` + `bh_rt_sem_take`)
3. **Bounded message queue send/recv latency** (`bh_rt_mqueue_send` + `bh_rt_mqueue_recv`)
4. **Scheduler dispatch overhead** (`bh_rt_sched_run_once`)
5. **Timer event-to-task dispatch latency** (`bh_rt_event_set` in timer callback -> task execution)
6. **Task activation cycles**, **timer IRQ count**, **max timer drift**, **deadline misses**, **CPU busy/idle time**, **stack HWM**, **SRAM total**, and **firmware image size**.
7. **Context-switch time**: Explicitly reported as `N/A` on the cooperative callback runtime (no independent preemptive task stacks).

## 2. WP-11 Cross-RTOS Comparison Architecture

| RTOS / Runtime | Target Class | Scheduling Model | Memory Footprint Target | Status in Bharat-OS Repo |
|---|---|---|---|---|
| **Bharat-OS Native Compact RT** | RV32IM MCU (256 KiB) | Priority + RR cooperative/periodic | ~21–43 KiB SRAM | **Measured (Renode Virtual Time)** |
| **Bharat-OS POSIX Micro** | RV32 / ARM32 | Preemptive threads + POSIX shims | TBD | **NOT_RUN** (Design gap below) |
| **FreeRTOS** | RV32IM / Cortex-M | Preemptive priority | ~10–24 KiB SRAM | External baseline (TBD) |
| **Zephyr RTOS** | RV32IM / Cortex-M | Preemptive priority / EDF | ~24–64 KiB SRAM | External baseline (TBD) |
| **RT-Thread** | RV32IM / Cortex-M | Preemptive priority | ~16–48 KiB SRAM | External baseline (TBD) |
| **Apache NuttX** | RV32IM / Cortex-M | Preemptive POSIX RTOS | ~32–96 KiB SRAM | External baseline (TBD) |
| **Linux (Separate Class)** | MMU-capable AP (Sv32/Sv39) | CFS / PREEMPT_RT | >= 16 MiB RAM | Out of scope for 256 KiB ARIES v3.0 |

*Claim Discipline: Bharat-OS makes no comparative speed claims against FreeRTOS, Zephyr, RT-Thread, or NuttX until equivalent workloads are measured on identical silicon.*

## 3. Native Compact RT vs. POSIX Micro Embedded Design Gap Analysis

1. **Task Contexts**: Native Compact RT uses single-stack run-to-completion callbacks (`~100 B` per TCB); POSIX Micro requires per-thread stacks (`>= 2 KiB` each) and `context_switch.S` save/restore.
2. **Syscall / ABI Overhead**: Native Compact RT calls `bh_rt_*` directly in M-mode; POSIX Micro translates `pthread_*`, `clock_gettime`, `mq_*`, and `sem_*` through personality shims.
3. **Memory Budget**: Native Compact RT fits comfortably in a **32 KiB SRAM budget** (`riscv32_aries_v3_native_32k.yaml`); POSIX Micro requires `>= 128–256 KiB` due to per-thread stacks and descriptor tables.
