---
title: Windows of Several Programs
status: Accepted
owner: Documentation Working Group
last_updated: 2026-04-25
tags:
  - docs
  - adr
see_also:
  - ADR-041-user-space-screen-ownership.md
  - ADR-042-user-space-input-devices.md
  - ADR-035-tiered-display-and-kernel-zero-bloat-policy.md
date: 2026-12-26
---
# Context

After ADR-041 and ADR-042 one program had the whole screen and all input. A desktop needs several programs on the
screen at the same time, and a program that crashes or hangs must not take the others with it.

# Decision

1. **The display broker is the window manager.** It keeps the pixels of every window, puts the picture together, and
   draws the frames, titles and the pointer. The kernel did not change for it.
2. **A program gets a window, not the display.** `CreateWindow` takes the place of the lease, whose operations now
   answer `ERR_OPCODE`. A program can have one window, and there can be eight. The first program that asks for
   `BH_WINDOW_FLAG_DESKTOP` gets the area below all windows. `init` starts the shell first, so that is the shell.
3. **A program sees only its own pixels.** It draws into the shared buffer of ADR-041, and `PresentRegion` copies the
   part to the memory of its window, which only the broker can read. The broker then draws the changed rows of the
   screen again, each one put together in memory first, so nothing flickers.
4. **The broker is the one reader of the input service.** It asks when `init` gives it the screen, before any
   program that could ask first has started. A key goes to the window with the focus, and the mouse to the window
   below the pointer. A program asks for its events with `NextWindowEvents`, and learns nothing about others: not
   their keys, and not where the pointer is outside of its window, except while it holds the button.
5. **The frame belongs to the user.** Moving, raising, focus and closing work without the program, so they also work
   while it hangs. After a click on the close button the program gets `BH_WINDOW_EVENT_CLOSE`. If its window is
   still there two seconds later, the broker removes it.
6. **An endpoint tells when a program has ended.** `CreateWindow` carries the send capability of an endpoint that the
   program keeps open. Four times a second the broker asks the kernel whether it still is. The kernel closes the
   endpoint when the program ends, however it does, and then the broker removes the window. Since ADR-049 the broker
   also sends to it when there are events.
7. **The process manager gives back what an ended program held.** Until now nobody asked the kernel for that, so the
   memory and endpoints of a crashed program stayed until the next start. It now looks ten times a second, and keeps
   its own record of the program for whoever asks how it ended.

# Consequences

- The desktop profile has two small programs, `experience/apps/notes` and `experience/apps/uptime`. Uptime
  has a button that makes it crash. Phones still show the shell alone.
- `tools/test/qemu_gui_smoke.py --input` types, moves, raises, crashes and closes them on QEMU, and compares pictures.
- The broker needs memory for each window: 4 bytes per pixel, so 3 MB for the desktop at 1024 x 768. It has it from
  several shared-memory objects, because one can be 256 KiB at most.
- The events of a window have the layout and the codes of the input stream. A full queue drops new events, and
  always has room for the release of a key that is down.
- When the broker removes the window of a program that hangs, it also takes the buffer. If the program goes on later
  and draws, the kernel stops it.

# Limits

- Windows cannot change their size. The taskbar, the start of programs and the theme of the frames came with
  [ADR-045](ADR-045-taskbar-programs-and-gui-levels.md).
- A program can choose any title. Nothing on the screen proves yet which program a window belongs to.
- Pictures are still copied by the processor, and there is no wait for the vertical blank.

# Alternatives

- **A compositor between the broker and the programs.** Rejected for now: every picture and every key would pass one
  more program, and the split brings nothing while there is one screen and no graphics hardware.
- **Programs draw their own frames.** Rejected: a program that hangs could not be moved or closed.
- **The program reports that it lives.** Rejected: a program that computes for a while would lose its window.
- **The broker asks the process manager about each program.** Rejected: it would need rights over programs, and the
  endpoint tells the same without any.
