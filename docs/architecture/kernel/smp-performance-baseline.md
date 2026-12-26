---
title: SMP Performance Baseline
status: Active
owner: Kernel Working Group
last_updated: 2026-12-25
tags:
  - docs
  - architecture
  - performance
see_also:
  - cpu-failure-handling.md
  - ../../adr/ADR-016-owner-local-scheduler-entities.md
---
# SMP Performance Baseline

What kernel operations cost on one CPU and between CPUs, and what follows from that. Apart from four calls, every system call still runs on the home CPU of its program.

## What These Numbers Are

They come from QEMU 8.2 translating instructions on a four-core x86_64 host, without hardware virtualization. They are **not hardware performance**. They say nothing about caches, memory or real interrupt latency, and a RISC-V column cannot be compared with an x86_64 column. What they do show is how much software an operation runs through, and whether it waits for a timer tick. Compare rows within one column only.

Nothing else ran on the system while an operation was measured. Behaviour under load is not measured yet.

```bash
python3 tools/bench/run_smp_bench.py                 # all targets, 1 and 4 CPUs, 3 boots each
python3 tools/bench/run_smp_bench.py --target riscv64_desktop_smp_bench --cpus 4 --boots 1
```

The runner writes every boot's log, `smp_bench.json` and `smp_bench.md` to `build/bench-results`. It refuses a boot that is incomplete, that reports a failure, or in which programs ran during the kernel's measurements.

## Results

Median of three boots in microseconds, four CPUs. Each boot takes 201 samples in the kernel, or 21 batches in a program. In 120 of the 152 measured cases the medians of the three boots stayed within 20 percent of each other. The rest differed more: up to 87 percent, and one local share by a factor of three. A small difference between two versions therefore needs more boots.

"Home" is the CPU that owns a program's capabilities and address space. A program is "away" when it computes on another one, and then each system call takes its thread home and back.

| Operation | x86_64 | ARM64 | RISC-V 64 | ARM64 MMU-Lite | RISC-V 32 MPU |
|---|---:|---:|---:|---:|---:|
| Compute a checksum, at home | 811 | 854 | 838 | - | - |
| The same, away | 929 | 943 | 930 | - | - |
| System call that does nothing, at home | 3.8 | 4.5 | 4.3 | - | - |
| The same, away | 3,931 | 4,028 | 4,134 | - | - |
| IPC round trip, service on the same CPU | 497 | 807 | 2,581 | - | - |
| IPC round trip, service on another CPU | 1,019 | 1,504 | 3,057 | - | - |
| IPC round trip, service on the home CPU, program away | 18,992 | 20,367 | 22,639 | - | - |
| Yield | 4.4 | 8.9 | 8.4 | 9.1 | 12.2 |
| Create a thread and let it run, same CPU | 78.6 | 101 | 89.7 | 107 | 115 |
| The same, another CPU | 174 | 196 | 200 | 191 | 210 |
| Move a thread to another CPU and back | 5,006 | 5,436 | 5,476 | 5,688 | 11,428 |
| Look up a capability | 0.4 | 0.6 | 0.8 | 0.7 | 2.6 |
| Share, same CPU | 0.7 | 0.8 | 1.8 | 1.0 | 2.5 |
| Share, another CPU | 76.1 | 116 | 86.7 | 79.9 | 93.2 |
| Fetch from another CPU | 77.2 | 106 | 113 | 86.8 | 100 |
| Revoke, one copy on the same CPU | 60.2 | 94.4 | 571 | 118 | 126 |
| Revoke, one copy on another CPU | 345 | 518 | 1,408 | 440 | 441 |
| Revoke, copies on three other CPUs | 1,071 | 1,475 | 2,741 | 1,172 | 1,430 |
| Unmap a page and flush it on four CPUs | 111 | 81.0 | 135 | 81.4 | - |
| Unmap and flush, booted with one CPU | 4.9 | 9.8 | 28.0 | 10.5 | - |

The real-time images have no program that measures. The checksum is the control: "away" includes two readings of the clock per 40 rounds, which are system calls and explain the difference.

## Changes Since the Baseline

The table above is kept as it was measured first. Later measurements were made the same way on the same host, in microseconds, four CPUs.

**A revoke no longer searches if nothing left the CPU** (`cap_tree_may_have_left_cpu()`):

| Operation | x86_64 | ARM64 | RISC-V 64 | ARM64 MMU-Lite | RISC-V 32 MPU |
|---|---:|---:|---:|---:|---:|
| Revoke, one copy on the same CPU | 60.2 to 2.5 | 94.4 to 3.1 | 571 to 3.8 | 118 to 3.3 | 126 to 5.1 |
| IPC round trip, service on the same CPU | 497 to 188 | 807 to 328 | 2,581 to 335 | - | - |
| IPC round trip, service on another CPU | 1,019 to 812 | 1,504 to 1,235 | 3,057 to 2,216 | - | - |

