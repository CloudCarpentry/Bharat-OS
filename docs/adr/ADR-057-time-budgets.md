---
title: Time budgets for real-time programs
status: Accepted
owner: Kernel Working Group
last_updated: 2026-12-31
tags:
  - architecture
  - scheduler
  - real-time
see_also:
  - ../architecture/kernel/scheduler/realtime.md
  - ADR-023-kernel-heap-and-numa-fault-policy.md
---

# ADR-057: Time budgets for real-time programs

## Context

Priorities alone decide which thread runs. A real-time program that never stops computing therefore keeps its CPU,
and programs of lower priority there get nothing. Issue #1326 asks for a limit.

## Decision

Priorities stay, and a program can get a budget for a CPU: so much time in every period. When the budget is used up,
its threads on that CPU rest until the next period.

- **A budget is given with one operation**, `BH_PROCESS_OP_SET_BUDGET` (54) on the capability to the program. It is all
  or nothing, and once for each program and CPU. Its `flags` are 0 and leave room for other reactions than to rest.
- **A program says when its work is done**, with `BH_PROCESS_OP_END_PERIOD` (55) on its own capability, and sleeps until
  the next period. The end of a period is the deadline. A program that never says so has no deadlines.
- **The launcher learns about trouble with the same operation**, on its capability to the program. The kernel counts
  missed deadlines and used-up budgets, and wakes the launcher. What to do then is not decided in the kernel.
- **The kernel only enforces.** It charges the time, stops the program, and never promises more than the whole CPU.
  Which program gets how much, and whether all of them meet their deadlines, the launcher decides.
- **Time is passed on like authority.** The first program gives what nobody has, and any other launcher only a part of
  its own budget.
- **Each CPU owns its budgets.** The launcher's thread goes to that CPU to ask for the time. When a program ends, its
  home CPU leaves a note, and the CPU that gave the time takes it back. No lock is needed.
- **A resting thread leaves the ready queue.** So choosing the next thread takes as long as without budgets.

### Long work of a supervisor

Decided on 2026-12-31. To start or end a program takes long, and supervisors do it with a priority above all real-time
programs. The kernel already lets more urgent threads run between two steps. There a real-time program with a budget now
counts as more urgent than that work, whatever its priority.

- **Only with a budget**, because it ends. The work gets the time that is promised to nobody, so a supervisor can always
  end a program that never stops. With a lower priority instead, one such program could hold up the supervisor.
- **In the kernel, not in each supervisor.** One that lowered its own priority for the call could be moved to another CPU,
  because the priority also decides where a thread may run.
- **No interface changes.** Whoever admits a program with `BH_PROCESS_OP_SET_BUDGET` gets this too.

### A budget as a condition

Approved by the architecture owner on 2026-12-31. A real-time priority is access to CPU time that somebody has granted,
not permission to run before all others for ever. **An ordinary program must not get one without a budget that is
authorized and enforced.** The build option `BHARAT_SCHED_BUDGET_REQUIRED` enforces that: with it, a program gets a
real-time priority only on CPUs where it has a budget.

| Execution profile | Intended for production | Today |
|---|---|---|
| RT | On | Off, except in test targets for all five architectures |
| MIX | On, for the real-time programs | Off, except in test targets for ARM32 and RISC-V 32 |
| GP | Not available, the fair policy stays | Not available |
| Development and debug builds of RT and MIX | The product chooses | Off |

The default of the build stays off. Products move one by one, each in a change of its own with its own checks, because
each has to give its real-time programs budgets first.

- **An option of the build, not a right.** A capability for "real-time without a budget" would be a new part of the
  interface, and a product could give it by mistake. An option can become the default, or be removed.
- **The request fails** and is not lowered in silence, so that a launcher notices the missing budget.
- **A copy of a Linux program gets no CPU time of its own**, and starts in the background. Linux programs may expect that a
  child keeps the priority, so this is a restriction of such builds, to be reviewed with the rest of the compatibility.
  An authorized launcher can admit the child.
- **The home CPU always needs a budget**, also if it takes no real-time programs. System calls run there with the priority of
  the program, so a flood of them could keep the background programs of that CPU from running. Charging the budget of the CPU
  where the program computes would need a message for each call, and would promise time that this CPU does not have. A limit
  that all programs share would let one of them stop the calls of the others.
- **The CPU that owns a thread decides.** Two threads can change the priority and the CPUs of a third one at the same
  time, and each change alone would be allowed.
- **Only RT and MIX.** The profile GP has no budgets, and a build with both does not configure.
- **A used-up budget only makes the program rest**, as above. Restart, a safe state and the end of a program stay
  decisions of the product.
