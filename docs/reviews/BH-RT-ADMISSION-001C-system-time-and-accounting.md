# BH-RT-ADMISSION-001C: Who can use the time of a CPU

The audit of work package 1, the first change that follows from it, and the plan for the others. Part of issue #1326.
Compared with `developer` at `fc64ff0a`. The decisions are in [ADR-057](../adr/ADR-057-time-budgets.md), and what a product
can rely on is in [Real-Time Support](../architecture/kernel/scheduler/realtime.md).

All of this is from reading the code, host tests and QEMU. There is no measurement on hardware, no proven longest time,
and no claim of hard real-time.

## What happens today

CPUs that take real-time programs, from `core/kernel/src/sched/cpu_partition.c`:

| Profile | One CPU | Two CPUs | Four CPUs |
|---|---|---|---|
| RT | CPU 0, together with the system | CPU 0 with the system, and CPU 1 | CPUs 1 to 3. CPU 0 is for the system |
| MIX | CPU 0, with everything else | CPU 0 with the system. CPU 1 is for ordinary programs | CPUs 1 and 2. CPU 0 is for the system, CPU 3 for ordinary programs |
| GP | No budgets. The fair policy shares every CPU | the same | the same |

- **On one CPU, and on CPU 0 of two**, real-time programs and the system share a CPU. There the missing limits below count most.
- **With four CPUs** a real-time program has its CPU for itself, except for system programs that have their home there,
  messages from other CPUs, and interrupts.
- **Native and Linux programs** have the same rules in the scheduler. They differ in two points: a copy of a Linux program has no
  budget and starts in the background, and Linux has its own calls for priorities (1 to 13) and locks.

## Gaps