A revoke with copies on other CPUs still searches.

**The answers to the steps of a thread move interrupt the CPU that waits for them** (`sched_ring_mover()`), and a move that has to wait until the thread left its CPU goes on right after that switch:

| Operation | x86_64 | ARM64 | RISC-V 64 | ARM64 MMU-Lite | RISC-V 32 MPU |
|---|---:|---:|---:|---:|---:|
| Move a thread to another CPU and back | 5,006 to 517 | 5,436 to 761 | 5,476 to 807 | 5,688 to 695 | 11,428 to 530 |
| System call that does nothing, away | 3,931 to 619 | 4,028 to 895 | 4,134 to 923 | - | - |
| IPC round trip, service on the home CPU, program away (includes the faster revoke) | 18,992 to 3,171 | 20,367 to 4,821 | 22,639 to 4,932 | - | - |

A system call away from home still costs 160 to 215 times one at home. What is left is the work of two moves, not waiting for ticks.

**A system call that uses nothing of the program's home runs where the program is** (`native_runs_on_any_cpu()`): doing nothing, yielding, sleeping and reading the clock. The host was slower on that day, also for operations that did not change, so both versions were measured again, one right after the other. Do not compare this table with those above.

| Operation, program away from home | x86_64 | ARM64 | RISC-V 64 |
|---|---:|---:|---:|
| System call that does nothing | 966 to 3.6 | 1,402 to 4.8 | 1,324 to 5.2 |
| Read the clock | 995 to 4.6 | 1,456 to 6.2 | 1,304 to 6.1 |
| Call with a capability, which still goes home | 861 to 822 | 1,524 to 995 | 1,299 to 1,220 |

The first two now cost the same as at home. The third row did not change in the code. Its difference on ARM64 shows how far two runs can lie apart.

## What Is Expensive, and Why

This section explains the baseline.


**A system call away from home costs about a thousand times one at home.** Nearly all of it is waiting, not work. A move takes several steps (ADR-016). The command that starts a step interrupts the other CPU, but the answer does not (`sched_remote_respond_cell()`), so the source finds it at its next tick. A trial that also sent an interrupt with the answer brought a system call away from 3,931 to 1,364 µs on x86_64 and from 4,134 to 1,834 µs on RISC-V 64. That is still about 400 times the cost at home.

**A revoke costs 50 to 300 times a share, even if the capability never left the CPU.** `cap_remote_revoke()` looks at every slot of every capability table on the CPU, four times, to find copies that came from elsewhere. A trial that skipped this when no entry below the revoked one had been shared with another CPU brought a local revoke from 60 to 3.1 µs on x86_64 and from 571 to 4.5 µs on RISC-V 64.

**IPC is slow because of revokes.** Each round trip creates and closes the capabilities for its reply. The same trial brought a round trip on one CPU from 497 to 199 µs on x86_64 and from 2,581 to 399 µs on RISC-V 64.

**Sharing, fetching and flushing between CPUs do not wait for ticks.** They cost about 75 to 135 µs.

The trials are not part of the kernel. They ran two boots each, one change at a time, only to test the explanation. They were not reviewed for correctness.

## Which Operations Get Which Path

| Operation | Recommendation | Order |
|---|---|---|
| Revoke of a capability that never left the CPU | **Local fast path**: walk only the entries below it. | Done |
| Steps of a thread move | Keep the protocol and send an interrupt with the answer | Done |
| Revoke with copies on other CPUs | Owner-directed as today, but find the children of an entry without searching all tables | 1 |
| System calls that use nothing of the program's home, such as reading the clock and yielding | Run them on the current CPU | Done |
| System calls that use the program's capabilities or address space | Keep them at home. Sending the request home instead of the thread is worth a design only if a measured workload needs it. | Later |
| Share, fetch and TLB flush between CPUs | Keep owner-directed messages | None |
| Capability lookup, share on the same CPU, yield | Already local | None |

A program that uses its capabilities or IPC often belongs on its home CPU, and a client and the service it calls often belong on the same one.

## A Defect That the Benchmark Found

About one in four x86_64 boots of the benchmark ended in a kernel panic. The idle thread is switched out inside the interrupt that woke it. When it came back, the next interrupt could arrive before the first had ended and switch again. Under steady traffic between CPUs these piled up on the boot CPU's stack until it overwrote the page tables below it. An interrupt that finds the idle thread inside another one now leaves a note, and the first one serves it before it ends (`sched_idle_irq_end()`, tested by `host_test_sched_migration`).

## Not Measured

- Several programs or CPUs that compete for the same service, table or run queue.
- Real hardware.
- System calls and IPC on the real-time images, and anything on ARM32.
