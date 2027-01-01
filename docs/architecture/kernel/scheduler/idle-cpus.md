---
title: What an Idle CPU Does
status: Implemented
owner: Kernel Working Group
last_updated: 2026-12-27
tags:
  - docs
  - architecture
  - kernel
see_also:
  - ../smp-performance-baseline.md
  - ../cpu-failure-handling.md
---
# What an Idle CPU Does

A CPU without a thread to run stops its timer tick. It sets the timer to the next deadline and sleeps, so that it uses almost no power. This is implemented in `core/kernel/src/sched/sched_idle.c` for all five architectures, with an MMU, MMU-Lite and an MPU.

This has run in QEMU only. How much battery it saves on a device has not been measured.

## Stopping and restarting

1. The CPU stays idle for one whole tick. A CPU that only waits a moment for a message keeps its tick, because programming the timer twice would cost more than it saves.
2. `sched_tick_prepare_idle()` looks for work that only a tick would find. If there is some, the tick goes on.
3. Otherwise the timer is set to the first deadline of a thread that sleeps or waits on this CPU, which is the [first entry of its queue](../hardware-adaptive/KTIMER-001-deadline-engine.md#how-a-cpu-keeps-its-deadlines). CPU 0 also looks at the deadlines of asynchronous requests, which it serves for all CPUs. The longest sleep is one second.
4. The CPU halts until the timer, a device or another CPU interrupts it. An interrupt that arrives between the check and the halt ends the halt as well (`hal_cpu_wait_for_interrupt()`).
5. When a thread runs, `sched_switch_to()` starts the tick again.

An interrupt that brings no thread to run does not touch the timer.

## The address space of the last program

A program that waits for an answer from another CPU goes on soon. The idle thread therefore stays in its address space, and nothing has to be loaded if the same program is next. The CPU leaves the space

- at its next tick, and so always before it stops the tick (`sched_idle_leave_space()`),
- when a thread leaves the CPU, because it moves or has ended,
- when another thread runs that has a different one.

Meanwhile the CPU counts as active in the space. Changes to mappings reach it as if the program still ran, and the space cannot be destroyed. An idle CPU is only in the space of a program that has a thread there, so it never delays the end of one. This applies to an MMU and MMU-Lite. The regions of an MPU are closed at once (`mm_idle_may_stay_in()`).

## Counting ticks

Deadlines are [times of the clock](../hardware-adaptive/KTIMER-001-deadline-engine.md#how-a-cpu-keeps-its-deadlines), so a sleep also ends between two ticks. Who counts in ticks still gets the time of a tick. At the start of each interrupt, `sched_note_irq_origin()` adds the ticks that passed during the sleep, from the counter of the monotonic clock. Handlers can therefore use `sched_get_ticks()` as before.

`hal_timer_monotonic_ticks()` is for times that several CPUs compare. It comes from the clock and no longer counts interrupts of CPU 0, which may be asleep. It counts milliseconds, to about one in a thousand.

### Lost ticks

![Three ticks pass while interrupts are off, and the timer interrupts once. The kernel now adds all three, so that a sleep ends on time](../../../assets/architecture/scheduler/lost-ticks.svg)

A CPU that is busy can lose ticks too. While interrupts are off, the timer interrupts only once, however many ticks pass. `sched_tick_count()` therefore adds all ticks that passed according to the clock:

- **Sleeps, time limits and starts of periods are not late by the lost ticks.**
- **No tick counts twice.** After such work the kernel may count a tick before its interrupt comes. That interrupt then adds none, because only the clock says how many ticks passed. Until 2027-01 it added one more, and sleeps could end up to a tick early.
- **A deadline that starts before they are counted is not early.** `sched_get_ticks()` includes them. Use it for deadlines, not `total_ticks`.
- **A CPU never adds more than two seconds at once.** If the whole machine stood still, all CPUs go on, and none of them calls another one silent for that time (after five seconds, see [CPU failure handling](../cpu-failure-handling.md#2-silence)). Deadlines are later then by the rest.
- **A late tick does not move the next ones.** `hal_timer_isr()` sets the timer anew for each tick, on all ports. It counts from the time at which the last one was due, not from the time at which it was served. The tick after a long sleep keeps to the same schedule ([how the timer is set](../hardware-adaptive/KTIMER-001-deadline-engine.md#how-the-timer-is-set)).
- **Time slices still count interrupts of the timer.** A thread that shares its CPU gets a longer turn if ticks are lost in it. The CPU time of programs and the budgets come from the clock.

## Rules for kernel code

- Whatever must happen at a certain time needs a deadline that `sched_idle_until()` sees. Work that is left for "the next tick" has to be added to its checks, or an idle CPU does it up to a second late.
- Do not wait for a tick of another CPU. Send a message through the multikernel fabric, which interrupts it.
- Work for the whole system must not depend on the tick of CPU 0. Sharing threads between CPUs is an example: each CPU gives away what waits on it, and a CPU on which a thread waits never stops its tick.
- The handler of a device interrupt must not take the lock of an endpoint or a run queue, because the interrupted code may hold it. Leave the work with `sched_irq_work_add()`. An idle CPU does it before it sleeps again.
- An idle CPU has to serve its queues more often than every five seconds, or the others call it silent. The limit of one second takes care of that.

## Rules for services

- **Do not ask again and again whether something has happened.** A program that looks ten times per second wakes its CPU each time, and the CPU of whom it asks. Wait for a message without a time limit instead.
- **To learn that a program has ended**, its launcher uses `BH_PROCESS_OP_NOTIFY_EXIT` with the endpoint from which it receives anyway. When the last thread is gone, one receive returns `BHARAT_IPC_STATUS_NOTIFIED` without a message. Then ask each program with `BH_PROCESS_OP_QUERY_EXIT`. The notification is a flag in the endpoint. It needs no memory and is not lost if nobody waits at that moment. Several of them count as one.
- **To learn that a device has something**, its driver uses `BH_DEVICE_OP_NOTIFY_INTERRUPT` on the capability of the registers, with the same kind of endpoint. Ask again before reading the device, so that nothing is missed. See [ADR-049](../../../adr/ADR-049-device-interrupts-wake-programs.md).
- **To wait for two endpoints**, use a thread for each. The process manager answers questions about the system in a second thread (`system_info_service.c`), and a lock protects what both use.
- **Measure an idle system after a change to a service** with `python3 tools/bench/run_linux_compare.py --idle-of <build directory>`. On x86_64 with four CPUs it takes 0.4 percent of a host CPU, and took 2.0 while the process manager asked ten times per second.

## Not done

- A desktop with nothing moving takes 2.0 percent of a host CPU on x86_64, and took 21.4 before devices, windows and services waited without asking. The rest is its clock and system values, which change once per second, and the display broker, which looks four times per second whether a program has ended.
- A CPU that runs one thread alone keeps its tick.
- Nothing selects deeper sleep states or lower clock rates. The CPU only halts.
- Timers of idle CPUs are not combined into one wake-up.