| | Gap | Part |
|---|---|---|
| 1 | The first program could give away 100% of a CPU. Work that the kernel does in [pauses](../architecture/kernel/scheduler/realtime.md#long-work-in-the-kernel), like ending a program, then never went on | **A, this change** |
| 2 | A program with a system priority had no limit, and could keep every budget on its CPU from being used | **A, this change** |
| 3 | A system call runs on the home CPU. If that takes no real-time programs, the program needs no budget there, so its calls have no limit | B |
| 4 | Messages from other CPUs and interrupts are charged to the program that they interrupt. Nobody counts them | B, measured in D |
| 5 | A service that works for a program uses its own time and its own priority | B looks at it, C decides for the chosen products |
| 6 | A holder of a lock is raised also on a CPU where its program has no budget. There it has no limit | B |
| 7 | A holder whose budget is used up rests with the lock. Whoever waits for it waits until the next period | B |
| 8 | `rt-supervisor` and the services of the RT and MIX products give no budgets to their own programs, apart from the checks | C |
| 9 | Budgets end at a tick of 1 to 4 ms, and a wake-up comes at a tick | D |
| 10 | A longest time with interrupts off, in the kernel or under a lock is measured in an emulator only | D |

What already works and stays: shares are passed on in a hierarchy, a request for too much fails without a change, the time comes
back when a program is reaped, and each CPU decides alone about its time. So requests from several CPUs at once come one
after the other to the CPU that owns the time.

## Part A: time for the system

A product keeps time for the system on each CPU. It cannot be given to a program, and it limits what the system can take from
programs with a budget. See [Time for the system](../architecture/kernel/scheduler/realtime.md#time-for-the-system).

### What was checked

`quality/tests/host/sched/test_sched_system_time.c`, with 2 ms kept on CPU 0, nothing on CPU 1 and 1 ms on CPU 2:

- a request for the whole CPU, for one step too much, and for exactly the rest,
- a launcher that passes on a part, and cannot get more than it has,
- the time comes back when programs end, many times in a row, and none is lost or given twice,
- a system program that never stops and a real-time program with a budget each get their part,
- the same for a system program in system calls, for kernel threads, and for a CPU that keeps nothing.

Each rule was then broken in the code on purpose, and the test failed every time.

In QEMU, `RT_PROGRAMS: SYSTEM_TIME` shows the same with real programs. With one CPU and on CPU 0 of two, `rt-supervisor` and a
program that never stops compute on the same CPU. With the limit taken out of the kernel, that check fails. The program gets 2 ms less than all of the rest: a first version gave
it everything, and failed when the supervisor ran a tick too long in too many periods. That lateness is gap 9. With four CPUs it
only checks what can be given away, because the supervisor has CPU 0 for itself. The MIX target has no such check: it shows
that the checks of `init` still pass with time kept.

| Target | CPUs | Kept |
|---|---:|---|
| `arm64_rtos_mmu_lite_budget_headless`, new | 1 | 1 of 10 ms |
| `arm32_rtos_mpu_smp_budget_headless` | 2 | 1 of 10 ms on both |
| `riscv32_rtos_mpu_smp_budget_headless` | 4 | 1 of 10 ms on CPUs 1 to 3 |
| `riscv32_mmu_lite_smp_budget_headless`, MIX | 4 | 1 of 10 ms on CPUs 1 to 3 |

The other four targets with required budgets keep nothing, so both ways are built.

### What it costs

Before is `fc64ff0a`. After is the same with this change, and with 1 of 10 ms kept on CPUs 1 to 3. Mixed and real-time profile on
ARM64 with four CPUs, boots in turn. Emulator measurements, no guaranteed worst case and no hardware performance.

Response of the urgent program in µs, median of four boots, and the largest of all four:

| Profile | What | Other programs | p50 | p95 | p99 | Largest |
|---|---|---|---:|---:|---:|---:|
| Real time | Woken by another CPU | none | 207 → 213 | 346 → 346 | 423 → 407 | 2,750 → 3,157 |
| Real time | Woken by another CPU | on CPUs 1, 2, 3 | 538 → 529 | 1,595 → 1,613 | 2,021 → 2,113 | 3,217 → 3,154 |
| Real time | Start of a period | none | 186 → 162 | 286 → 289 | 357 → 484 | 2,034 → 2,231 |
| Real time | Start of a period | on CPUs 1, 2, 3 | 1,644 → 1,210 | 3,506 → 2,898 | 5,571 → 4,485 | 8,085 → 7,762 |
| Mixed | Woken by another CPU | none | 211 → 219 | 356 → 369 | 433 → 446 | 2,341 → 4,239 |
| Mixed | Woken by another CPU | on CPUs 1, 2, 3 | 405 → 434 | 1,386 → 1,422 | 1,831 → 1,826 | 6,005 → 2,681 |
| Mixed | Start of a period | none | 257 → 219 | 482 → 359 | 573 → 468 | 1,253 → 1,281 |
| Mixed | Start of a period | on CPUs 1, 2, 3 | 899 → 948 | 2,249 → 2,194 | 2,956 → 2,781 | 5,805 → 6,661 |

The medians differ less than boots of the same kernel do, so this shows neither a gain nor a loss. No period
of the 8,000 before and 8,000 after was finished too late. All times are higher than those in
[Real-Time Support](../architecture/kernel/scheduler/realtime.md#measured-response-times), which come from another day. Compare
only what was measured in turn.

Counted instructions instead of time, which hardly differ between boots:

| What | Result |
|---|---|
| General purpose, x86_64, native and Linux programs: system calls, messages, thread switches, start of programs | the same number for every operation |
| Real time, ARM64 and RISC-V 32 with one CPU, 1 of 10 ms kept: switches, wake-ups, rights, memory | all within 0.1 µs at one instruction for each ns |

The second row has no program with a budget, so there the time for the system is not charged. The table above has one.

Size of the kernel in bytes:

| | Nothing kept, the default | 1 of 10 ms kept |
|---|---:|---:|
| Code, ARM64 RT | about +8, the section stays as large | within the alignment of the section |
| Code, RISC-V 32 RT | about +8, the section stays as large | +1,400 |
| Static data | 0 | 0, it fits into the padding of the budgets of a CPU |
| Deepest stack frame that grew, ARM64 | not measured | `reserve_here()` 112 → 144, `sched_budget_before_work()` 96 → 112 |
| Deepest stack frame that grew, RISC-V 32 | not measured | 64 → 80 for both |

GP kernels have no budgets, and so none of this code. A build that keeps nothing has none of it either.

The JSON files, logs, commits, targets and the environment of these runs are kept outside the repository, with the pull request.

### What it does not do

- It does not limit interrupts and messages from other CPUs, and does not charge them to the system. That is gap 4.
- It does not help against a real-time program without a budget. That needs `BHARAT_SCHED_BUDGET_REQUIRED`.
- It is one limit for all system programs of a CPU. One of them can still take the part of another one.
- No product keeps time yet, only the test targets. That is part C.

## Next parts

Each is a change of its own, and starts when the one before is merged.

**B. Home and remote work, and locks.** Two changes.

1. *System calls and messages.* Today every place that uses time charges the thread that runs. What is missing is a limit on a
   home CPU without a budget, and a count of the time that messages and interrupts take from a program. The first idea is to
   ask for a budget on such a home CPU too, which needs no new interface. It is to be compared with a limit that all such
   system calls share, like the one for the system.
2. *Locks.* Three ways are to be compared for a holder without a budget or with a used-up one: it uses the budget of the thread
   that waits, it gets a small fixed amount, or it goes on until it frees the lock and pays later. The first is the most exact and
   needs the most code, and it has to cross CPUs. **The choice goes to the owner before anything is built.**

**C. One RT and one MIX product with required budgets.** Each service gets a class: trusted system, real-time with a budget,
or background. Then start, requests, failure, restart and overload are tested. The default of the build does not change. Whether a
request to a service should use the time of the caller needs a decision record of its own.

**D. Exact times.** What the tick costs today, measured, and the order for the work that
[ADR-060](../adr/ADR-060-hardware-adaptive-time-and-deadlines.md) proposes: BH-KRN-007A (units and sources of the clock), 007C
(absolute timers of the hardware) and 007B (one queue of deadlines for each CPU), then 007F (sleeps, budgets and their periods use
it). For budgets, and for the time that is kept here, 007F replaces the tick as the moment when a budget is empty or full
again. What is charged, and the interface in microseconds, stay.
