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

## What does not work yet

- **Nothing limits the time of a program.** A real-time program that never stops computing keeps its CPU, and
  every program of lower priority there gets nothing. The decision is to give each admitted program a budget for
  each period, and to let it wait for the next period when the budget is used up
  ([#1326](https://github.com/CloudCarpentry/Bharat-OS/issues/1326)).
- **Deadlines are not watched.** `SCHED_POLICY_EDF`, `sched_admission_edf()` and `sched_admission_rms()` exist, but
  only kernel self-tests use them. They never give the time of an ended thread back.
- **Priority inheritance is not used.** `sched_pi.c` has no caller. A real-time thread that waits for a lock of a
  thread of lower priority can wait longer than expected.
- **The kernel itself is not interrupted by another thread.** The longest system call delays every other thread of
  that CPU, and its length is not proven.
