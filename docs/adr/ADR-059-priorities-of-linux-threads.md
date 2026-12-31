---
title: Real-time priorities of Linux programs
status: Accepted
owner: Kernel Working Group
last_updated: 2026-12-30
tags:
  - architecture
  - scheduler
  - linux
see_also:
  - ../architecture/personalities/linux/running-linux-programs.md
  - ADR-058-priority-inheritance.md
---

# ADR-059: Real-time priorities of Linux programs

## Context

Linux programs choose real-time priorities from 1 to 99 with `sched_setscheduler()`. Bharat-OS has 32 priorities in all.
Programs have 8 to 23, and those from 24 are for system programs. A normal Linux program runs with 10, so 13 are left
above it. Priority inheritance (ADR-058) has no effect while all threads of a program have the same priority.

## Decision

- **Linux programs have 13 real-time priorities, 1 to 13.** They are the priorities 11 to 23 of the kernel. A higher
  number fails with `EINVAL`. `sched_get_priority_max()` returns 13, so a program that asks gets a true answer.
- **The launcher decides how far a program may go.** `priority` in its request is the limit for all threads, as for native
  programs. `RLIMIT_RTPRIO` shows it, and a higher request fails with `EPERM`. A program that was started like any other
  has the limit 0, and so has no real-time priorities.
- **A program with a higher limit still starts as a normal one**, and raises its threads itself, as on Linux.
- **`SCHED_FIFO` has no time slice**, `SCHED_RR` and `SCHED_OTHER` have the usual one of 10 ms. Other policies fail with
  `EINVAL`.

## Alternatives

- **Accept 1 to 99 and share the 13 priorities.** More programs would run without a change. But threads that are to have
  different priorities would sometimes have the same one, and nobody would be told.
- **More priorities in the kernel.** Every queue of every CPU would grow, also in small products.
- **No limit from the launcher.** Any Linux program could then keep a CPU from all others.

## Consequences

- A program with fixed numbers above 13 has to be changed. It should ask for the range, as POSIX says.
- The numbers are visible to programs. The range can grow later, but the order of its priorities must stay.
- A thread without a time slice was new for the scheduler. A message from another CPU that arrived while the thread was
  in the kernel used to wait for the end of the slice. Now the next tick looks for it.
- Priorities are kept on each CPU, not over all CPUs. A thread can wait on one CPU while a less urgent one runs on
  another, until the scheduler moves one of them.
