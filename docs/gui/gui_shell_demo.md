---
title: "DEMO-P0-001 \u2014 Bharat GUI Shell User Guide & Architecture"
status: Draft
owner: Team
last_updated: '2026-12-26'
tags:
- doc
see_also:
- none
---
# DEMO-P0-001 — Bharat GUI Shell User Guide & Architecture

## Overview

`experience/shell` is the graphical shell of Bharat-OS. It is an ordinary program library on top of LVGL: nothing
of it runs in the kernel. The guest program `experience/apps/gui_showcase` and the simulator use the same files.

## Run It

```bash
# On your computer, without the OS. See tools/ui_simulator/README.md
./nirmaan gui

# In QEMU
./nirmaan demo x86_64_desktop_gui
```

In QEMU the program `gui_showcase` draws the shell through the display broker, and the kernel draws nothing, see
[ADR-041](../adr/ADR-041-user-space-screen-ownership.md). The shell is the desktop below the windows of other
programs, see [ADR-043](../adr/ADR-043-windows-of-several-programs.md). Mouse and keyboard come from `input_service`, see
[ADR-042](../adr/ADR-042-user-space-input-devices.md).

| Input | What it does |
|---|---|
| Mouse or touch | Moves the pointer, opens a tile or a menu entry, drags a long screen |
| Wheel, or two fingers | Scrolls a long screen |
| Tab, Shift+Tab, arrow keys | Moves the focus |
| Enter, Space | Opens what has the focus |
| Escape, Backspace | Goes back |

Desktop targets also have a taskbar. Its button "Programs" opens a menu with Terminal, Monitor, Notes, Uptime and Pictures. Every open window
has a button in the taskbar, which brings it to the front, or hides it when it has the focus. Drag a title to move a
window, click the line in its title to hide it, and click the cross to close it. The menu starts a closed or crashed program again.
The keys go to the window whose title has the orange line, or to the shell after a click beside the windows. Notes takes text with the keys of a US keyboard.

| Input | What it does with windows |
|---|---|
| Super | Opens and closes the menu of programs. The arrow keys choose, Enter opens, Escape closes |
| Alt+Tab, Alt+Shift+Tab | Goes to another window, but not to a hidden one |
| Alt+F4 | Closes the window |
| Super+K | Shows or hides the keyboard on the screen. It also comes when a finger touches Notes |
| Right button, or a long press | Opens the menu of Notes |
| Two fingers, or the wheel | Zooms the picture in Pictures. Fingers can also turn it, and change the letters in Notes |

See [ADR-044](../adr/ADR-044-touch-and-advanced-input.md) and [ADR-045](../adr/ADR-045-taskbar-programs-and-gui-levels.md).

## GUI Levels

Not every device needs a desktop. The field `gui_level` of a target file chooses what its image contains:

| Level | For | What the user sees |
|---|---|---|
| `none` | Servers, sensors, controllers | Nothing. The console is the only output |
| `single` | Phones, panels, kiosks | The shell on the whole screen |
| `windows` | Desktops | The shell with a taskbar, and programs with windows |

A target with `BHARAT_BOOT_GUI` gets `windows` on the desktop profile without the field, and `single` on the profiles
mobile, edge and automotive_infotainment.
The programs of a level are not in the image of a lower one. How the shell looks is another question: it follows the size
of the display, see Layouts.

## Screens

| Screen | Content |
|---|---|
| Splash | Logo, name and the current boot step. Opens Home when the system is ready |
| Home | Greeting with Anku, processor, memory and battery, tiles for the other screens |
| System | Architecture, processors, memory, profile, build, time since the start |
| Devices | The device list with the state of each device |
| Diagnostics | The recorded boot events |
| Settings | The four themes, which are for all windows, and what the display is |
| Recovery | What failed in the start. Opens by itself after a failed start |

The tile Terminal opens the program where there are windows. Files has a tile, but no program yet, so it is switched off.

## Data

