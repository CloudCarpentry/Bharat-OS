---
title: Time Accounting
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
# Time Accounting

How the kernel measures how long a thread has run. Each CPU counts for the threads that it runs, so no lock is
needed.

## What is charged

`sched_charge_time()` reads the counter of the monotonic clock and gives the time since its last call to the
running thread. It is called

- at every switch to another thread,
- at every tick, and
- when somebody asks for the time of a program (`process_usage()`).

So the length of a tick does not matter. A program that always leaves the CPU just before the tick is charged
like any other. Before, a thread was charged one tick if it happened to run when the tick came.

- **Interrupts count for the thread that they interrupt.** The same holds for messages of other CPUs that are
  served meanwhile.
- **A system call counts for the thread that makes it**, on every CPU where it runs. Work that a service does for
  a program counts for the service.
- **The idle thread** is charged like the others.
- What a thread on another CPU has used since its last tick or switch is missing until the next one.

## Who pays for work that is done for somebody

| Work | Who pays | What limits it |
|---|---|---|
| A program's own code, faults and system calls on the CPU where it is | the program, there | its budget there |
| System calls that need the home CPU | the program, at home. Its thread goes there | its budget there, which a real-time program must have with `BHARAT_SCHED_BUDGET_REQUIRED` |
| Start and end of a program, and memory that is given back then | who starts or ends it | the priority and [the pauses](realtime.md#long-work-in-the-kernel) |
| Work of a service after a request | the service | the budget of the service, or the [time for the system](realtime.md#time-for-the-system) |
| The same with `BHARAT_IPC_CALLER_PAYS`, while a caller with a budget on that CPU waits | [the caller](realtime.md#the-caller-pays), then the service | the budget of the caller there. After that, as above |
| Threads of the kernel itself | nobody else | nothing, but it counts as time for the system |
| Moving a thread, waking it, or changing its priority on another CPU | the sender for sending. The program that runs there for the rest | the sender's budget, and at most 256 commands of each CPU at a time |
| Taking pages out of the TLB of other CPUs | the same | the sender's budget. It waits for the answers |
| Clean-up of an ended thread, and other work in a tick | the program that the tick interrupts | a few steps in each tick |
| Interrupts of devices | the program that they interrupt | nothing in the kernel |

In the last four rows somebody pays for work that is not theirs. This is **interference that is known and not counted for
each program**. The response benchmark [measures it](../../../reviews/BH-RT-ADMISSION-001D-interference-and-exact-time.md#what-was-measured) in QEMU. Include it in `kernel_us` of `bharat/rt_response.h`, from a measurement on the board. A separate count for
interrupts belongs to the work on [exact deadlines](#proposed-deadline-migration).

## How it is stored

`sched_usage_t` holds whole milliseconds and the rest in steps of the clock, both in 32 bits. A CPU with 32 bits
can therefore read the numbers of a thread that runs on another CPU, and nothing is lost when many short threads
are added up. The milliseconds start again at 0 after 49 days.

A Linux program can read its own time as `time_us` in `/proc/bharat/usage`. That file is for measurements only.

[Time budgets](realtime.md#time-budgets) and the [time for the system](realtime.md#time-for-the-system) use the same
steps of the clock.

## Time slices and deadlines

- Threads of the same priority take turns of 10 ticks of 1 to 4 ms, depending on the product.
- Sleeps and time limits that are given as a time [end at that time](../hardware-adaptive/KTIMER-001-deadline-engine.md#how-a-cpu-keeps-its-deadlines).
  Those that are given in ticks end at a tick. An idle CPU stops its tick, see [idle CPUs](idle-cpus.md).

## Not done

- Interrupts charged separately from the thread that they interrupt.

## Proposed deadline migration

Counter-based accounting is distinct from the tick-based wakeup and budget-enforcement path. The [deadline-engine proposal](../hardware-adaptive/KTIMER-001-deadline-engine.md) audits tick/ms/ns units, selects earliest deadlines and preserves current accounting. [Timing comparison](../timing/os-timer-comparison.md) defines measurements.
