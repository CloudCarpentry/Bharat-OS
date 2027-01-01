---
title: Requests to services with the time and priority of the caller
status: Accepted
owner: Kernel Working Group
last_updated: 2027-01-01
tags:
  - architecture
  - scheduler
  - ipc
  - real-time
see_also:
  - ../architecture/kernel/scheduler/realtime.md
  - ../architecture/kernel/scheduler/time-accounting.md
  - ADR-056-native-service-identity-and-authority.md
  - ADR-057-time-budgets.md
  - ADR-058-priority-inheritance.md
---

# ADR-062: Requests to services with the time and priority of the caller

**Accepted by the owner on 2027-01-01, as proposed. Steps 1 to 5 are built.** It is part of issue #1326.

## Context

A real-time program can have a budget, and its locks can have priority inheritance. Once it asks a service for something,
neither counts:

- **The service works with its own priority.** Every thread between the two priorities can delay the answer, for a time
  without a limit.
- **The service pays.** It uses its own budget, or the time for the system. One program that asks often can use up what the
  answers to all others need.
- **Requests wait in the order in which they came.** An endpoint holds one message, and the next senders wait in a queue. A
  sender that is woken does not get the place for sure: another CPU can put its message there first, and the sender goes to
  the end.
- **The service does not know how long the caller waits.** It can work for a caller that has given up.

So the documents say today that a control loop must not ask a service. That is safe, but it keeps drivers and other services
in programs of their own out of every control loop.

These rules of earlier decisions stay:

- Each CPU owns its budgets and its threads, and there is no lock for all CPUs (ADR-057, ADR-058).
- Nobody gets a real-time priority without a limit on its time where a product requires budgets (ADR-057).
- The kernel stamps who sent a message. Time and priority are no permission, and a service still checks what the caller may
  do (ADR-056).
- Numbers and layouts of the interface do not change without approval. Other programs and small systems pay nothing.

## Decision

**While a caller waits for its answer, the service works with the caller's priority, and on the budget that the caller has on
the CPU of the service.** This is called a loan here.

![The same request today and with a loan](../assets/architecture/scheduler/request-loan.svg)

### When there is a loan

1. **Only a call makes a loan**: `SYSCALL_ENDPOINT_CALL` that sends a right to answer and then waits at the same endpoint for
   the answer. The kernel sees both, so nothing in the message has to be believed. Separate calls to send and to receive, and
   asynchronous requests, work as today.
2. **Only if the program of the caller has a budget on the CPU where the service runs.** Programs can already have one budget
   for each CPU. A product that wants calls with a known time gives its program a small second budget there, or places both
   on one CPU. Without that budget the request is served as today.
3. **The loan belongs to the thread that took the request.** It ends when that thread answers, gives up the right to answer,
   or takes another request, and when the caller stops waiting for any reason. A service that puts an answer off does not
   keep the loan.

### What a loan does

4. **The time counts for the caller**, in the budget that the CPU of the service owns. No budget is changed from another CPU.
   A system service then does not use the time for the system.
5. **The thread of the service has at least the priority of the caller**, but only while the caller's budget pays.
6. **If that budget is used up, the loan rests until its next period.** The service goes on with its own priority and its own
   time. It does not stop in the middle, because all other callers would wait too. No program pays that does not wait for
   this service.
7. **Urgent requests go first.** Senders wait in the order of their priority, and by arrival among equals. The place for the message
   is kept for the next sender. Only a more urgent one still takes it, because the next sender may have to wait for its CPU. The message that already has the place stays there.
8. **A waiting caller helps the one before it.** While its request waits, the thread that took the last request from that
   endpoint gets its priority too. Time comes first from the caller that is served. If that one has none, or has no loan, the
   waiting caller pays, as long as it has time on that CPU. Otherwise a program without a budget could hold up an urgent one.
9. **A service that asks another service passes the loan on**, with the same caller paying, if that one has a budget on that
   CPU too. This goes up to four services deep. Deeper requests, and a service that is asked again in the same chain, get no
   loan. They wait until their timeout, as today.

### What the service learns

10. **Later, and only if it is needed: until when the caller waits**, as an absolute time, so that a service can leave out
    work that nobody waits for. That needs a second version of the receive envelope and its own approval. It gives no
    priority.

### Where it exists

11. **A build option, off by default**, for the profiles RT and MIX, and only together with budgets. Without it no structure
    gets larger and no path gets longer. Kernels for general use and small systems keep the behaviour and the size that they
    have.

Points 1 to 9 need **no new number and no new layout**. Programs that use `bharat_ipc_call` and a service that answers with
`bharat_ipc_answer_and_recv` would not change. The behaviour does change where the option is on: a program with a budget then
pays for its requests.

## What a program can calculate

With one thread in the service, at most **two requests are ahead** of the most urgent one: the one in work, and the one that
has the place for a message. So the time until the answer is at most:

> the longest two of the other requests + the own request + the way there and back + what delays the CPU of the service

This holds only under these conditions:

- The longest time of each request is known, from a measurement on the board. The kernel cannot know it.
- The budget of the caller on that CPU is enough for its own request and for those that it may have to help.
- The service does not wait for something else meanwhile, such as a device. The kernel cannot make a device faster.
- No other caller has the same or a higher priority. Each one that does adds its own request.

`bharat/rt_response.h` has this as one more input. It remains a calculation from measured times, not a proven worst
case.

## Limits

- **A service can use up the budget that it is lent.** A program must trust a service that it calls with a loan, and give a
  time limit for the call, because the loan ends with it. If both share a CPU, this is also the budget of the control loop. A
  second limit for each call would be an interface change, and can follow if measurements show the need.
