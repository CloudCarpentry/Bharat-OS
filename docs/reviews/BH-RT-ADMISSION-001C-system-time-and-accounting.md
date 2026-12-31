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
| 3 | A system call runs on the home CPU. If that takes no real-time programs, the program needs no budget there, so its calls have no limit | **B, done**. It now needs one there |
| 4 | Messages from other CPUs and interrupts are charged to the program that they interrupt. Nobody counts them | **B, written down** in [Time Accounting](../architecture/kernel/scheduler/time-accounting.md#who-pays-for-work-that-is-done-for-somebody). Measured in D |
| 5 | A service that works for a program uses its own time and its own priority | B looks at it, C decides for the chosen products |
| 6 | A holder of a lock is raised also on a CPU where its program has no budget. There it had no limit. It now has the time that the product keeps for locks | B, done |
| 7 | A holder whose budget is used up rests with the lock. Whoever waits for it waited until the next period. The holder now goes on in the time for locks | B, done |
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
| `arm64_rtos_mmu_lite_budget_headless`, new | 1 | 1 of 10 ms, since part B half of it for locks |
| `arm32_rtos_mpu_smp_budget_headless` | 2 | 1 of 10 ms on both, since part B on CPU 1 for locks |
| `riscv32_rtos_mpu_smp_budget_headless` | 4 | 1 of 10 ms on CPUs 1 to 3, since part B half of it for locks |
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
- Only the first product of part C keeps time, besides the test targets.

## Next parts

Each is a change of its own, and starts when the one before is merged.

**B. Home and remote work, and locks.** Two changes, both done.

1. *System calls and messages*, done. A real-time program needs a budget on its home CPU, whatever else that CPU takes. In a host
   test a program with 1 of 10 ms at home makes one system call of 8 ms after the other from another CPU. A background program at
   home gets 379 of 400 ms, and 155 of 400 ms if the kernel does not limit the calls. No interface changes. Interrupts and messages
   from other CPUs are still charged to the program that they interrupt, and only described.
2. *Locks.* Only threads of one program share such locks, and on one CPU they share the budget. So the gap is a holder on another
   CPU than the waiting thread. In a host test, one without a budget there kept 99 of 100 ms from a program with a budget of 8 of
   10 ms. The owner chose on 2026-12-31: each product reserves a small amount of time for such holders on each CPU, so that they
   always finish and take no budget from others. [ADR-057](../adr/ADR-057-time-budgets.md#time-that-a-product-keeps-for-locks) has
   the rules. In the host test the same holder now gets 2 of 10 ms, as configured, and the other program its 8 ms. With real
   programs, a launcher places all threads of a program together, so on a CPU for real-time work a holder normally has a budget.
   There the second case counts: the budget is used up. `RT_PROGRAMS: LOCK_TIME` shows that one with one, two and four CPUs, and fails if
   the kernel gives such holders no time, or time without a limit.

   *What it costs.* Kernels without `BHARAT_SCHED_BUDGET_REQUIRED` are the same as before, byte for byte in their code. With it, the
   code grows by 3,000 bytes on RISC-V 32, also if a product keeps no time for locks, and no static memory is added. Before is
   `f4e78e49`, after keeps 1 of 10 ms, both with required budgets. ARM64 with four CPUs, four boots each in turn, median of the
   boots in µs. An emulator on a shared computer: no guaranteed worst case and no hardware performance.

   | | p50 | p95 | p99 | Largest |
   |---|---:|---:|---:|---:|
   | RT, wake-up under load | 532 → 510 | 1744 → 1615 | 5112 → 4761 | 8102 → 9316 |
   | RT, start of a period under load | 1100 → 1152 | 2546 → 2648 | 3659 → 3687 | 5571 → 5883 |
   | MIX, wake-up under load | 456 → 416 | 1585 → 1475 | 4720 → 4091 | 8954 → 8485 |
   | MIX, start of a period under load | 1011 → 868 | 2369 → 1990 | 3232 → 2672 | 5119 → 6383 |

   The boots of one side differ more than the two sides do, so this shows no difference and proves none.

**C. One RT and one MIX product with required budgets.** Each service gets a class: trusted system, real-time with a budget,
or background. Then start, requests, failure, restart and overload are tested. The default of the build does not change. Whether a
request to a service should use the time of the caller needs a decision record of its own. Two changes:

1. *RT*, done: the simulated conveyor, `arm64_rtos_mmu_lite_conveyor_headless`.
   [From Sensor to Actuator](../architecture/services/sensor-to-actuator.md#time-budgets) has the classes, the budgets and the test.
   Ten boots each before (`1c17228a`) and after, in turn, in QEMU. Time in ms until the drive was off:

   | Failure | p50 | Largest |
   |---|---:|---:|
   | The sensor stops | 52 → 54 | 59 → 58 |
   | The sensor says nonsense | 52 → 48 | 54 → 54 |
   | The sensor hub ends | 47 → 46 | 54 → 50 |
   | The controller ends | 101 → 101 | 111 → 111 |
   | The actuator manager ends | 100 → 100 | 106 → 105 |
   | The controller ends under overload | new: 108 | new: 113 |

   Required budgets cost this kernel 2,208 bytes of code and no static memory. The supervisor grows by 4,616 bytes, mostly for the
   test. Twelve more boots on an overloaded computer passed too.

   *Found on the way.* Ending a program waits until its threads have run once more. If a real-time program could take the whole CPU,
   its supervisor would wait there without an end. The kept time and the limits of the budgets prevent it. A kernel changed to
   ignore the budget of the load got stuck there, and so failed the test.
2. *MIX*, done: the same machine on one of four CPUs, beside services and background work, `arm64_edge_smp_conveyor_headless`.
   [Beside other programs](../architecture/services/sensor-to-actuator.md#beside-other-programs-on-four-cpus) has the classes, the
   test and what it does not limit. The supervisor of the machine is an ordinary program with a budget, and its programs share
   that budget.

   *Measured* in QEMU, with five boots one after the other. The longest answer of the name service and the process manager
   together was 5 ms without and 7 ms with four programs that never pause. The drive went off after 36 to 56 ms when the sensor or
   its hub failed, after 91 to 102 ms when the controller or the actuator manager ended, and after 97 to 113 ms when the
   controller ended under overload. Twenty more boots, four at a time on a computer with four CPUs, passed too, with answers after
   up to 186 ms. In eleven of them the emulator was held up, and the test repeated its two seconds.

   The kernel does not change. `init` grows by 12 bytes in other images and by 5,612 in this one, and the supervisor of the RT
   conveyor by 452 bytes. The new supervisor has 19,760 bytes. Three versions broken on purpose fail the test: a machine that leaves
   one program behind, a kernel that gives real-time priority without a budget, and one that never takes budgets back.

   *Found on the way.* The sensor hub read the clock before the sensor. A sample taken in between looked as if it came from the
   future and was refused, which cost one sample. It reads the clock again now.

**D. Exact times.** [Measured and planned](BH-RT-ADMISSION-001D-interference-and-exact-time.md), nothing is built. What the tick costs today, measured, and the order for the work that
[ADR-060](../adr/ADR-060-hardware-adaptive-time-and-deadlines.md) proposes: BH-KRN-007A (units and sources of the clock), 007C
(absolute timers of the hardware) and 007B (one queue of deadlines for each CPU), then 007F (sleeps, budgets and their periods use
it). For budgets, and for the time that is kept here, 007F replaces the tick as the moment when a budget is empty or full
again. What is charged, and the interface in microseconds, stay.