The shell invents nothing. A program gives it a provider with `bh_shell_set_provider()`, which says for each value
if it is known. The shell writes "Not available" for the rest, and shows the badge "Simulated data" when the
provider says so. In the guest the values come from the kernel through the service `system_info`, see
[ADR-046](../adr/ADR-046-read-only-system-information.md). The state of a device is "Found", because nobody reports yet
if a driver uses it. A battery is not known.

The program Monitor shows the load, the memory and the programs that run. Terminal answers these commands of the
system shell: `help`, `cpuinfo`, `meminfo`, `ps`, `device list`, `uptime`, `version`, `echo` and `clear`. The Up key
brings back the last line. Both only show, and can change nothing.

## Layouts

`shell_layout.c` chooses by the size of the display, not by product:

| Layout | Display | Navigation |
|---|---|---|
| Desktop | at least 1000 wide | Bar with names on the left |
| Panel | the rest, such as 800 x 480 | Bar with icons on the left |
| Car | at least twice as wide as high | Large bar on the left, for touch and knob |
| Phone | higher than wide | Bar at the bottom |
| Watch | less than 320 wide or high | None: tiles and Back. A round display gets wider margins |

In QEMU the monitor of the target chooses the size, see [ADR-047](../adr/ADR-047-displays-of-different-devices.md):

```bash
./nirmaan demo arm64_mobile_gui         # phone, 480 x 800
./nirmaan demo arm32_edge_gui           # operator panel, 800 x 480, 32 bit
./nirmaan demo arm64_infotainment_gui   # car, 1280 x 480

# Any other display, here a watch. The pictures are saved as home.ppm and after-click.ppm
python3 tools/test/qemu_gui_smoke.py --input --target delivery/targets/qemu/arm32_edge_gui.yaml --display 240 240

# The same panel with a virtio GPU instead of a display that is memory, see ADR-048
python3 tools/test/qemu_gui_smoke.py --input --target delivery/targets/qemu/arm32_edge_gui.yaml --virtio-gpu
```

Displays of ADR-035 Tier 1, such as 128 x 64 monochrome, use `core/stacks/ui/lcd/tiny_ui.c` and not LVGL.

## Write a Program with a Window

`experience/apps/uptime/main.c` is a small example. `bharat_lvgl_window_open("Title", width, height)` starts LVGL and
opens the window, `bharat_lvgl_window_set_group()` names what the keys can reach, and `bharat_lvgl_window_run()`
returns when the user has closed the window. `bharat_lvgl_window_set_events()` names the function that builds the screen
again when the theme changes. Give the program a number in `interface/include/bharat/uapi/bootstrap/service_launch.h`, and add it to
`core/services/core/init/init_manifest.c`, `interface/contracts/services_catalog.yaml`, `WINDOW_PROGRAMS` in
`tools/build/service_graph.py` and the menu in `experience/shell/shell_taskbar.c`.

## Files

| Path | Content |
|---|---|
| `experience/shell/bharat_shell.h` | Screens, navigation, provider |
| `experience/shell/shell_ui.c` | The screens |
| `experience/shell/shell_taskbar.c` | Taskbar and menu of programs |
| `experience/shell/shell_layout.c` | Layout for a display size |
| `experience/shell/shell_model.c` | Data from the provider |
| `core/lib/system_info/` | Asks for the values of the system, for the shell, the monitor and the terminal |
| `core/services/system/display_broker/windows.c` | Order, frames, focus and pointer of the windows |
| `core/services/system/display_broker/keyboard.c` | The keyboard on the screen |
| `core/stacks/ui/adapters/lvgl/src/lvgl_gestures.c` | Wheel, buttons and gestures for the programs |
| `core/stacks/ui/components/` | Cards, tiles, buttons, meters, badges |
| `core/stacks/ui/theme/` | The four themes, made from `delivery/assets/themes/` |
| `tools/ui_simulator/` | The simulator and its tests |

## Limits

- LVGL has a heap of 128 KB. The largest screen uses about 42 KB, and Diagnostics with a full boot log about 70 KB.
- A guest program may be at most 1 MiB. `gui_showcase` is close to that on x86_64 and ARM64.
