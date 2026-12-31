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

### Work in every period

![A controller ends its work before the end of the first period and sleeps. In the second period it is late, and the supervisor is woken](../../../assets/architecture/scheduler/period-ends.svg)

A program that has a budget and work in every period calls `BH_PROCESS_OP_END_PERIOD`, operation 55, on its own
capability when the work is done. It then sleeps until the next period.

- **The end of the period is the deadline.** From the first call on, the kernel counts each period that ends without
  one. The next call then fails at once with `BH_ERR_TIMEOUT`, and the program can go on with the new period.
- **The launcher can read the counts** with the same operation on its capability to the program: missed deadlines, and
  periods in which the budget was used up. It can also name an endpoint, and is woken when a count grows.
- **The kernel does nothing else about it.** To end the program, start it again or go to a safe state is a decision of
  the supervisor.
- **A period begins at a tick**, so a program can wake up to one tick late, and later beside programs that keep the
  kernel busy, see [Measured response times](#measured-response-times).

### Whether all programs are in time

`bharat/rt_response.h` has a calculation for a supervisor, to use before it starts the programs of a CPU. It takes the
priority, budget, period and deadline of each program, and a time for the kernel, and returns the longest time until a
program has done its work, or that this is later than its deadline. **It proves nothing by itself**: the time for the
kernel has to be measured on the board, and waiting for other programs is not in it. The longest wait for a lock that
a thread on another CPU has is `lock_us`, and has to be measured as well.

At its start `rt-supervisor` runs a program that never stops above one with work in every period, twice on each
real-time CPU. It prints `RT_PROGRAMS: TIME_BUDGETS` if the second program got its time, the calculation refused a set
that is too large, and both a used-up budget and a missed deadline were reported.

## Locks with priority inheritance

![Without inheritance a thread of medium priority keeps the holder of a lock from running, and the urgent thread waits without a limit. With inheritance the holder runs first](../../../assets/architecture/scheduler/priority-inheritance.svg)

While a thread waits for a `bh_rt_mutex_t` of the SDK, the thread that has it runs with at least the same priority. The
reasons are in [ADR-058](../../../adr/ADR-058-priority-inheritance.md), and the code is in
`core/kernel/src/sched/sched_pi.c`.

- **Use it wherever threads of different priority share a lock.** `bh_mutex_t` stays as it is.
- **A free lock needs no system call.** Only the first use by a thread needs one, to ask for its own number.
- **The next one is the waiting thread of the highest priority**, or the longest wait among equals.
- **It works for several locks and for chains**, also if the threads are on different CPUs. A thread that would wait for
  itself in this way gets `BH_ERR_BUSY`.
- **The wait can have a time limit.** After that the holder has only the priority that it still needs.
- **If the holder ends without unlocking**, the others get `BH_ERR_BAD_STATE`, now and later. What the lock protects may
  be half changed.
- **Keep the work under a lock short.** That time still delays the urgent thread, and the budget of the program stays in
  force: when it is used up, the holder rests too.

The check of threads that runs at every start has the three threads of the picture. If the medium one kept the low one
from running, the urgent one would never get the lock, and the start would fail.

**Linux programs** get the same with `pthread_mutexattr_setprotocol(PTHREAD_PRIO_INHERIT)`, which uses the futex
operations 6, 7 and 8. If the holder ends, one of the waiting threads gets the lock, as on Linux. A thread gets its
priority with `sched_setscheduler()` or `pthread_setschedparam()`, from 1 to 13, if the launcher allows it, see
[Priorities of threads](../../personalities/linux/running-linux-programs.md#priorities-of-threads).

## Measured response times

![While the kernel works for an ordinary program, an urgent one that is woken has to wait. The recorder measures the time in the kernel, with interrupts off, and with a spinlock held](../../../assets/architecture/scheduler/response-time.svg)

```bash
python3 tools/bench/run_response_bench.py            # three profiles, four CPUs, three boots each
```

A program with priority 20 is woken 1,000 times by a program on another CPU, and then works in 500 periods of 10 ms with
a budget. This runs alone and then beside ordinary programs that compute, take memory, use it and give it back, one on
each CPU that the profile allows. A third pass records what the kernel keeps waiting.

**These are emulator measurements, no guaranteed worst case and no hardware performance.** QEMU translated the
instructions of an ARM64 machine with four CPUs on a host with four. The host may stop a CPU of the guest at any time.

Response of the urgent program in µs, median of three boots, and the largest of all three:

| Profile | What | Other programs | p50 | p95 | p99 | Largest |
|---|---|---|---:|---:|---:|---:|
| General purpose | Woken by another CPU | none | 149 | 286 | 359 | 573 |
| General purpose | Woken by another CPU | on CPUs 0, 1, 2, 3 | 691 | 1,836 | 2,384 | 3,126 |
| Mixed | Woken by another CPU | none | 178 | 360 | 459 | 1,123 |
| Mixed | Woken by another CPU | on CPUs 1, 2, 3 | 361 | 1,195 | 1,617 | 2,592 |
| Mixed | Start of a period | none | 160 | 358 | 721 | 3,162 |
| Mixed | Start of a period | on CPUs 1, 2, 3 | 2,970 | 5,405 | 6,860 | 8,329 |
| Real time | Woken by another CPU | none | 124 | 251 | 318 | 1,045 |
| Real time | Woken by another CPU | on CPUs 1, 2, 3 | 476 | 1,414 | 1,756 | 2,484 |
| Real time | Start of a period | none | 131 | 257 | 362 | 1,200 |
| Real time | Start of a period | on CPUs 1, 2, 3 | 3,579 | 6,308 | 7,450 | 8,868 |

What kept a thread waiting beside other programs, in µs, on all CPUs together:

| Profile | What | Times | p50 | p95 | p99 | Longest | Longest in |
|---|---|---:|---:|---:|---:|---:|---|
| General purpose | Interrupts off | 295,644 | 12.3 | 492 | 1,180 | 2,642 | a whole visit to the kernel |
| General purpose | Spinlock held | 117,557 | 1.4 | 41.0 | 147 | 1,242 | aspace_destroy |
| General purpose | In the kernel without a thread switch | 305,776 | 10.2 | 459 | 1,180 | 7,818 | a thread that had waited in the kernel |
| Mixed | Interrupts off | 745,568 | 11.3 | 393 | 1,180 | 3,050 | a whole visit to the kernel |
| Mixed | Spinlock held | 245,027 | 1.4 | 28.7 | 90.1 | 867 | aspace_activate_on_cpu |
| Mixed | In the kernel without a thread switch | 754,438 | 10.2 | 360 | 1,180 | 9,129 | a thread that had waited in the kernel |
| Real time | Interrupts off | 241,109 | 73.7 | 1,180 | 1,442 | 3,820 | a whole visit to the kernel |
| Real time | Spinlock held | 308,622 | 1.3 | 41.0 | 123 | 1,376 | aspace_destroy |
| Real time | In the kernel without a thread switch | 246,007 | 73.7 | 1,049 | 1,442 | 8,620 | a thread that had waited in the kernel |

What follows from them:

- **An urgent program waits for the kernel, not for ordinary programs.** Its response time beside them has the size of the
  time in the kernel. Of 3,000 periods beside them it finished one too late.
- **Periods start 3 to 3.6 ms late beside ordinary programs, in the median.** While interrupts are off for
  longer than a tick, ticks are lost, and a sleep counts ticks. In a trial of one boot each that counted the lost ticks
  the median was 1.2 and 1.5 ms. That change is not made yet.
- **The longest time in the kernel is many times the 99th percentile.** Do not use a percentile as `kernel_us` of
  `bharat/rt_response.h`. That needs the longest time on the real board, and a margin.
- **The general-purpose profile has no periods**, because its fair policy has no budgets.

The recorder is only in builds with `BHARAT_RESPONSE_BENCHMARK`. It leads calls of the kernel to its own functions with
the linker, so other builds do not change. The operations that start and stop it exist only there and are no interface
for programs.

## What does not work yet

- **A program without a budget is not limited.** If it never stops computing, it keeps its CPU, and every program
  of lower priority there gets nothing, whatever budget that one has.
- **`rt-supervisor` only checks the budgets.** Its other programs have none yet, and it has no reaction to a missed
  deadline, because that depends on the product.
- **A deadline before the end of the period is not watched.** `SCHED_POLICY_EDF`, `sched_admission_edf()` and `sched_admission_rms()` exist, but
  only kernel self-tests use them. They never give the time of an ended thread back.
- **Only `bh_rt_mutex_t` and `PTHREAD_PRIO_INHERIT` locks have priority inheritance.** Other locks, locks between two
  programs and requests to a service do not have it.
- **Priorities are kept on each CPU, not over all CPUs.** A thread can wait on one CPU while a less urgent one runs on
  another, until the scheduler moves one of them. Most system calls of a Linux program bring its thread to the home CPU.
- **A new priority of a thread that already waits for a lock** counts for the holder only from its next wait on.
- **The end of an asynchronous IPC request can raise a thread's priority**, and nothing lowers it again.
- **The kernel itself is not interrupted by another thread.** The longest system call delays every other thread of
  that CPU. Its length is measured in an emulator only, and not proven.
- **A CPU loses ticks while its interrupts are off for longer than one.** Sleeps, time limits and starts of periods then
  come later.
