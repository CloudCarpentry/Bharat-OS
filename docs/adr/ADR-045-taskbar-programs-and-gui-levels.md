---
title: Taskbar, Programs on Request and GUI Levels
status: Accepted
owner: Documentation Working Group
last_updated: 2026-04-25
tags:
  - docs
  - adr
see_also:
  - ADR-035-tiered-display-and-kernel-zero-bloat-policy.md
  - ADR-043-windows-of-several-programs.md
  - ADR-044-touch-and-advanced-input.md
date: 2026-12-26
---
# Context

After ADR-043 every program with a window started with the system. A closed one came back only with the next start, a
window could not be hidden, and the theme of the shell did not reach the other windows. Also, not every device needs a
desktop: a server draws nothing, and a phone or a panel shows one program.

# Decision

1. **A target has a GUI level**, and its image contains only the programs of that level.

   | Level | For | Programs |
   |---|---|---|
   | `none` | Servers, sensors, controllers | none |
   | `single` | Phones, panels, kiosks | `display_broker`, `input_service` and the shell on the whole screen |
   | `windows` | Desktops | the same, a taskbar, and programs with windows |

   The field `gui_level` of a target chooses it. Without the field, a target with a boot screen gets `windows` on the
   desktop profile and `single` on the mobile one, and every other target gets `none`. A level that the build cannot
   have is an error. The table is `GUI_LEVELS` in `tools/build/service_graph.py`.
2. **The shell draws the taskbar and the menu, the broker keeps them in front.** They are a part of the picture of the
   desktop. With `SetDesktopFront` the shell names the height of the panel and the rectangle of the menu, and the
   broker shows these parts above all windows. A click there does not take the focus from the window that has it.
3. **Only the owner of the desktop window can use the other windows.** `QueryWindow` tells it title and state,
   `ControlWindow` brings one to the front, hides or closes it, and `SetTheme` chooses the colours. Every other program
   gets `PERMISSION_DENIED`. The shell does not get pixels, keys or the place of a window.
4. **A hidden window keeps running.** It gets no input and is not drawn. A click on its button in the taskbar shows it
   again. Alt+Tab passes it over.
5. **One theme for the whole screen.** The broker uses it for frames and for the keyboard on the screen, and tells
   every program with a window event. The LVGL adapter calls the program, which builds its screen again.
6. **`init` starts programs when the desktop asks.** The shell sends `BH_BOOTSTRAP_EVENT_START_PROGRAM` with the number
   of a program on the endpoint that `init` gave it for its start. `init` accepts it only from the desktop, only for
   programs that its manifest marks as `BOOT_CLASS_ON_REQUEST`, and once at a time. It takes requests after the checks
   of the boot, and the shell asks again until then.
7. **`init` takes back what an ended program had**, by the process manager, twice a second. If a program lost its
   window and still runs three seconds after the user asked for it again, `init` ends it and starts a new one.

# Security

- The shell cannot name a file or a right. It chooses from numbers that `init` knows, and each program gets the rights
  from the manifest of `init`, the same as before.
- The right to manage windows comes with the desktop window. `init` starts the shell before every other program, so no
  program can take that place first.
- No system call or kernel object was added.

# Consequences

- The desktop targets start with an empty desktop. Notes, Uptime and Pictures are in the menu "Programs", which also
  opens with the Super key.
- The boot contract of the desktop targets waits for `[gui] front panel=`, and no longer for the three windows.
- `tools/test/qemu_gui_smoke.py --input` starts each program with the mouse or the keys, hides and shows a window,
  starts a closed program again, and changes the theme.
- Industry packs can choose a GUI level by the same field.

# Limits

- Windows cannot change their size. There is one copy of each program and one desktop.
- The list of programs is a part of the build: three in the shell, `init` and the manifest. Nothing can be installed.
- `single` has no way to start a second program yet.
- Small screens of ADR-035 Tier 1 use `tiny_ui.c`. That works in the simulator, and no target boots with it yet, so it
  has no GUI level.
- The values for processor, memory and devices came later, see ADR-046.

# Alternatives

- **The taskbar as a program of its own.** Rejected: it would cost another megabyte and more messages, and gain nothing
  while the shell is the only owner of the desktop.
- **The shell gets the right to start programs from the process manager.** Rejected: a fault in the largest program of
  the system could then start anything. The request to `init` can only choose from a list.
- **`servicemgr` starts the programs.** Later: it does not run on these targets yet, and the request can move there.