- **Locks still lend their priority**, within the budget of the program and the [time for locks](#time-that-a-product-keeps-for-locks).
- **System priorities need no budget for now.** They are for trusted system components, and must not be a way around
  this rule, see below.

This is no strict isolation in time and no hard real-time guarantee.

### Who gets a system priority

- **In every build, nobody gives more than it has.** A program with the right to start others gives them at most the
  highest priority that its own launcher allowed. The process manager refuses system priorities for the programs of its
  clients, because it does not know which client it could trust.
- **With `BHARAT_SCHED_BUDGET_REQUIRED`, the product names the trusted boot modules** in `BHARAT_SCHED_SYSTEM_MODULES`,
  by default the name service and the process manager. All others start in the background, and cannot raise themselves.
  Their launcher gives them a budget and then a real-time priority. The first program, `init` or `rt-supervisor`, always
  has a system priority.
- **The list is part of the kernel's configuration** and not of the boot image, so a changed image cannot add to it.
  It goes by the name of a module and does not check what is in it. That needs a verified boot image.
- **Without the option, boot modules keep their system priority**, because existing products rely on it.

### Time that a product keeps for the system

Ordered by the architecture owner on 2026-12-31 as part of BH-RT-ADMISSION-001C. A product sets with
`BHARAT_SCHED_SYSTEM_BUDGET_US` how much time of every period of `BHARAT_SCHED_SYSTEM_PERIOD_US` each CPU keeps for the
kernel and the trusted system programs.

- **No program can get that time.** The first program finds only the rest of the CPU to give away, and every other
  launcher has a part of that. A request for more fails with `BH_ERR_RESOURCE_EXHAUSTED` and changes nothing.
- **It is also a limit.** Within it, system programs run by their priority as before. When they have used it up, real-time
  programs with a budget run first until the next period. So neither side can take the time of the other.
- **System programs do not rest.** They use what the programs leave, which costs them nothing. An unused share is not saved.
- **Threads of the kernel itself never wait for a program.** They take back memory and end threads, and others wait
  for that. Their time counts, so it leaves less for the system programs.
- **A number for each CPU, and no rule for all products.** The default is 0. That is the behaviour from before, and the
  compiler leaves the code out. A CPU that takes no real-time programs needs nothing.
- **It is part of the build and not of an interface.** No operation, number or layout changes.

The time is charged with the same steps of the clock as a budget, on the CPU that uses it, and only while some program
has a budget there. Nothing is shared between CPUs.

### Time that a product keeps for locks

Chosen by the architecture owner on 2026-12-31 as the way to treat a holder that has no budget left. A product sets with
`BHARAT_SCHED_LOCK_BUDGET_US` how much time of every period each CPU keeps for threads that have a lock for which a more
urgent thread waits.

- **The holder goes on after its budget**, so that whoever waits does not have to wait for the next period.
- **Nobody else pays.** No program can get that time as a budget, and when it is used up, the holder rests again. Before,
  a holder on a CPU without a budget for its program had no limit at all: in a test it kept 99 of 100 ms from a program with
  8 of 10 ms.
- **The own budget comes first**, so a program cannot save it with a lock.
- **One share for all holders on a CPU, and not one for each program.** A share for each would have to be promised to each,
  also if it never has a lock. The price is that one program can use up the time of the others for locks.
- **The CPU that runs the holder decides**, from the priority that it already has. No message, no lock and no operation is
  new.
- **Only with `BHARAT_SCHED_BUDGET_REQUIRED`.** All other builds keep their behaviour and their size. The default is 0.

Other ways: the holder goes on without a limit, which breaks the promise to others; it rests, as before,
which can make an urgent thread wait for a period; or the one that waits pays from its own budget, which needs a message
between the CPUs for each change and can use up the budget of the urgent thread.

## Alternatives

- **Earliest deadline first** can load a CPU more fully, but an overload can make any program late, and it would change
  the order of all real-time programs.
- **Only measuring** does not stop a runaway program.
- **Ending the program** at the end of its budget can be dangerous for a machine. That stays a decision of the
  supervisor.
- **Only not giving away the last part of a CPU** instead of keeping time with a limit. System programs could then still
  use the whole CPU, and the budgets would be a promise that nobody keeps.
- **A budget for each system program** needs somebody who gives it to the first ones, and a program that would rest while
  others wait for its answer. Which services can have one is a later step of the same order.
- **A fixed percentage in the kernel** is too much for one product and too little for another.

## Consequences

- Programs without a budget run as before, and nothing limits them, unless a product sets
  `BHARAT_SCHED_BUDGET_REQUIRED`.
- The numbers 54 and 55 and the layouts of `bh_process_budget_t` and `bh_process_periods_t` are part of the interface now.
- Time that is kept for the system is missing for budgets. A product that gave its programs a whole CPU has to give less.
- The time for the system is as exact as a budget: exact over several periods, but in one period it can be a tick or more too
  long. (Since ADR-060, step 4a, the timer interrupts at its end, and what remains is the work of the kernel in one piece.) A program that got all of the rest then misses that much in this period.
- A system program whose time is used up waits for real-time programs. A request to it can take longer then, so the share
  has to be measured for the product.
- A budget is exact over several periods. Over one it was as exact as the tick. Since ADR-060, step 4a, the timer interrupts at its
  end, and only work of the kernel in one piece makes it longer.
- When a budget is used up, the CPU moves the ready threads of the program once, one step for each ready thread.
- A deadline before the end of the period is not watched. The calculation of a supervisor can use one.
- No longest response time is proven. `bharat/rt_response.h` calculates one, but it is only as good as the times that go
  into it, and these need measurements on hardware.

## Follow-up

Since the first step of ADR-060 a budget is refused with `K_ERR_UNSUPPORTED` if the rate of the clock is only a guess.
[ADR-060](ADR-060-hardware-adaptive-time-and-deadlines.md) also plans programming actual budget exhaustion/replenishment deadlines where hardware permits, preserving existing operation numbers and resource authority. This historical decision remains authoritative until a follow-up is accepted and implemented.
