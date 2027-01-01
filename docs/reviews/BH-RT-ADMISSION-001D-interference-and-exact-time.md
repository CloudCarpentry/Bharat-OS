# BH-RT-ADMISSION-001D: What delays a real-time program, and the plan for exact times

Part of issue #1326. It follows [part A to C](BH-RT-ADMISSION-001C-system-time-and-accounting.md), and does three things: it
says for each thing that can delay a real-time program whether the kernel limits it, it measures what was not measured, and it
puts the work that [ADR-060](../adr/ADR-060-hardware-adaptive-time-and-deadlines.md) proposes in an order. It builds no timer.

All numbers are from QEMU. Nothing here is a proven longest time, a time of a real processor or a claim of hard real-time.

## In short

- **Since step 4a of the plan, budgets end when they are used up** and no longer at the next tick. [What changed](#after-step-4a)
  is at the end of the measurements. **Since step 4b, a program that waits for its next period wakes at its start.**
  [What changed](#after-step-4b) follows there.
- **Correction: most of the "1.4 ms of the kernel in one piece" was the emulator.** With counted instructions QEMU runs the guest CPUs in turn,
  and a CPU that waits for the others waits for their turns. The kernel's own part was about 0.03 ms. But it grew with the
  size of a request, up to 10 ms for 16 MiB, and [that is gone](#large-changes-of-memory).
- The next four points are from before these steps.
- **Budgets hold on average, not in each period.** A program is stopped at a tick, so it runs up to one tick longer than it may.
  Counted without the noise of the emulator that is 0.49 ms in the median and 1.07 ms at most, with a tick of 1 ms.
- **That lateness is the largest part of the model that better timers remove.** With it, not even the MIX conveyor of part C can be
  shown to be in time by the calculation, although it was in every calm boot.
- **What the tick itself costs is small.** About 2,000 instructions, 0.2% of a CPU that runs 1,000 million of them in a second.
- **The longest work of the kernel in one piece comes next.** 0.7 to 1.0 ms, for a system call that gives memory back. Exact
  timers do not shorten it. (Most of that time was the emulator, see the correction above.)

## The model

![What a real-time program needs until its work is done: its own budget, more urgent programs, their overrun, interrupts, and the kernel in one piece. Budgets are enforced, the rest is measured or assumed](../assets/architecture/scheduler/what-delays-a-program.svg)

- **Enforced**: the kernel limits it, with a test that fails if it does not.
- **Measured**: known from boots in QEMU. A product measures it on its board and adds a margin.
- **Assumed**: true only if the product is built that way.
- **Not limited**: nothing keeps it below a number today.

| | What delays the program | State | How, or what is missing |
|---|---|---|---|
| 1 | Its own work | Enforced | Its budget. Whether the budget is enough is for the product to measure |
| 2 | More urgent programs with a budget on the same CPU | Enforced | Their budgets, on average over the periods |
| 3 | The same, inside one period | Measured | Each can run over until the timer interrupts and its system call ends. Before step 4a it was up to a tick more. The next period pays |
| 4 | System programs, and threads of the kernel | Enforced, on average | `BHARAT_SCHED_SYSTEM_BUDGET_US`, only if the product sets it. The timer interrupts at the end, and the kernel acts once it can |
| 5 | A more urgent program without a budget | Enforced | `BHARAT_SCHED_BUDGET_REQUIRED` refuses the priority. Without the option: not limited |
| 6 | Programs of lower priority, while the program wants to run | Enforced | They do not run, except for lines 9 to 11 |
| 7 | The tick | Measured | It is charged to the program. Its rate is fixed, but before step 3 of the plan each one looked at every sleeping thread of the CPU |
| 8 | Messages of other CPUs | Measured | Charged to the program. At most 64 commands of the scheduler in one go. How often they come is not limited |
| 9 | Kernel work of others in one piece | Measured | No other thread interrupts the kernel. Long work [pauses](../architecture/kernel/scheduler/realtime.md#long-work-in-the-kernel), but not everywhere |
| 10 | Waiting for the answer of another CPU, inside such work | Measured, as part of 9 | It depends on what that CPU does with its interrupts off |
| 11 | A lock of another thread of its own program | Enforced for the CPU time | Priority inheritance, and `BHARAT_SCHED_LOCK_BUDGET_US`. How long the lock is held is an assumption about the program |
| 12 | Interrupts of devices | Kept away from real-time CPUs since [ADR-063](../adr/ADR-063-device-interrupts-and-real-time-cpus.md) | Not limited where a CPU is shared. None reached these CPUs in the test |
| 13 | A request to a service | Not limited | It waits in the order of arrival, and the service works with its own priority. Do not ask services inside a control loop |
| 14 | A start of the period that comes late | Measured | Line 9. Before step 4b also up to a tick |
| 15 | Caches, memory and buses that CPUs share | Assumed | QEMU has none of it. A MIX product must measure with load on all CPUs of the board |
| 16 | Firmware, a hypervisor, and changes of the clock rate | Assumed | The kernel cannot see time that they take. It charges by the clock, so that counts as used by the program |

**The rule for a product.** Lines 1, 2 and 11 are numbers of the calculation in `bharat/rt_response.h`. Lines 3, 4, 7 to 10 and 14
together are its `kernel_us`. Lines 12, 13, 15 and 16 are not in it, so a product must keep them out, or measure them and add them.

## What was measured

`tools/bench/run_response_bench.py` now also records what interrupts take from programs with a real-time priority, and how long
a program runs on after its budget is used up. For the second one, a program that never stops has 3 of 10 ms for 200 periods. The
other parts of the load are [described](../architecture/kernel/scheduler/realtime.md#measured-response-times) already.

**Counted instructions.** QEMU lets one nanosecond pass for each instruction, and the four CPUs run in turn. So the host does not
matter, and the numbers say how much work something is. A wait for another CPU also contains the turns of the others. In
µs, which are thousands of instructions:

| Profile | What | Times | p50 | p95 | p99 | Longest |
|---|---|---:|---:|---:|---:|---:|
| Mixed | A tick | 17,303 | 1.9 | 4.6 | 5.1 | 152 |
| Mixed | A message of another CPU | 1,126 | 3.6 | 73.7 | 90.1 | 160 |
| Mixed | Both together in 10 ms | 1,738 | 22.5 | 53.2 | 180 | 256 |
| Mixed | Ran on after its budget was used up | 200 | 492 | 983 | 1,049 | 1,067 |
| Mixed | In the kernel in one piece | 692,595 | 2.8 | 98.3 | 328 | 735 |
| Real time | A tick | 25,192 | 1.9 | 4.6 | 16.4 | 416 |
| Real time | A message of another CPU | 1,123 | 3.6 | 229 | 229 | 429 |
| Real time | Both together in 10 ms | 2,550 | 24.6 | 106 | 426 | 741 |
| Real time | Ran on after its budget was used up | 200 | 492 | 983 | 1,031 | 1,031 |
| Real time | In the kernel in one piece | 341,537 | 1.5 | 229 | 426 | 997 |

**Emulated time.** The same with the clock of the emulator, three boots each on a busy shared computer:

| Profile | What | p50 | p95 | p99 | Longest |
|---|---|---:|---:|---:|---:|
| Mixed | A tick | 115 | 590 | 918 | 3,273 |
| Mixed | A message of another CPU | 131 | 721 | 983 | 1,903 |
| Mixed | Both together in 10 ms | 1,573 | 2,884 | 3,408 | 4,856 |
| Mixed | Ran on after its budget was used up | 721 | 1,573 | 1,966 | 2,631 |
| Real time | A tick | 73.7 | 492 | 852 | 3,083 |
| Real time | A message of another CPU | 115 | 655 | 1,049 | 1,803 |
| Real time | Both together in 10 ms | 1,049 | 2,359 | 2,884 | 5,004 |
| Real time | Ran on after its budget was used up | 655 | 1,442 | 1,835 | 2,627 |

What follows:

- **The overrun is spread evenly between nothing and one tick.** That is the picture of a limit that is only looked at in a tick.
  On boards with 500 ticks in a second, like the 32-bit ones, it is up to 2 ms. The handling of the tick adds little.
- **Most ticks do nothing useful for the program.** It pays for about ten of them in each period of 10 ms.
- **The clock of the emulator makes the tick look 40 to 60 times as long** as its instructions. So do not take the second table for
  a budget. It is here because it shows that both ways agree about the overrun, which depends on time and not on speed.
- **Beside other programs 1 of 1,500 periods was too late in the mixed profile and 3 of 1,500 in the real-time one**, in emulated
  time. None was with counted instructions.

General-purpose kernels have no budgets, and there only the first two lines exist. The files are kept outside the repository.

### The calculation for the MIX conveyor

The machine of [part C](../architecture/services/sensor-to-actuator.md#beside-other-programs-on-four-cpus) with its load has 8.8 of
every 10 ms on CPU 1. The deadline is the end of the period:

| Program | Longest time without the kernel | What is left for the kernel |
|---|---:|---:|
| Supervisor, 1.3 ms while the load runs | 1.3 ms | 8.7 ms |
| Load | 4.3 ms | 5.7 ms |
| Simulator | 5.8 ms | 4.2 ms |
| Actuator manager | 6.8 ms | 3.2 ms |
| Controller | 7.8 ms | 2.2 ms |
| Sensor hub | 8.8 ms | 1.2 ms |

The sensor hub has five more urgent programs. If each runs over by a tick in the same period, and that period starts a tick late,
these are 6 ms, and only 1.2 are left. So **the calculation refuses this set today**. The boots still pass, because the programs of the
machine use far less than their budgets, and the machine can miss several periods before the belt has to stop. With budgets that end
in time, the 6 ms shrink to the late handling of an interrupt for each, and what decides is the longest work of the kernel in one
piece. A product that needs proof has two ways today: give away less of the CPU, or use longer periods.

### After step 4a

The timer now interrupts when a budget is used up. The same test with counted instructions, one boot before and one after, in µs:

| Profile | What | Kernel | p50 | p95 | p99 | Longest |
|---|---|---|---:|---:|---:|---:|
| Mixed | Ran on after its budget was used up | before | 24.6 | 1,010 | 1,010 | 1,010 |
| Mixed | Ran on after its budget was used up | after | 16.4 | 164 | 168 | 168 |
| Real time | Ran on after its budget was used up | before | 524 | 983 | 983 | 1,002 |
| Real time | Ran on after its budget was used up | after | 45.1 | 117 | 117 | 117 |
| Mixed | The timer for a budget | after | 65.5 | 213 | 246 | 340 |
| Real time | The timer for a budget | after | 22.5 | 29.0 | 29.0 | 29.0 |

**In emulated time** the gain is smaller, because the emulator makes each piece of kernel work many times longer. Three boots before and
three after, on the same computer, in µs:

| Profile | What | Kernel | p50 | p95 | p99 | Longest |
|---|---|---|---:|---:|---:|---:|
| Mixed | Ran on after its budget was used up | before | 655 | 1,704 | 2,097 | 5,627 |
| Mixed | Ran on after its budget was used up | after | 393 | 1,311 | 1,704 | 2,372 |
| Real time | Ran on after its budget was used up | before | 721 | 1,704 | 1,966 | 2,485 |
| Real time | Ran on after its budget was used up | after | 492 | 1,311 | 1,835 | 2,741 |

The median start of a period beside other programs was 0.8 to 2.8 ms late in these boots before the change, and 0.9 to 3.0 ms after it.
In the real-time profile 4 of 1,500 periods were too late before and 2 after, in the mixed one none.

- **What is left is the kernel itself**: the way from the interrupt to the switch, or the system call that the program was in.
  Another boot of the same kernel had 216 µs as its longest time in the mixed profile, and 118 µs in the real-time one.
- **The start of a period is as late as before.** A program that waits for it sleeps until a tick. [Step 4b](#after-step-4b) changes that. In this
  benchmark the start depends on how the periods lie between the ticks, so the median of single boots differs a lot, before and after.
- **The timer interrupts up to twice more in each period of a program**, for its end and its start, and not at all if that is at a
  tick.

**The calculation for the MIX conveyor again**, with 0.22 ms for each more urgent program that runs over, and a start that is a tick
late:

| Program | Left for the kernel | Late start and overruns before | now | with exact sleeps, step 4b |
|---|---:|---:|---:|---:|
| Supervisor | 8.7 ms | 1.0 ms | 1.0 ms | 0 ms |
| Load | 5.7 ms | 2.0 ms | 1.2 ms | 0.2 ms |
| Simulator | 4.2 ms | 3.0 ms | 1.4 ms | 0.4 ms |
| Actuator manager | 3.2 ms | 4.0 ms | 1.7 ms | 0.7 ms |
| Controller | 2.2 ms | 5.0 ms | 1.9 ms | 0.9 ms |
| Sensor hub | 1.2 ms | 6.0 ms | 2.1 ms | 1.1 ms |

**The calculation still refuses the set**, now because of the sensor hub alone if nothing else is added. The longest work of the
kernel in one piece has to be added, and that was up to 1.4 ms here. Then the controller does not fit either, and step 4b
alone will not change that for these two. So the next step for a product is that kernel work, or a little less of the CPU for its programs.

### After step 4b

Sleeps and waits now end at their time. The benchmark also got a better line: how long after the start of its period a program runs
again. The old line, the start of a period, compares each start with the soonest one, so it depends on how the periods lie between the ticks.

With counted instructions, one boot before and one after, in µs:

| Profile | What | Kernel | p50 | p95 | p99 | Longest |
|---|---|---|---:|---:|---:|---:|
| Mixed | Ran again after the start of its period | before | 918 | 1,169 | 1,169 | 1,169 |
| Mixed | Ran again after the start of its period | after | 295 | 295 | 400 | 400 |
| Real time | Ran again after the start of its period | before | 786 | 1,049 | 1,049 | 1,111 |
| Real time | Ran again after the start of its period | after | 131 | 133 | 133 | 133 |

In emulated time, three boots before and three after on the same computer, in µs:

| Profile | What | Kernel | p50 | p95 | p99 | Longest |
|---|---|---|---:|---:|---:|---:|
| Mixed | Ran again after the start of its period | before | 1,180 | 2,884 | 4,719 | 7,148 |
| Mixed | Ran again after the start of its period | after | 721 | 1,966 | 2,359 | 2,832 |
| Real time | Ran again after the start of its period | before | 1,835 | 5,243 | 7,864 | 11,451 |
| Real time | Ran again after the start of its period | after | 918 | 2,097 | 2,621 | 3,661 |

No period was too late in any of these boots.

- **What is left is the kernel in one piece.** The timer interrupts on time, and the program runs once the kernel has finished what it
  does for another one.
- **The overrun of budgets stays as it was**, with up to 69 µs in the mixed profile and 163 µs in the real-time one, counted.
- **The benchmark found a fault in the count of ticks.** After work in the kernel that kept interrupts off for longer than a tick, one
  tick was counted twice. The count then ran ahead of the clock, and sleeps ended up to a tick early, also before this step.
  [Only the clock counts now](../architecture/kernel/scheduler/idle-cpus.md#lost-ticks).

**The calculation for the MIX conveyor** is now the last column of the [table above](#after-step-4a): only the overruns are left, 0.22 ms
for each more urgent program, which is more than this step measured. The late start is the time of the kernel in one piece, which has to
be added once. It was up to 1.4 ms in step 4a and 1.0 ms here:

| Program | Left for the kernel | Overruns | With 1.4 ms of the kernel | Fits |
|---|---:|---:|---:|---|
| Supervisor | 8.7 ms | 0 ms | 1.4 ms | Yes |
| Load | 5.7 ms | 0.2 ms | 1.6 ms | Yes |
| Simulator | 4.2 ms | 0.4 ms | 1.8 ms | Yes |
| Actuator manager | 3.2 ms | 0.7 ms | 2.1 ms | Yes |
| Controller | 2.2 ms | 0.9 ms | 2.3 ms | **No**, by 0.1 ms |
| Sensor hub | 1.2 ms | 1.1 ms | 2.5 ms | **No** |

**So the calculation refuses the set with this number.** The [next section](#large-changes-of-memory) shows that the number was wrong.

### Large changes of memory

**What the 1.4 ms were.** The long call is operation 18 of system call 6: a program gives private memory back. Measured in parts,
with ordinary programs on CPUs 1 to 3, over 90% of its time was one instruction sequence that takes the pages out of the TLBs of all CPUs. For
that the emulator stops each CPU, and with counted instructions it lets the others have their turns of up to 1 ms first. With an ordinary
program on CPU 1 alone the same call took 0.03 ms on average. So a time that contains a wait for other CPUs says little about a
real board with this method. `--load-cpus 1` now leaves most of these waits out. Some are left, because the program that wakes the
measured one computes on CPU 2.

**What was really missing.** The kernel took, changed and gave back memory in one piece, however much it was. Now it
[pauses](../architecture/kernel/scheduler/realtime.md#long-work-in-the-kernel). Counted instructions, one boot each, in µs, with one ordinary
program on CPU 1 that takes, uses and gives back memory all the time:

| Profile | What | Memory at a time | Before: p50 | p99 | Longest | After: p50 | p99 | Longest |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| Mixed | Woken by another CPU | 64 KiB | 17.9 | 22.0 | 272 | 14.0 | 17.9 | 267 |
| Mixed | Ran again after the start of its period | 64 KiB | 4.1 | 15.4 | 18.0 | 4.1 | 12.3 | 13.0 |
| Mixed | Woken by another CPU | 16 MiB | 12.9 | 3,118 | 3,189 | 12.4 | 42.6 | 264 |
| Mixed | Ran again after the start of its period | 16 MiB | 6.1 | 3,670 | 3,906 | 6.1 | 18.4 | 22.0 |
| Real time | Woken by another CPU | 64 KiB | 17.9 | 230 | 1,008 | 13.9 | 21.2 | 238 |
| Real time | Ran again after the start of its period | 64 KiB | 4.1 | 32.8 | 33.0 | 4.1 | 18.4 | 21.0 |
| Real time | Woken by another CPU | 16 MiB | 3,114 | 8,546 | 8,604 | 11.5 | 28.7 | 42.9 |
| Real time | Ran again after the start of its period | 16 MiB | 3,670 | 10,067 | 10,067 | 13.3 | 24.0 | 24.0 |

A program ran on after its budget was used up for at most 4 µs in all these boots. The 0.24 to 0.27 ms that are left for some
wake-ups are as long as the turns of the emulator. The recorder still sees single times of 1 to 2 ms in the kernel, which are whole turns of other CPUs.

**In emulated time** with the usual load of 64 KiB on CPUs 1 to 3 the change is small, because there the waits for other CPUs decide. The 99th percentile of
the start of a period went from 2.6 to 2.4 ms in the mixed profile and from 3.7 to 3.1 ms in the real-time one, three boots each.
In the real-time profile 22 of 12,000 periods were too late before the change and 25 of 12,000 after it, in twelve boots each.

**The calculation for the MIX conveyor once more.** The sensor hub has 1.2 ms left for the kernel. Five overruns of 4 µs and a start that is
33 µs late are 0.05 ms, so **with the instructions of the kernel alone the whole set fits**. That is no promise for a product. It leaves out how long a
real board waits for its other CPUs, its caches and its devices, and how fast it runs these instructions. These have to be
measured there, and 1.15 ms are left for them.

## The plan for ADR-060

ADR-060 was **accepted** on 2026-12-31, with the answers below. All steps are built, each as a pull request of its own.

### What the code did before step 1

Step 1 changed the rows about names, clocks, the x86_64 event and the ARM countdown. Step 2 changed the one about absolute times, and step 3 the one
about lists. As the "heap" of step 3 the kernel uses its balanced tree, which was there already and needs a bounded number of steps for
each change.

| Part | Found | Where |
|---|---|---|
| Names | Fields and parameters called `ms` or `millis` hold ticks: `wake_deadline_ms`, `sched_sleep(millis)`, `SCHED_DEFAULT_SLICE_MS`, and the periods of the EDF policy. With 500 ticks in a second they are twice as long | `core/kernel/src/sched` |
| Interface | Sleeps and the time limits of messages count ticks too, so the same program waits twice as long on a board with 500 ticks. That is part of the interface and stays, unless the owner decides otherwise | `SYSCALL_SCHED_SLEEP`, endpoints |
| x86_64 clock | If the processor does not say its rate and there is no interval timer to measure it, the kernel assumes 1 GHz. If the processor does not say its rate, it also takes the counter for invariant without asking | `hal_timer_init()` |
| x86_64 event | The count is rounded down, so the timer can come too early. Times below 1 µs are lost | `ns_to_apic_count()` |
| RISC-V clock | Without a rate from the device tree, `hal_timer_read_freq()` says 10 MHz, while the clock of the kernel stops with a panic. One value, two answers | `hal_timer.c` of both |
| ARM64 clock | If the firmware left the rate at 0, the kernel writes 62.5 MHz into a register that only the highest exception level may write | `hal_timer_read_freq()` |
| ARM countdown | It is a signed number of 32 bits, but the code allows up to 2^32 - 1. More than 2^31 - 1 is in the past. Today no sleep is that long, because an idle CPU wakes each second | `hal_timer_program_oneshot()` |
| Absolute times | No port offers them, although the comparators of ARM and RISC-V are absolute. The kernel turns a time into a distance and back | `hal_timer_program_deadline_ns()` |
| Lists | Each tick walks through all sleeping and all waiting threads of the CPU | `sched_account_tick()` |
| Second rule | A sleep in nanoseconds gets one or two ticks more, so that it never ends early | `sched_ticks_for_ns()` |

### The steps

| Step | What it does | It is done when |
|---|---|---|
| **1. BH-KRN-007A**, units and the clock | Correct names. One conversion for each direction, that rounds up and cannot overflow. The clock says where its rate comes from: from the hardware, measured, or guessed. With a guessed rate, requests for budgets fail | Host tests of the conversions at 100, 250, 500 and 1,000 ticks and at the clock rates of all boards. A boot with a hidden rate refuses budgets and still runs other programs. Same number of instructions for the calls of the kernel |
| **2. BH-KRN-007C**, one absolute time for each CPU | `hal_timer_set_deadline(steps)`: the comparator of ARM, `stimecmp` or the firmware on RISC-V, the TSC deadline on x86_64, and the countdown where there is nothing better. A time in the past interrupts at once | A test on each port sets times that are near, far, past and behind a wrap, and no interrupt is early. The tick runs on top of it, and all existing boots pass |
| **3. BH-KRN-007B**, one queue for each CPU | The next thing that a CPU has to do at a time. The entry is in the thread or the budget, so there is no memory to run out of. An ordered list for small kernels, a heap for others. Only the CPU itself changes its queue, others send a message | Host tests with random orders against a simple model, moves between CPUs, a stopped CPU. No list is walked in a tick any more. Size on RISC-V 32 before and after |
| **4a. BH-KRN-007F**, budgets | The end of a budget, of the time for the system and of the time for locks, and the start of a period use the queue | The overrun in the test above falls from a tick to the length of an interrupt. The MIX calculation is done again. [Done](#after-step-4a). A CPU has at most 7 budgets, so it remembers their first time and needs no queue for them |
| **4b. BH-KRN-007F**, sleeps and time limits | Sleeps, waits, messages, futexes and turns. The meaning of the interface stays | Nothing ends early, on all ports. Fewer interrupts on a CPU that computes alone. [Done](#after-step-4b) for what is given as a time. Messages and native sleeps count ticks, because the interface does. Turns count ticks too, so a CPU that computes alone still has its tick |

Why the clock comes before the queue: a queue of exact times on a clock with a guessed rate is exactly wrong. Why the comparator comes
before the queue: it can be tested alone, under the tick that exists. Budgets come before sleeps, because that is where the measured
gain is.

**What stays**: what is charged, budgets in microseconds, all numbers of system calls, the policy of each profile, and
the tick as a fallback. A tick also remains for housekeeping. Whether a CPU with one program can stop it is a later question.

**What can go wrong**, and the test for it:

| Risk | Test |
|---|---|
| A time is lost between reading the queue and setting the timer | Look again after setting it. A host test puts an interrupt at each step |
| Many times end at once and keep interrupts off for long | A bound for each interrupt, the rest at the next one. Recorder of the response benchmark |
| A thread moves with a time in the old queue | Its owner removes it before the move. Stress test with four CPUs, and with a CPU that stops |
| Small kernels grow | Size of the RISC-V 32 and ARM32 images in each pull request |
| A general-purpose kernel gets slower | Counted instructions of switches, wake-ups and system calls, before and after |

### Beside the timers

These come from the model and need no exact timer. Each is a change of its own:

1. **The longest work of the kernel in one piece.** [Done](#large-changes-of-memory) for changes of memory. A copy of a program (`fork()`) is
   still made in one piece, and so is taking back a right that a program on another CPU has.
2. **Interrupts of devices.** Send them only to CPUs that take no real-time programs, unless a product says otherwise, and count
   their time. The [accounting](../architecture/kernel/scheduler/time-accounting.md#who-pays-for-work-that-is-done-for-somebody) has no
   place for it yet.
3. **Requests to services** with the time and priority of the caller. Decided, and not built yet:
   [ADR-062](../adr/ADR-062-requests-with-the-callers-time.md).
4. **Times on a real board.** The same benchmark, with a pin and an oscilloscope beside it. Without that no number here becomes a
   promise.

### What the owner decided

On 2026-12-31: all as proposed.

| Question | Proposal |
|---|---|
| Accept ADR-060, so that step 1 can start? | Yes, with the order above |
| Does a sleep of 1 stay one tick, also where a tick is 2 ms? | Yes. Programs that want a time use the calls with nanoseconds |
| Refuse budgets if the rate of the clock is only guessed? | Yes. All other programs run as before |

## How issue #1326 stands

| What it asks for | State |
|---|---|
| Admitted budgets, affinity and isolation, and overload for RT, GP and MIX | Built and tested in QEMU. GP has no budgets by design |
| The owner approves the policy | Done, on 2026-12-31 |
| No interference from GP | Shown for CPU time. Not for lines 12, 13, 15 and 16 of the model |
| No escape from a budget | Shown on average over the periods. Inside one period only work of the kernel in one piece makes it longer, 0.22 ms at most in QEMU with the waits for other CPUs, and 4 µs without them |
| Semantics of priority inheritance, messages about missed deadlines | Done |
| Four CPUs in QEMU, p95 and p99 | Done |
| A proven longest time | Not claimed |

The issue stays open. Whether the open points belong to it or to BH-KRN-007 is for the owner to say.
