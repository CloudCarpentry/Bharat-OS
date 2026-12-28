---
title: Waiting for Kernel Objects
status: Accepted
owner: Documentation Working Group
last_updated: 2026-12-28
tags:
  - docs
  - adr
see_also:
  - ../architecture/kernel/tasks-threads/program-threads.md
  - ../architecture/personalities/linux/running-linux-programs.md
  - ADR-049-device-interrupts-wake-programs.md
date: 2026-12-28
---
# Context

A Linux thread that waited for a pipe, an eventfd, a timerfd, `poll()` or `epoll_wait()` asked again and again and gave
the CPU away in between. A program that only waited kept one CPU busy. The kernel could already let a thread sleep, but
for one thing at a time and mostly within one program. `fork` needs pipes between programs, `wait4` needs the end of
any child, and `WaitForMultipleObjects` of Windows needs several objects at once.

# Decision

1. **An object that can be waited for contains a `wait_source_t`** (`sched/wait_source.h`). Whoever changes the object
   calls `wait_source_notify()` after the change. The source knows nothing of Linux or of files.
2. **A thread waits for a set of sources.** It begins the set, adds the sources, looks at the objects, and then sleeps
   or cancels. A change after the source was added is not missed, on whatever CPU it happens.
3. **Waking is not a result.** A thread looks again after every wait. What "ready" means belongs to the object, so
   levels, counters and Windows events that reset themselves can all be built on it.
4. **The time to wait is a point on the monotonic clock,** so a wait that starts again does not get longer.
5. **There is no list or lock for all.** Each source has its own lock. The sleep itself uses the existing
   `thread_wait_begin()` with the id of the thread as key, which spreads over 64 locks and wakes across CPUs.
6. **The set is on the stack of the waiting thread** and needs no memory. If the thread is ended while it waits, the
   kernel takes the set out before it frees the stack.

# Consequences

- A Linux program with three waiting threads takes 2.8 percent of a host CPU instead of 101.6 on x86_64 in QEMU. This
  has not been measured on hardware.
- A round trip through two pipes between threads on one CPU takes about 30 µs instead of 25. Both threads used to
  be awake, so there was nothing to wake.
- `wait_source_notify()` is not for interrupt handlers. They use `sched_irq_work_add()` first (ADR-049).
- The memory of a source has to outlive the threads that wait for it. The Linux objects are in tables that are never
  freed, and have an age that tells a thread whether the place was used again meanwhile.
- This is an interface inside the kernel. It adds no operation number and no layout that programs see.
