---
title: User-Space Input Devices
status: Accepted
owner: Documentation Working Group
last_updated: 2026-04-25
tags:
  - docs
  - adr
see_also:
  - ADR-034-capability-mediated-gui-input-stream.md
  - ADR-041-user-space-screen-ownership.md
  - ADR-043-windows-of-several-programs.md
  - ADR-049-device-interrupts-wake-programs.md
date: 2026-12-26
---
# Context

ADR-034 makes `inputmgr` the owner of the input queue, but no program ran it, and no program in user space could
reach a device. The shell could be seen in QEMU and not used.

# Decision

1. **The kernel finds input devices and does not read them.** During the boot it looks for virtio input devices on
   PCI, gives an address to registers that have none, and turns the devices on with their interrupts off.
2. **`BH_BOOTSTRAP_OP_TAKE_INPUT_DEVICE` gives each device away once.** The caller gets one memory capability for the
   registers, mapped as device memory (`CAP_MEMORY_FLAG_DEVICE`), and one for a page that the device may write.
3. **`init` passes them to `input_service`,** the program around `inputmgr`, before it starts the desktop. The driver
   (`virtio_input_queue.c`) is part of that program. `init` keeps its capabilities, so the page of a device is never
   used for anything else, also when the service has ended.
4. **The interrupt of a device wakes the service,** which tells the display broker that there are events
   ([ADR-049](ADR-049-device-interrupts-wake-programs.md)). At first there was no interrupt, and the broker asked
   about 100 times a second. A device keeps 64 events until it is read.
5. **One program reads the events.** Whoever reads the keys learns what is typed, so the first program that asks is
   the only one that gets an answer. That is the display broker, which gives each program only its own (ADR-043).
6. **Version 2 of the input stream.** An answer holds 8 events of 8 bytes. Version 1 did not fit into a message and
   was never served.

# Trust

A device with the bus master bit can write to any physical memory, and whoever writes its registers decides where.
QEMU's machines have no IOMMU that Bharat-OS drives, so **`input_service` is as trusted as the kernel**. What limits
it is that it does little: it parses no data from outside except 8-byte events, and it checks every number that the
device returns. When there is an IOMMU driver, the kernel must limit each device to its page before it gives the
registers away.

# Consequences

- Boot checks read `INPUT: POINTER_READY`, `INPUT: KEYBOARD_READY` and `INIT: INPUT_GIVEN_TO_SERVICE`.
  `tools/test/qemu_gui_smoke.py --input` presses a key and clicks, and compares the pictures.
- Without devices the desktop still starts.
- The reader and the devices are not taken back from a program that crashed. Input works again after a restart.
- Only virtio on PCI works. PS/2 and USB are not supported. ADR-044 added the wheel and several fingers.

# Alternatives

- **A driver in the kernel.** Rejected: it breaks the rule that the kernel has mechanisms only.
- **The kernel writes the queue, and the program only reads it.** This would remove the trust, but it puts a part of
  the virtio driver into the kernel. An IOMMU solves the same for every device.
