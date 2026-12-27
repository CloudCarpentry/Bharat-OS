---
title: User-Space Screen Ownership
status: Accepted
owner: Documentation Working Group
last_updated: 2026-04-25
tags:
  - docs
  - adr
see_also:
  - ADR-035-tiered-display-and-kernel-zero-bloat-policy.md
  - ADR-036-bootstrap-service-readiness.md
  - ADR-043-windows-of-several-programs.md
date: 2026-12-26
---
# Context

ADR-035 forbids drawing in the kernel. Until now the kernel drew the demo that QEMU showed all the same, because
no program in user space could reach the screen: the display broker had no pixels, and the memory that
`gui_showcase` drew into was never shown.

# Decision

1. **The kernel gives the screen away once.** `BH_BOOTSTRAP_OP_TAKE_DISPLAY` on the bootstrap capability returns a
   description of the screen (`bh_boot_display_t`) and one memory capability for exactly its pages, with the rights
   `MAP` and `DELEGATE`. A second call gets `BUSY`. The kernel refuses a screen that is not page aligned, or that
   shares its last page with normal memory. After it, the kernel stops writing its log to the screen.
2. **Memory of a device is mapped uncached.** The capability carries `CAP_MEMORY_FLAG_UNCACHED`. The flag follows it
   into every mapping, and a program cannot remove it.
3. **`init` passes the screen on, the display broker owns it.** `init` takes the screen and sends it to
   `display_broker` (`ProvideDisplay`, accepted once), and then starts the desktop. No other program gets a
   capability for the screen. `init` keeps its own capability, because closing it would end the mapping of the broker.
4. **Programs draw into a shared buffer.** A program opens a window (ADR-043, at first it leased the display), asks the broker for a buffer
   (`CreateBuffer`, at most 256 KiB, the largest memory object), draws a part of the picture into it, and calls
   `PresentRegion`. The broker checks window, buffer, rectangle and stride, copies the pixels, and only then answers.
5. **The desktop is optional.** The programs are packed, and `init` starts them, for the desktop and mobile
   profiles with `BHARAT_BOOT_GUI`. A failure is written to the log and does not stop the boot.

# Consequences

- The demo application and the drawing code for it are gone from the kernel, and with them the target
  `x86_64_input_showcase_gui`, which existed only for a demo in the kernel and did not link any more.
- Boot checks read `INIT: SCREEN_GIVEN_TO_BROKER`, `[gui] display-ready`, `[gui] first-frame-presented` and
  `UI_NATIVE: HOME_VISIBLE`. `tools/test/qemu_gui_smoke.py` checks the pixels.
- At first one program at a time could use the display. ADR-043 changed that. The surface operations of broker v2
  answer `ERR_OPCODE`.
- Every picture is copied once, and there is no wait for the vertical blank, so tearing is possible.
- A panic is written to the serial port only once the screen has been given away.

# Alternatives

- **Map the screen into every program.** Rejected: a program could draw over all others, and read their pixels.
- **A new system call.** Rejected: the bootstrap capability already limits who can ask, and the call is needed once.
- **Keep the drawing in the kernel until there is a compositor.** Rejected: it breaks ADR-035, and hides that the
  shell does not reach the screen.
