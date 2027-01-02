---
title: "ADR-063: Device interrupts stay off real-time CPUs"
status: Accepted
owner: Architecture Working Group
last_updated: 2027-01-01
tags:
  - adr
  - kernel
  - scheduler
  - interrupts
see_also:
  - ADR-057-time-budgets.md
  - ../architecture/kernel/scheduler/execution-mode-and-cpu-partition-contract.md
---

# ADR-063: Device interrupts stay off real-time CPUs

- **Status:** Accepted by the owner on 2027-01-01, without exceptions.
- **Issue:** #1326

## Context

An interrupt goes before every thread, and no time budget limits it. A device that interrupts often can therefore take time that was promised to a
real-time program. In an RT or MIX product with three or more CPUs, some CPUs are only for real-time programs, but nothing keeps devices away from them:

- The kernel connects the interrupt of a PCI device to the CPU on which its driver asks for it first. That is the only place that connects device
  interrupts today, and only input devices use it, in products with a screen. In MIX products with four CPUs the input driver runs on a
  real-time CPU: in QEMU, all 40 interrupts of 20 key presses arrived there, on ARM64, RISC-V 64 and x86_64.
- `bh_irq_set_affinity()` takes any CPU, also a real-time one. Only tests call it today.
- `cpu_partition_should_receive_irq()` exists for this question, but it answers "no" for every CPU and nobody asks it.

## Decision

1. **A real-time CPU gets no device interrupts** if the product has another CPU. The kernel chooses the CPU when it connects the interrupt:

   | Product | CPUs for device interrupts |
   |---|---|
   | GP | every CPU, and the one of the driver goes first, as today |
   | RT, three or more CPUs | CPU 0 (system) |
   | RT, two CPUs | CPU 0. It is shared by system and real-time programs |
   | MIX, two CPUs | CPU 1 (ordinary programs) |
   | MIX, three or more CPUs | CPU 0 (system) and the CPUs for ordinary programs, and the one of the driver goes first |
   | One CPU | that one. Nothing can be kept apart there |

2. **A request for only real-time CPUs is refused** and changes nothing. From a mixed request the kernel takes the other CPUs.
3. **No exception for now.** A driver on a real-time CPU is woken from the CPU that got the interrupt.
4. The CPU partition says which CPUs take interrupts, as the contract has planned. There is no new table and no new system call.

## Not included

- **The timer and the messages between CPUs.** Each CPU needs its own timer, and a message arrives only when another CPU has something for it, such as
  the wakeup in point 3.
- **Products where the CPU is shared**: one CPU, and RT with two. There an interrupt still takes time from real-time programs. To limit that
  needs a count of the interrupts in each period, which is a decision of its own.
- **A CPU that stops.** Its device interrupts do not move to another one, as today.

## Other options

- **Allow it for the driver of a real-time program.** That saves the message between two CPUs for each interrupt. But then the longest
  time of each interrupt and how often it comes have to be known and counted. No product needs it yet, and it can be added later.
- **Charge the interrupt to a budget.** It comes at the cost of the program that runs at that moment, or needs a budget for each device. That is
  more work on the fast path of every interrupt.
- **Leave it to each driver.** Then one wrong driver breaks the promise to all real-time programs of that CPU.

## Consequences

- Real-time CPUs are interrupted only by their timer and by other CPUs.
- A driver on a real-time CPU gets its data a little later, by one message between CPUs. How much is not measured.
- CPU 0 does more of this work. It has the system programs, and they have no real-time promise there.
- GP products and products with one CPU do not change.
