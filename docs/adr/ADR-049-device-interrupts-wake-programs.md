---
title: Device Interrupts Wake Programs
status: Accepted
owner: Documentation Working Group
last_updated: 2026-12-27
tags:
  - docs
  - adr
see_also:
  - ADR-042-user-space-input-devices.md
  - ADR-043-windows-of-several-programs.md
  - ../architecture/kernel/scheduler/idle-cpus.md
date: 2026-12-27
---
# Context

The drivers of input devices are programs (ADR-042), and no interrupt reached them. The display broker asked for input
about 100 times a second, every window asked the broker, and the process manager looked for questions about the
system. A desktop on which nothing moved took 21 to 28 percent of a host CPU and never let a CPU sleep.

# Decision

1. **A driver asks for one interrupt at a time.** `BH_DEVICE_OP_NOTIFY_INTERRUPT` works on the capability of the
   registers, so only the owner of a device can use it. It names an endpoint from which the driver receives anyway.
   After the next interrupt one receive returns `BHARAT_IPC_STATUS_NOTIFIED`. This is the same flag in the endpoint
   as for the end of a program: it needs no memory, and it is not lost if nobody waits.
2. **An interrupt that came between two requests is told at once.** The driver first asks again and then reads the
   device, so that nothing is missed. A device that never stops cannot take the CPU, because it is heard once for each
   request.
3. **The kernel knows PCI and not the device.** It uses a message (MSI-X) where the interrupt controller has them,
   which today is x86_64, and otherwise the pin of the device, whose number comes from `interrupt-map` in the device
   tree. A pin is shared and stays active until the driver has asked the device. The kernel therefore turns it off in
   the PCI configuration until the driver asks again.
4. **The program must not choose the interrupt.** The kernel writes the MSI-X table. If the table is in the registers
   that the driver can write, the pin is used instead.
5. **The handler leaves the rest to the scheduler.** It may have interrupted code that holds the lock of an endpoint.
   `sched_irq_work_add()` lets the same CPU finish the work as soon as it holds no lock.
6. **Services tell each other when there is something.** With `NOTIFY_READER` the input service sends
   `EVENTS_WAITING` to its reader. The broker sends `BH_WINDOW_EVENTS_WAITING` to the endpoint that a program gave with
   its window. Each is sent once until the receiver has taken everything. Both are sent without waiting, so a program
   that does not react stops nobody.
7. **A device without an interrupt is asked by the input service,** about 100 times a second, and nobody else has to
   know it. It says `INPUT: DEVICE_WITHOUT_INTERRUPT` then.

# Consequences

- With nothing moving, the desktop takes 2.0 percent of a host CPU instead of 21.4 on x86_64, 2.4 instead of 21.3 on
  ARM64, and 3.1 instead of 28.3 on RISC-V 64, in QEMU with four CPUs. This has not been measured on hardware.
- The broker still looks four times a second whether a program has ended or hangs. The clock and the system values of
  the shell change once a second.
- An interrupt that no driver registered turns its line off, where it used to come again without end.
- ARM32 maps the PCI configuration into every address space, for the kernel only. Programs cannot use the addresses
  from 0x3F000000 to 0x3FFFFFFF there.
- The GPU still works without interrupts. While it draws, the broker looks at it in each tick.

# Alternatives

- **An object of its own for each interrupt.** Rejected: a second kind of thing to wait for, and a program can wait
  for one endpoint only.
- **A message from the kernel.** Rejected: it can be lost when the endpoint is full.
- **To ask less often.** Rejected: input that comes late is felt at once, and the CPUs still would not sleep.
