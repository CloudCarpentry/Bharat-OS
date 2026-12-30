---
title: Real-Time Support
status: Accepted
owner: Documentation Working Group
last_updated: 2026-12-30
tags:
  - docs
  - architecture
  - kernel
see_also:
  - README.md
---
# Real-Time Support

What a real-time program can rely on today, and what it cannot. Everything here was tested in QEMU and in host
tests only. No time was measured on hardware.

## What works

- **Fixed priorities.** The ready thread with the highest priority runs. Priorities 8 to 23 are for real-time
  tasks, 24 and more for system programs, and 0 to 7 for background work. A thread that becomes ready takes the
  CPU from one of lower priority as soon as that one is outside the kernel.
- **Own CPUs.** In a real-time or mixed product with enough CPUs, real-time programs do not share a CPU with
  ordinary ones, see [the partition contract](execution-mode-and-cpu-partition-contract.md).
- **Reserved memory** for kernel objects, also for one program, see
  [Kernel Memory Allocators](../../memory/kernel-memory-allocators.md).
- **Exact charging** of the time that a program runs, see [Time Accounting](time-accounting.md).
- **Time budgets.** A program can use a CPU only for so much time in every period, see below.

## Time budgets

![Two periods of a CPU: the runaway program runs for its 6 ms and rests, then the controller runs](../../../assets/architecture/scheduler/time-budgets.svg)

A launcher gives a program a budget on a CPU with `BH_PROCESS_OP_SET_BUDGET`, operation 54 of
`CAPABILITY_INVOKE`, for example 2 ms in every 10 ms. The reasons are in
[ADR-057](../../../adr/ADR-057-time-budgets.md), and the code is in `core/kernel/src/sched/sched_budget.c`.

- **All threads of the program on that CPU share it.** When it is used up, they rest until the next period.
  Priorities decide among all others as before.
- **Unused time is not saved.** Each period starts with a full budget.
- **It is all or nothing.** The kernel never promises more than the whole CPU. The first program gives what nobody
  has. Any other launcher gives a part of its own budget. The time goes back when the program is reaped.
- **At most 7 programs** have a budget on a CPU, and a period lasts from one tick to 10 seconds.
- **A program can run for a little too long**, until the next tick or the end of its system call. The next period
  then has less for it.

What to take care of in a product:

- **Give every real-time program a budget on each CPU that it may use**, and choose these CPUs with
  `BH_PROCESS_OP_PLACE`. A program has no limit on a CPU where it has no budget.
- **Launching is a right of its own.** A program that may start others can start one without a budget, and so can a
  Linux program that copies itself. Do not give a real-time program that right without need.
- **System calls run on the home CPU of the program** and count there. If it computes on another CPU, it may need a
  budget on both.
- **A service that works for a program uses its own time.**
- Budgets exist in kernels with the execution profile RT or MIX. Others answer `BH_ERR_NOT_SUPPORTED`.

At its start `rt-supervisor` runs a program that never stops above one with work in every period, twice on each
real-time CPU, and prints `RT_PROGRAMS: TIME_BUDGETS` if the second one was in time.

## What does not work yet

- **A program without a budget is not limited.** If it never stops computing, it keeps its CPU, and every program
  of lower priority there gets nothing, whatever budget that one has.
- **Nobody is told** that a program used up its budget or was late. That comes with the next step of
  [#1326](https://github.com/CloudCarpentry/Bharat-OS/issues/1326).
- **Deadlines are not watched.** `SCHED_POLICY_EDF`, `sched_admission_edf()` and `sched_admission_rms()` exist, but
  only kernel self-tests use them. They never give the time of an ended thread back.
- **Priority inheritance is not used.** `sched_pi.c` has no caller. A real-time thread that waits for a lock of a
  thread of lower priority can wait longer than expected.
- **The kernel itself is not interrupted by another thread.** The longest system call delays every other thread of
  that CPU, and its length is not proven.
