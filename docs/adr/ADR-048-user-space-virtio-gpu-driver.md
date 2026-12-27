---
title: User-Space Driver for the Virtio GPU
status: Accepted
owner: Documentation Working Group
last_updated: 2026-04-25
tags:
  - docs
  - adr
see_also:
  - ADR-041-user-space-screen-ownership.md
  - ADR-042-user-space-input-devices.md
  - ADR-047-displays-of-different-devices.md
date: 2026-12-27
---
# Context

Until now a screen was memory: the display shows whatever is written there. A virtio GPU, the usual display of a virtual
machine, does not work like this. It shows a picture only after the driver has sent commands through a queue. Bharat-OS
had no driver in use for it, so a machine with only this display started without a picture.

# Decision

1. **The kernel finds the GPU and does not drive it.** It looks for one only when no memory is a screen. It gives
   addresses to the registers and turns the device on with its interrupts off, with the same code as for input devices.
2. **`BH_BOOTSTRAP_OP_TAKE_GPU` gives it away once,** in the way of ADR-042: one memory capability for the registers and
   one for memory that the device reads and writes. That is 8 MiB, enough for 1920 x 1080, or 4 MiB when there is no
   free block of 8 MiB.
3. **`init` passes both to `display_broker`,** with the operations `ProvideGpu` and `ProvideGpuMemory`, because a message
   carries one capability. `init` keeps its capabilities, so the memory is never used for anything else.
4. **The driver is a part of the display broker,** `core/drivers/display/virtio_gpu/virtio_gpu_queue.c`. The broker is
   the only program that draws to the screen, so a program of its own would add a message to each picture and protect
   nothing.
5. **The broker sends only what has changed.** It draws as before and remembers the rectangle around the changes. When
   the GPU has finished the last part, it gets the next one. The broker never waits for the GPU while it runs.
6. **The GPU says the size.** A size that does not fit in the memory gives 1024 x 768.

# Trust

A GPU can read and write any physical memory, and whoever writes its registers decides where. There is no IOMMU driver, so
**on a machine with a virtio GPU `display_broker` is as trusted as the kernel**, like `input_service` since ADR-042. On
all other machines it still has only the memory of the screen. Programs with a window get nothing new.

The driver checks the offsets of the registers, the size, and each answer. A GPU that gives a wrong answer, or none for
two seconds, is not used again. The log then says `DISPLAY_BROKER: GPU_LOST`, the picture stands still and the programs
go on. Only the start waits for answers, and each wait ends after two seconds.

# Consequences

- `tools/test/qemu_gui_smoke.py --virtio-gpu` replaces the display of each GUI target. No target file is needed.
- `INIT: GPU_GIVEN_TO_BROKER` stands in the log instead of `INIT: SCREEN_GIVEN_TO_BROKER`.
- The boot screen of the kernel is not visible, because the kernel cannot draw there. The first picture is the shell.
- Where the boot loader or the kernel has a screen in memory, nothing changes, also when there is a virtio GPU beside it.

# Limits

- One display, and no 3D, no hardware cursor and no change of the size after the start.
- Only virtio 1 on PCI. Boards whose devices do not see the caches of the CPU need cache maintenance first.
- The GPU is not taken back from a broker that crashed. The screen works again after a restart.
- There is still no driver for a display controller of a real board.
- The older driver in the kernel, `virtio_gpu.c` in the same directory, stays off. Nothing uses it.

# Alternatives

- **The driver in the kernel.** Rejected: the kernel has mechanisms only.
- **A new target file for each architecture.** Rejected: it would build the same images again to change one device.