- **A caller that gives up on another CPU** ends the loan with a message to the CPU of the service. Until it is read, the
  time still counts for the caller.
- **If a service runs on several CPUs**, a loan counts only on those where the caller has a budget. Place such a service on
  one CPU.
- **With several threads in a service**, the thread that took the last request is not always the one that will be free first.
  Use one thread and one endpoint for requests that need a known time.
- **At most 7 programs have a budget on a CPU**, so at most 7 can lend time to services there.
- **Linux programs** get no loan for their system calls. They do not use this call.

## Alternatives

What others do was looked up on 2027-01-01.

| Way | For it | Against it |
|---|---|---|
| **No change**, no services in control loops | No cost, and true today | Every driver that a control loop needs must be in the program itself |
| **Only the priority**, and the service pays. [QNX](https://qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.sys_arch/topic/ipc_Priority_inheritance_messages.html) raises the service when the client sends | Small, and needs no second budget | Callers use up each other's answers. A program gets more real-time time through a service than it was admitted for |
| **A budget for each service**, with a fixed number of requests for each caller | The load of a service is known in advance | A second kind of admission. The service needs its worst case reserved, also if nobody asks |
| **The whole budget moves with the call**. In [seL4 MCS](https://docs.sel4.systems/Tutorials/mcs.html) a passive server has no time of its own. It runs on that of the caller and returns it with the answer | Exact and simple on one CPU | Here a budget belongs to one CPU. All services would have to be written for it, and for running out of time in the middle |
| **The service moves to the CPU of a caller that waits**, as in [MC-IPC](https://people.mpi-sws.org/~bbb/papers/pdf/rtss14b.pdf) | A limit on the delay over several CPUs | The thread moves in the middle of its work, and all CPUs decide together where it runs |
| **Time on the CPU of the service (chosen)** | Uses the budgets that exist. Each CPU decides alone | A program needs a budget on two CPUs if the service is not on its own |

About a budget that ends in the middle: seL4 tells a handler of the system, which can for example give more time or undo the
request. Its authors [argue against](https://arxiv.org/pdf/1606.00111) a kernel that always lets another program's time
finish the request. Point 8 does that in one case, for a caller that waits itself. ADR-057 also decided against it for locks,
because it needs a message between CPUs for each change and can use up the budget of the urgent thread. The first reason does
not hold here, because the budget is on the CPU of the service, and the second one does. The owner decided
for it in that one case.

## Consequences

- ADR-058 says that a program cannot raise another one. That would have one exception: a service, while a caller with a
  budget waits for it.
- The table "Who pays for work that is done for somebody" gets a new row.
- A service should keep time of its own for one longest request in each period. Otherwise a caller whose budget is too small
  makes the others wait.
- Every call and every answer has more to do where the option is on. How much has to be measured.
- The state is one more link for each thread that serves, and a little in each endpoint, only with the option.
- It is separate from ADR-056. Neither needs the other, and a loan must never be used as a sign of who the caller is.
- No hard real-time promise follows from it.

## Steps

Each is one pull request, and can be stopped after.

| Step | Content | Done when |
|---|---|---|
| 1 | A benchmark of a request with a load between the two priorities, other callers, and a service on the same and on another CPU | Done: [the delay of today](../architecture/kernel/scheduler/realtime.md#requests-to-a-service), native, in QEMU with four CPUs |
| 2 | The option, the order of senders, and giving the place directly | Done with `BHARAT_IPC_URGENT_REQUESTS`: [an urgent request never has more than two ahead](../architecture/kernel/scheduler/realtime.md#urgent-requests-first). Without the option, sizes and times are unchanged |
| 3 | The loan for one service: priority and time together, never one without the other | Done with `BHARAT_IPC_CALLER_PAYS`: [the caller pays](../architecture/kernel/scheduler/realtime.md#the-caller-pays). No request uses more than the budget of its caller. Tests for a used-up budget, a caller that gives up or ends, a service that ends, and a CPU that goes off |
| 4 | Help from waiting callers, and services that ask services | Done with the same option: [who else lends something](../architecture/kernel/scheduler/realtime.md#who-else-lends-something). Tests for chains, circles, and the limit of four. Among three other callers, the answer to an urgent request takes the time of three requests in the median and at p95, with counted instructions |
| 5 | The new input of `bharat/rt_response.h`, counters for loans that ran out, and one product that uses it | Done: [the calculation and the count](../architecture/kernel/scheduler/realtime.md#is-the-budget-enough-for-the-requests), which is version 2 of `bh_process_periods_t` and was approved by the owner on 2027-01-01, and the [conveyor on four CPUs](../architecture/services/sensor-to-actuator.md#the-controller-asks-the-sensor-hub). [Before and after](../architecture/kernel/scheduler/realtime.md#all-steps-together) for RT, GP and MIX |
| 6 | The time until which the caller waits | Only after a separate approval of the new envelope |

Measurements in QEMU show the order of events and regressions. Times that count need a board.

## What the owner decided

On 2027-01-01: all as proposed.

| Question | Decision |
|---|---|
| Who pays for a request? | The caller, from its budget on the CPU of the service |
| What if that budget ends in the middle? | The service finishes with its own time and priority |
| Does a caller that waits also pay for the request before its own? | Yes, if nobody else does. Otherwise a program without a budget can hold it up |
| For which products? | Off by default. A product turns it on |
| Does the service learn until when the caller waits? | Not now. Later, with its own approval |
