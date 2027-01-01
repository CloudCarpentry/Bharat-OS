---
title: Real-Time Support
status: Accepted
owner: Documentation Working Group
last_updated: 2026-12-31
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
- **The timer interrupts when the budget is used up**, also between two ticks, and when a period starts. A program can
  still run for a little too long: until the interrupt is served, or to the end of its system call. The next period then has less for
  it. [How long](../../../reviews/BH-RT-ADMISSION-001D-interference-and-exact-time.md#after-step-4a), and what else delays a
  program, is in the review of part D.

What to take care of in a product:

- **Give every real-time program a budget on each CPU that it may use**, and choose these CPUs with
  `BH_PROCESS_OP_PLACE`. A program has no limit on a CPU where it has no budget.
- **Launching is a right of its own.** A program that may start others can start one without a budget, and so can a
  Linux program that copies itself. Do not give a real-time program that right without need.
- **System calls run on the home CPU of the program** and count there. If it computes on another CPU, it may need a
  budget on both.
- **A launcher gives at most the priority that it may have itself.** Lower a program with the right to start others, and
  it cannot start more urgent ones.
- **A service that works for a program uses its own time**, except with [the option for that](#the-caller-pays).
- Budgets exist in kernels with the execution profile RT or MIX. Others answer `BH_ERR_NOT_SUPPORTED`.

### A budget as a condition

The build option `BHARAT_SCHED_BUDGET_REQUIRED` closes the gap that a program without a budget is not limited. It is off
by default. The first product with it is the simulated [conveyor](../../services/sensor-to-actuator.md#time-budgets). The reasons are in [ADR-057](../../../adr/ADR-057-time-budgets.md#a-budget-as-a-condition).
Set it with `cmake_defs` in the YAML file of a target. With the option:

- **A thread of a program gets a real-time priority, 8 to 23, only where the program has a budget.** It needs one on its
  home CPU, where its system calls run, and on each other CPU where the thread may run and which takes real-time programs. So launchers give the
  budget first, then choose the CPUs and the priority with `BH_PROCESS_OP_PLACE`, and then start the program.
- **Otherwise the request fails** with `BH_ERR_ACCESS_DENIED` and changes nothing. That counts for the start of a program,
  its placement, new threads, and changes of the priority or the CPUs. In a Linux program `sched_setscheduler()` fails
  with `EPERM`.
- **A program that copies itself** starts its copy with priority 7, in the background, because a copy has no budget.
- **Services that `init` starts through the process manager** do background work, unless they get a budget. They have
  priority 10 without the option.
- **Boot modules start with priority 7**, unless the product names them in `BHARAT_SCHED_SYSTEM_MODULES`, a list like
  `services/namesvc;services/process_manager`. Their launcher raises the others once they have a budget.
- **Priorities from 24 on need no budget.**
- **A thread that has a lock gets the priority of one that waits only within a limit**: the budget of its program, and
  after that the [time for locks](#time-for-locks).

**The home needs a budget even if that CPU takes no real-time programs**, like CPU 0 in the profile RT with four CPUs. The
system calls run there with the priority of the program, and without a limit they could keep services in the background from
running. A program whose home is the CPU where it computes needs only one budget. A launcher chooses the home at the start.
At most 7 programs have a budget on a CPU, so do not give many real-time programs their home on the same one.

The [targets with `_smp_budget`](../../../testing/run-matrix.md) in their name boot with the option on all five
architectures.

### Time for the system

![Without a limit, a busy system program takes the time of the controller. With 2 ms of every 10 kept for the system, it runs first for 2 ms, then the controller gets its 6 ms, and the system program gets what is left](../../../assets/architecture/scheduler/system-time.svg)

System programs have the highest priorities and no budget. So a product can say how much time they get for sure, and from
where on they wait. The reasons are in [ADR-057](../../../adr/ADR-057-time-budgets.md#time-that-a-product-keeps-for-the-system).

```yaml
  cmake_defs:
    BHARAT_SCHED_SYSTEM_BUDGET_US: "0;1000"   # CPU 0 keeps nothing, all others 1 ms
    BHARAT_SCHED_SYSTEM_PERIOD_US: "10000"    # in every 10 ms, which is the default
```

- **The last number counts for all further CPUs.** The default is 0 for all, and then nothing changes.
- **Programs can only get the rest**, here 9 of 10 ms. More fails with `BH_ERR_RESOURCE_EXHAUSTED`.
- **It counts for threads of the kernel and for programs with a priority from 24 on** that have no budget on that CPU.
- **When it is used up**, real-time programs with a budget run before such programs until the next period. Kernel threads
  still go first, and the system programs still get all time that the others leave.
- **It holds on average, not in each single period.** The timer interrupts when the time is used up, but the kernel may
  be busy just then. It takes the difference from the next period. So do not give programs all of the rest if they need their whole
  budget in every period.
- **Leave out CPUs without real-time programs**, like CPU 0 in the profile RT with four CPUs.
- **It does not help against a program without a budget.** Use it together with `BHARAT_SCHED_BUDGET_REQUIRED`.
- **Choose it by measuring.** Too little lets requests to services wait, and too much is missing for the programs.

In such a build `rt-supervisor` starts a program that never stops, with all time that it can get. On its own CPU it then
computes too, for 20 periods in its code and 20 in system calls. It prints `RT_PROGRAMS: SYSTEM_TIME` if it could not
give the kept time away, went on itself, and the program used up its budget in at least half of the periods. There the program has
2 ms less than it could get, because of such work in the kernel.

### Time for locks

![Without kept time, the holder of a lock rests when its budget of 2 ms is used up, and frees the lock after 11 ms. With 1 ms kept for locks it goes on and frees the lock after 3 ms. The other program gets its 7 ms both times](../../../assets/architecture/scheduler/lock-time.svg)

A thread that has a lock can use up the budget of its program. It would then rest with the lock, while a more urgent thread
waits on another CPU. So a product can keep a little time for such threads on each CPU. The reasons are in
[ADR-057](../../../adr/ADR-057-time-budgets.md#time-that-a-product-keeps-for-locks).

```yaml
  cmake_defs:
    BHARAT_SCHED_BUDGET_REQUIRED: ON
    BHARAT_SCHED_LOCK_BUDGET_US: "0;500"   # CPU 0 keeps nothing, all others 0.5 ms of each period
```

- **The period is `BHARAT_SCHED_SYSTEM_PERIOD_US`**, 10 ms by default. The last number counts for all further CPUs, and the
  default is 0. The option needs `BHARAT_SCHED_BUDGET_REQUIRED`.
- **Only a thread with a lent real-time priority uses it**: a more urgent one waits for its lock, and its own budget is used
  up, or its program has none on this CPU. The budget always comes first.
- **All such threads on the CPU share it.** So one program can use up the time for locks of all others there. It cannot
  take anything from their budgets.
- **When it is used up**, the holder rests until the next period. Without a budget on this CPU it goes on with its own
  priority, in the background.
- **With 0, a holder rests as before**, and without a budget on this CPU it gets no real-time priority from a lock. If
  threads of a program share locks between a real-time CPU and one for background work, keep some time on that second CPU.
- **Programs can only get the rest**, as with the time for the system. Both together must be less than the period.
- **It also holds on average**, for the same reason.
- **Choose it from the longest work under a lock**, measured on the board. What a holder needs beyond its budget has to fit.

In such a build `rt-supervisor` starts a program whose holder gets nothing of the budget, because a more urgent thread of
the same program uses it up. Another program computes on that CPU. It prints `RT_PROGRAMS: LOCK_TIME` if the holder finished
20 periods of work and freed the lock, and the other program used up its budget in at least half of the periods.

### Work in every period

![A controller ends its work before the end of the first period and sleeps. In the second period it is late, and the supervisor is woken](../../../assets/architecture/scheduler/period-ends.svg)

A program that has a budget and work in every period calls `BH_PROCESS_OP_END_PERIOD`, operation 55, on its own
capability when the work is done. It then sleeps until the next period.

- **The end of the period is the deadline.** From the first call on, the kernel counts each period that ends without
  one. The next call then fails at once with `BH_ERR_TIMEOUT`, and the program can go on with the new period.
- **The launcher can read the counts** with the same operation on its capability to the program: missed deadlines, and
  periods in which the budget was used up. It can also name an endpoint, and is woken when a count grows. With version 2 of the
  request it also reads in how many of these periods [a service had the time](#is-the-budget-enough-for-the-requests) when it ran out.
- **The kernel does nothing else about it.** To end the program, start it again or go to a safe state is a decision of
  the supervisor.
- **The sleep ends at the start of the period**, also between two ticks. Beside programs that keep the kernel busy the program runs
  later, see [Measured response times](#measured-response-times).

### Whether all programs are in time

`bharat/rt_response.h` has a calculation for a supervisor, to use before it starts the programs of a CPU. It takes the
priority, budget, period and deadline of each program, and a time for the kernel, and returns the longest time until a
program has done its work, or that this is later than its deadline. **It proves nothing by itself**: the time for the
kernel has to be measured on the board, and waiting for other programs is not in it. Two waits can be added, and have to be measured
as well: `lock_us` for a lock that a thread on another CPU has, and `request_us` for answers of services on other CPUs.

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
  force: when it is used up, the holder rests too, unless the product keeps [time for locks](#time-for-locks).

The check of threads that runs at every start has the three threads of the picture. If the medium one kept the low one
from running, the urgent one would never get the lock, and the start would fail.

**Linux programs** get the same with `pthread_mutexattr_setprotocol(PTHREAD_PRIO_INHERIT)`, which uses the futex
operations 6, 7 and 8. If the holder ends, one of the waiting threads gets the lock, as on Linux. A thread gets its
priority with `sched_setscheduler()` or `pthread_setschedparam()`, from 1 to 13, if the launcher allows it, see
[Priorities of threads](../../personalities/linux/running-linux-programs.md#priorities-of-threads).

## Long work in the kernel

No other thread interrupts the kernel. So long work makes pauses itself: `sched_pause_long_work()` between two steps lets
a thread of **higher** priority run, or in the fair policy one that has had less time. Afterwards the work goes on, on the
same CPU.

| Work | Pauses |
|---|---|
| Start of a program | After each page that is loaded |
| End of a program | After 8 pages, and after each capability that is given back |
| A program takes memory, changes its rights or gives it back | After 8 pages, or 32 that it shares with a copy of itself. For one flush of the TLBs 64 pages that follow each other go together |

- **It pauses only in work that is marked** with `sched_begin_long_work()`. The same functions run in places where no
  other thread may, for example in the scheduler, and there the call does nothing.
- **A thread that is ended meanwhile completes the work first**, so nothing stays half built.
- **Others see no half-built program.** A new one counts as being launched until it is complete, and an ended one cannot
  be found any more. Of two threads that would remove the same program, one does it.
- **No lock is held in a pause.** Whoever adds one must also check what the other threads of that CPU may change.
- **One thread of a program at a time changes its memory layout**, also over pauses (`aspace_begin_change()`). Another one that wants to
  waits, and lends its priority to the first, as with a [lock that knows its holder](#locks-with-priority-inheritance). Who only
  uses memory does not wait, also when a page is missing.

**A real-time program with a budget goes before such work of any priority.** `init`, `rt-supervisor` and the process
manager have a higher priority than real-time programs. When they start or end a program, a program of priority 8 to 23
that has a [time budget](#time-budgets) on that CPU still runs first at the next pause. The reasons are in
[ADR-057](../../../adr/ADR-057-time-budgets.md#long-work-of-a-supervisor).

- **Without a budget nothing changes.** Such a program could compute forever, and the supervisor that is to end it would
  wait forever too. So the work also goes on if a program without a budget is the most urgent of those that wait.
- **The work takes longer.** It gets the time that the budgets leave. If all budgets of a CPU together are the whole CPU,
  and the programs use it, nothing can be started or ended there. Keep some [time for the system](#time-for-the-system).
- **Only the marked work waits.** The rest of a supervisor, and other system services, keep their priority.
- **A launcher that has a budget there itself** keeps its priority too.
- **The new program** has the priority that its launcher gives it. A boot module starts with 24, like a system service,
  until the launcher places it.

## Measured response times

![While the kernel works for an ordinary program, an urgent one that is woken has to wait. The recorder measures the time in the kernel, with interrupts off, and with a spinlock held](../../../assets/architecture/scheduler/response-time.svg)

```bash
python3 tools/bench/run_response_bench.py            # three profiles, four CPUs, three boots each
python3 tools/bench/run_response_bench.py --cpu-model max   # the same with a newer processor
python3 tools/bench/run_response_bench.py --count-instructions --boots 1   # without the noise of the host
```

A program with priority 20 is woken 1,000 times by a program on another CPU, and then works in 500 periods of 10 ms with
a budget. This runs alone and then beside ordinary programs that compute, take memory, use it and give it back, one on
each CPU that the profile allows. A third pass records what the kernel keeps waiting.

**These are emulator measurements, no guaranteed worst case and no hardware performance.** QEMU translated the
instructions of an ARM64 machine with four CPUs on a host with four. The host may stop a CPU of the guest at any time.

Response of the urgent program in µs, median of three boots, and the largest of all three:

| Profile | What | Other programs | p50 | p95 | p99 | Largest |
|---|---|---|---:|---:|---:|---:|
| General purpose | Woken by another CPU | none | 114 | 226 | 284 | 552 |
| General purpose | Woken by another CPU | on CPUs 0, 1, 2, 3 | 607 | 1,577 | 2,036 | 2,884 |
| Mixed | Woken by another CPU | none | 113 | 213 | 269 | 424 |
| Mixed | Woken by another CPU | on CPUs 1, 2, 3 | 297 | 1,072 | 1,379 | 2,292 |
| Mixed | Start of a period | none | 79.4 | 219 | 274 | 819 |
| Mixed | Start of a period | on CPUs 1, 2, 3 | 690 | 1,645 | 2,302 | 4,364 |
| Real time | Woken by another CPU | none | 118 | 223 | 279 | 2,087 |
| Real time | Woken by another CPU | on CPUs 1, 2, 3 | 367 | 1,259 | 1,636 | 2,437 |
| Real time | Start of a period | none | 124 | 225 | 285 | 581 |
| Real time | Start of a period | on CPUs 1, 2, 3 | 860 | 2,112 | 2,959 | 5,023 |

What kept a thread waiting beside other programs, in µs, on all CPUs together. A pause in long work counts as a chance
for another thread:

| Profile | What | Times | p50 | p95 | p99 | Longest | Longest in |
|---|---|---:|---:|---:|---:|---:|---|
| General purpose | Interrupts off | 293,093 | 11.3 | 524 | 1,049 | 3,883 | sched_pause_long_work |
| General purpose | Spinlock held | 122,673 | 1.2 | 26.6 | 147 | 974 | aspace_region_reserve |
| General purpose | In the kernel without a thread switch | 302,318 | 10.2 | 492 | 1,049 | 3,881 | a thread that had waited in the kernel |
| Mixed | Interrupts off | 820,006 | 9.2 | 360 | 983 | 3,315 | a whole visit to the kernel |
| Mixed | Spinlock held | 269,004 | 1.2 | 22.5 | 90.1 | 1,139 | aspace_region_reserve |
| Mixed | In the kernel without a thread switch | 832,515 | 7.7 | 328 | 983 | 3,299 | system call 6 |
| Real time | Interrupts off | 256,252 | 73.7 | 1,049 | 1,442 | 4,548 | a whole visit to the kernel |
| Real time | Spinlock held | 328,813 | 1.2 | 28.7 | 147 | 925 | aspace_activate_on_cpu |
| Real time | In the kernel without a thread switch | 261,004 | 65.5 | 1,049 | 1,442 | 4,547 | system call 6 |

### A newer ARM processor

The targets use a Cortex-A72. Processors from ARMv8.4 on have an instruction that takes many pages out of the TLBs of all
CPUs at once (`FEAT_TLBIRANGE`), and the kernel uses it when a program gives memory back. Beside ordinary programs, in µs,
before and after that change, with `--cpu-model max`:

| Profile | What | p50 | p95 | p99 | Largest |
|---|---|---:|---:|---:|---:|
| General purpose | Woken by another CPU | 679 → 171 | 1,822 → 320 | 2,375 → 393 | 4,244 → 2,452 |
| Mixed | Woken by another CPU | 392 → 137 | 1,213 → 275 | 1,574 → 357 | 3,275 → 618 |
| Mixed | Start of a period | 1,113 → 827 | 2,260 → 1,271 | 3,442 → 1,357 | 6,188 → 2,014 |
| Real time | Woken by another CPU | 460 → 148 | 1,451 → 268 | 1,833 → 350 | 3,286 → 2,124 |
| Real time | Start of a period | 1,389 → 550 | 2,698 → 1,040 | 4,022 → 1,183 | 5,685 → 2,078 |

In the emulator each such instruction stops all CPUs, so 16 pages took about 570 µs one by one and 47 µs together. A real
processor needs far less for either, so do not expect this factor there. On the Cortex-A72 the kernel now waits once
for all pages instead of once for each, and the numbers differ no more than boots do.

### While programs start and end

An experiment with a changed benchmark, which is not in the repository: in the mixed profile a launcher of priority 12
started and ended about 90 programs on the CPU of the urgent one during its 500 periods, beside the ordinary programs.
Start of a period in µs, three boots each, before and after the kernel paused in this work:

| | p50 | p95 | p99 | Largest |
|---|---:|---:|---:|---:|
| Before | 1,153 to 1,599 | 4,808 to 5,932 | 6,133 to 7,128 | 8,168 |
| After | 920 to 1,036 | 2,612 to 2,729 | 3,338 to 3,732 | 5,481 |

It started as many programs as before. One period of 1,500 was too late, before and after.

The same with a launcher of priority 24, like `init`, before and after such work [waited for programs with a
budget](#long-work-in-the-kernel). About 150 programs in 500 periods, eight boots before and seven after, median and
range of the boots in µs:

| | p50 | p95 | p99 | Largest |
|---|---:|---:|---:|---:|
| Before | 1,856 (1,489 to 2,530) | 5,724 (5,091 to 6,762) | 7,462 (6,732 to 8,311) | 9,301 |
| After | 1,266 (942 to 3,549) | 3,044 (2,896 to 5,764) | 4,035 (3,704 to 6,311) | 7,551 |

In one of the boots after the change every period started about 2 ms later than in the others. That also happened before
the change, in another part of the benchmark. The cause is not known. 13 of 4,000 periods were too late before, and
4 of 3,500 after. The launcher started about 7% fewer programs.

### Requests to a service

The same benchmark lets the program ask a service of lower priority 200 times in each case. A request needs about 0.1 ms of computing.
Where the system has budgets, the service has 3 ms in each period of 10 ms. Times in ms, three boots, QEMU 8.2 on ARM64, 2027-01-01:

| Profile | The service is on | Alone: p50, p99 | Beside a program between the two priorities: p50, p99 | While three programs of low priority ask it all the time: p50, p99 |
|---|---|---:|---:|---:|
| MIX | the same CPU | 0.5, 1.0 | 1.0, 4.3 | 14.7, 53.8 |
| MIX | another CPU | 1.2, 2.3 | 1.2, 4.6 | 7.4, 25.4 |
| RT | the same CPU | 0.5, 1.1 | 0.7, 3.9 | 12.7, 43.8 |
| RT | another CPU | 0.8, 1.2 | 1.0, 4.2 | 6.4, 18.0 |
| GP | the same CPU | 0.4, 0.8 | 4.8, 15.1 | 3.0, 48.2 |
| GP | another CPU | 0.9, 1.7 | 4.7, 11.6 | 1.0, 3.7 |

- **A program between the two delays the answer by as long as it may run**, here 3 ms in each period.
- **Programs of low priority delay it even more.** Their requests are ahead in the queue, and with RT and MIX they also use up the
  budget of the service, which then rests until its next period.

#### Urgent requests first

With the build option `BHARAT_IPC_URGENT_REQUESTS`, which is off by default and needs RT or MIX, requests to a service wait in the
order of the priority of who asks, and by arrival among equals. The place for the next message is kept for the one that is woken. Only a
more urgent program still takes it. So with one thread in the service, at most two requests are ahead of the most urgent one: the one in work,
and one that is already in the endpoint. Programs need no change. The same benchmark with the option (`--urgent-requests`):

| Profile | The service is on | Alone: p50, p99 | Beside a program between the two priorities: p50, p99 | While three programs of low priority ask it all the time: p50, p99 |
|---|---|---:|---:|---:|
| MIX | the same CPU | 0.5, 0.9 | 0.5, 4.0 | 5.5, 9.0 |
| MIX | another CPU | 0.9, 1.5 | 1.0, 4.3 | 5.4, 8.5 |
| RT | the same CPU | 0.5, 0.9 | 0.7, 4.1 | 5.1, 8.8 |
| RT | another CPU | 0.9, 1.6 | 1.0, 4.3 | 4.9, 8.5 |

What remains in the last column fits the rest of a period in which the others have used up the budget of the service. That, and the delay by the
program between the priorities, are for the other steps of [ADR-062](../../../adr/ADR-062-requests-with-the-callers-time.md).

- **The order counts the priority that a thread has when it begins to wait.**
- **Programs of low priority can wait for long** while more urgent ones ask all the time.

#### The caller pays

![The same request without and with a loan](../../../assets/architecture/scheduler/request-loan.svg)

With the build option `BHARAT_IPC_CALLER_PAYS` too, a service works **with the priority of the caller and on its budget** while that one
waits for the answer. This is a loan. Programs need no change, but the product gives a program a budget on the CPU of each service that it
needs in time (`BH_PROCESS_OP_SET_BUDGET`, one for each CPU).

- **Only a call makes a loan** (`bharat_ipc_call`): the program waits at the endpoint for which it sent the right to answer. Without a budget on
  the CPU of the service it changes nothing.
- **Never the priority without the time.** When the budget is used up, the service goes on with its own priority and its own time. In
  the next period it has both again.
- **The loan is over** when the service answers, gives up the right to answer, takes another request or waits for one. Or when the caller has any
  message, its time limit ends, or it ends. If the service is on another CPU, that one gets a message about it. Until then the caller still pays.
- **A service of the system** does not use the [time for the system](#time-for-the-system) meanwhile, and keeps its own priority if that is higher.
- **The priority is the one that the caller had when it asked.** What others lent it does not count.
- **A caller must trust the service with its budget**, and should give the call a time limit. If both are on one CPU, this is the budget of the
  control loop itself.
- **The option costs** 11 to 12 KB of code on ARM32 and RISC-V 32, 112 bytes for each endpoint and 80 bytes for each thread. Without it, nothing.

##### Who else lends something

![Help from waiting callers, and services that ask each other](../../../assets/architecture/scheduler/request-helpers.svg)

- **Who waits for its turn helps the service with the request before it.** This is the most urgent caller that waits at that endpoint and lends
  something. The thread that took the last request from there gets its priority too. The caller that is served pays first. If it has no budget
  on this CPU, or has used it up, the one that waits pays.
- **So the budget of an urgent program also pays for others**: for up to two requests before its own. Add their longest time to it.
- **A service that asks another one passes on what it has**, with the same one paying. If nobody of them has time on that CPU, the budget of the
  service itself pays there, if it has one. If the first caller gives up, all services in the row are told.
- **This goes on for four services.** One that is asked after that gets nothing, and neither does a service that is asked again by one that works for it.
  They go on with their own time and priority, and such a circle ends with the time limit of a call, as before. So give each call one.
- **A service with several threads**: the help is for the one that took the last request, also if another thread is done sooner.

##### Is the budget enough for the requests?

`bharat/rt_response.h` also helps to plan this. `bh_rt_request_us()` takes the time of the own request and of those of all other callers, and
returns the time until the answer: the own one and the longest two of the others. The caller pays for all of it.

| The service is on | The budget of the caller | Its `request_us` |
|---|---|---|
| The CPU of the caller | That time is a part of its budget | 0 |
| Another CPU | A second budget there, of at least that time | What `bh_rt_response_us()` gives for that second budget on the other CPU, with the priority of the caller, and the way there and back |

This is right only for a service with one thread that does not wait for something else, such as a device, and if no other caller has the
same or a higher priority. The times have to be measured on the board.

**If it was not enough**, the launcher sees that in `loans_used_up` of `bh_process_periods_v2_t`: in how many periods the budget ran out
while a service worked with it. If only `budgets_used_up` grows, the program itself computes too long. The kernel counts this only
with `BHARAT_IPC_CALLER_PAYS`, and programs that use version 1 see no change.

The first product with all this is the [conveyor on four CPUs](../../services/sensor-to-actuator.md#the-controller-asks-the-sensor-hub).

##### Measured

The same benchmark before, with `--urgent-requests`, and with the loan for one service only. The caller has 2 ms in each period on the CPU of the
service. Times in ms, three boots, QEMU 8.2 on ARM64, 2027-01-01:

| Profile | The service is on | Alone: p99, before and with a loan | Beside a program between the two priorities: p50 before and with a loan, p99 before and with a loan | While three programs of low priority ask it all the time: the same |
|---|---|---:|---:|---:|
| MIX | the same CPU | 1.1, 2.6 | 0.9, 0.5; 4.2, **1.3** | 5.4, 3.3; 8.7, 8.1 |
| MIX | another CPU | 1.6, 1.4 | 1.1, 0.7; 4.9, **1.2** | 5.3, 3.0; 8.6, 8.1 |
| RT | the same CPU | 1.0, 1.4 | 0.6, 0.5; 3.9, 2.6 | 5.3, 3.0; 8.4, 8.0 |
| RT | another CPU | 1.2, 1.1 | 0.9, 0.7; 4.3, **1.1** | 4.5, 3.4; 8.3, 8.1 |

- **A program between the two hardly delays the answer any more.**
- **On the CPU of the caller, few answers took much longer**: 7 to 8 ms at most, before 1.4 to 1.6 ms, with nothing beside it. The caller
  then pays for itself and for the service. When it asks often in one period, its 2 ms are used up and it rests before it can read the
  answer. With 3.9 ms the longest was 1.7 ms with MIX and 2.6 ms with RT, in two boots. So add the time of its requests to the budget of the program.
- **Other callers still delayed it by up to a period.** They have no budget. The service used its own for them, and could rest in the middle of such
  a request, while the urgent one waited behind it.

Now who waits helps. Only the case with three other callers changes. Before is the loan for one service only, and both are with `--caller-pays`:

| Profile | The service is on | Counted instructions, one boot: p50 before, now; p99 before, now | Real time, three boots, the caller has 2 ms: the same | Real time, two boots, it has 3.9 ms: the same |
|---|---|---:|---:|---:|
| MIX | the same CPU | 3.2, **0.5**; 7.2, **0.6** | 3.7, 2.4; 8.0, *9.2* | 5.1, 1.9; 8.8, 4.6 |
| MIX | another CPU | 3.1, **0.5**; 7.2, **0.6** | 3.3, 1.4; 8.2, **3.2** | 4.9, 1.8; 9.0, **3.0** |
| RT | the same CPU | 2.9, **0.5**; 7.0, **0.9** | 4.0, 4.2; 8.2, *10.6* | 3.9, 1.8; 8.2, 6.7 |
| RT | another CPU | 4.9, **0.5**; 7.0, **0.7** | 4.3, 1.7; 8.3, **4.6** | 4.1, 1.5; 8.5, **3.2** |

- **With counted instructions an answer comes after the time of three requests**: two that were ahead, and its own. Each takes 0.18 ms.
  The longest answer took 1.4 ms.
  There the host does not matter, and the cases without other callers take as long as before.
- **On its own CPU, a caller with too little time gets its slowest answers later than before.** It then pays for the others out of the 2 ms that it also
  needs for itself. They are used up sooner, and it rests until the next period. Another run with step 4 was slower still: 11.4 ms with MIX and
  14.9 ms with RT. With 3.9 ms the help is an advantage there too. So plan the budget for two more requests, or put the service on another CPU.

##### All steps together

Without any of the options, and with all of them. Times in ms, p50, p95 and p99, three boots, QEMU 8.2 on ARM64, 2027-01-01. All programs together have the
same time on the CPU of the service in both, but who pays for the requests has the time for them:

| | Budget of the caller there | Budget of the service |
|---|---:|---:|
| Without: the service pays | 2 ms | 3 ms |
| With all: the caller pays | 4 ms | 1 ms |

| Profile | The service is on | Alone | Beside a program between the two priorities | While three programs of low priority ask it all the time |
|---|---|---|---|---|
| MIX, without | the same CPU | 0.7, 1.1, 1.5 | 1.2, 4.1, 4.7 | 15.1, 36.0, 52.6 |
| MIX, with all | the same CPU | 0.8, 1.3, 1.5 | 0.9, 1.4, **1.9** | 2.6, 6.3, **7.7** |
| MIX, without | another CPU | 1.4, 2.1, 2.6 | 1.5, 4.7, 5.2 | 7.8, 18.3, 27.0 |
| MIX, with all | another CPU | 1.4, 2.1, 2.4 | 1.1, 1.8, **2.2** | 2.2, 3.3, **3.6** |
| RT, without | the same CPU | 0.8, 1.2, 1.8 | 1.3, 4.3, 4.8 | 13.8, 34.1, 43.2 |
| RT, with all | the same CPU | 0.9, 1.6, *2.0* | 1.0, 1.5, **2.6** | 2.5, 5.1, **6.6** |
| RT, without | another CPU | 1.6, 2.5, 3.1 | 1.9, 5.1, 5.9 | 8.6, 18.5, 25.4 |
| RT, with all | another CPU | 1.6, 2.3, 2.8 | 1.5, 2.3, **2.7** | 2.6, 3.9, **5.4** |

The host was slower than for the tables above, so compare only within this one. For the same reason the two rows of GP, from before the plan was changed,
cannot be compared with it. GP has no such options, and its scheduler and message code is the same in both, so they show how much three boots vary:

| Profile | The service is on | Alone | Beside a program between the two priorities | While three programs of low priority ask it all the time |
|---|---|---|---|---|
| GP, before step 5 | the same CPU | 0.5, 0.9, 1.0 | 5.4, 11.6, 13.6 | 2.0, 8.0, 12.4 |
| GP, with step 5 | the same CPU | 0.5, 0.8, 0.8 | 6.1, 13.1, 16.2 | 2.9, 8.2, 21.9 |
| GP, before step 5 | another CPU | 1.0, 1.5, 2.0 | 5.9, 16.4, 22.0 | 1.0, 1.7, 3.4 |
| GP, with step 5 | another CPU | 0.8, 1.2, 1.6 | 5.0, 12.1, 15.5 | 0.9, 2.0, 3.5 |

##### Who pays needs the time

An earlier run with all options left the budgets as they were: 2 ms for the caller and 3 ms for the service. Alone on the CPU of the service, the slowest
answers of the caller then got worse: p99 from 0.9 to 5.5 ms with RT. A trace of the scheduler showed why. In the slowest answers, the caller had
used up its 2 ms, a part of it for the service, and rested until the next period. Meanwhile the 3 ms of the service were hardly used.

The same case with both plans, RT, 12 runs with 200 requests for each number, the median of the runs:

| Who pays | Caller 2 ms, service 3 ms | Caller 4 ms, service 1 ms |
|---|---:|---:|
| The service, p99 | 2.6 ms | 15.6 ms |
| The caller, p99 | 9.1 ms | 2.2 ms |

- **The wrong plan is slow either way**, because then the one who pays runs out of time. With the loan and 2 ms for the caller, every answer
  that took longer than 2 ms had such a rest in it.
- **So turn on `BHARAT_IPC_CALLER_PAYS` together with new budgets**: the time of its requests, `bh_rt_request_us()` for each, goes from the
  service to the caller. Leave the service enough for callers without a budget on its CPU.
- **The launcher sees such a plan** in [`loans_used_up`](#is-the-budget-enough-for-the-requests).

### What follows

- **An urgent program waits for the kernel, not for ordinary programs.** Its response time beside them has the size of the
  time in the kernel. Of 3,000 periods beside them it finished none
  too late in these boots. In earlier ones it was one or two.
- **Beside ordinary programs, one that waits for its period runs 0.7 to 0.9 ms after the start, in the median**, on the Cortex-A72, and
  2.8 to 3.7 ms at most. It was 1.2 to 1.8 ms, and 7 to 11 ms at most, before sleeps [ended at their
  time](../hardware-adaptive/KTIMER-001-deadline-engine.md#how-a-cpu-keeps-its-deadlines). The benchmark prints it as "Ran again after the
  start of its period". The table above is older, and its "Start of a period" counts from the soonest start.
- **One piece of kernel work took up to 3 to 5 ms.** It was 7 to 10 ms before the start and the end of a program
  [paused](#long-work-in-the-kernel). Most of what was left waits for other CPUs, which the emulator makes very long: a flush of their
  TLBs, or the answer when a right goes back that a program on another CPU has. With counted instructions and an ordinary
  program on one CPU only, such a program ran again [13 to 24 µs after the start of its period at
  most](../../../reviews/BH-RT-ADMISSION-001D-interference-and-exact-time.md#large-changes-of-memory), also if its neighbour took and gave back 16 MiB at a time. Before the kernel
  paused in that, it was up to 10 ms.
- **The longest time in the kernel is many times the 99th percentile.** Do not use a percentile as `kernel_us` of
  `bharat/rt_response.h`. That needs the longest time on the real board, and a margin.
- **The general-purpose profile has no periods**, because its fair policy has no budgets.

The recorder is only in builds with `BHARAT_RESPONSE_BENCHMARK`. It leads calls of the kernel to its own functions with
the linker, so other builds do not change. The operations that start and stop it exist only there and are no interface
for programs.

## What does not work yet

- **A program without a budget is not limited.** If it never stops computing, it keeps its CPU, and every program
  of lower priority there gets nothing, whatever budget that one has. Only with
  [`BHARAT_SCHED_BUDGET_REQUIRED`](#a-budget-as-a-condition) it cannot have a real-time priority.
- **That option leaves two ways without a limit.** A trusted program with a system priority needs no budget. And a thread that
  has a lock can get a real-time priority from one that waits, on a CPU where its program has no budget.
- **System programs have a limit only in a product that sets [`BHARAT_SCHED_SYSTEM_BUDGET_US`](#time-for-the-system).**
  It is one limit for all of them on a CPU, and a program cannot read how much of it was used.
- **Only the conveyor reports missed deadlines.** Its supervisor [writes them to the log](../../services/sensor-to-actuator.md#missed-deadlines)
  and does nothing else, because the reaction depends on the product. Other programs of `rt-supervisor` have no budgets yet.
- **A deadline before the end of the period is not watched.** `SCHED_POLICY_EDF`, `sched_admission_edf()` and `sched_admission_rms()` exist, but
  only kernel self-tests use them. They never give the time of an ended thread back.
- **Only `bh_rt_mutex_t` and `PTHREAD_PRIO_INHERIT` locks have priority inheritance.** Other locks, locks between two
  programs and requests to a service do not have it. [ADR-062](../../../adr/ADR-062-requests-with-the-callers-time.md) decides how
  requests get it, and it is there with [build options](#the-caller-pays).
- **Priorities are kept on each CPU, not over all CPUs.** A thread can wait on one CPU while a less urgent one runs on
  another, until the scheduler moves one of them. Most system calls of a Linux program bring its thread to the home CPU.
- **A new priority of a thread that already waits for a lock** counts for the holder only from its next wait on.
- **The end of an asynchronous IPC request can raise a thread's priority**, and nothing lowers it again.
- **Interrupts of devices have no limit where a CPU is shared**: with one CPU, and with two in the RT profile. With more, a real-time CPU
  [gets none](execution-mode-and-cpu-partition-contract.md#interrupts-of-devices).
- **The kernel itself is not interrupted by another thread.** The longest system call, or the longest step of
  [work that pauses](#long-work-in-the-kernel), delays every other thread of that CPU. Its length is
  measured in an emulator only, and not proven.
- **A copy of a program (`fork()`) is made in one piece**, because other threads may change its memory meanwhile.
- **Nothing wakes while a CPU has its interrupts off.** What is due then comes as soon as they are on again.
