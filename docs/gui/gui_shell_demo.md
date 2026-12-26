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

**State of the QEMU targets:** the kernel still draws the picture that QEMU shows. The shell is built into the
guest, but its frames do not reach the QEMU display yet. A picture from the simulator is not a picture from QEMU.

## Screens

| Screen | Content |
|---|---|
| Splash | Logo, name and the current boot step. Opens Home when the system is ready |
| Home | Greeting with Anku, processor, memory and battery, tiles for the other screens |
| System | Architecture, processors, memory, profile, build, time since the start |
| Devices | The device list with the state of each device |
| Diagnostics | The recorded boot events |
| Settings | The four themes, and what the display is |
| Recovery | What failed in the start. Opens by itself after a failed start |

Files and Terminal have a tile, but no program yet, so their tiles are switched off.

## Data

The shell invents nothing. A program gives it a provider with `bh_shell_set_provider()`, which says for each value
if it is known. The shell writes "Not available" for the rest, and shows the badge "Simulated data" when the
provider says so. In the guest only the time since the start is known, because no service reports more yet.

## Layouts

`shell_layout.c` chooses by the size of the display, not by product:

| Layout | Display | Navigation |
|---|---|---|
| Desktop | at least 1000 wide | Bar with names on the left |
| Panel | the rest, such as 800 x 480 | Bar with icons on the left |
| Car | at least twice as wide as high | Large bar on the left, for touch and knob |
| Phone | higher than wide | Bar at the bottom |
| Watch | less than 320 wide or high | None: tiles and Back. A round display gets wider margins |

Displays of ADR-035 Tier 1, such as 128 x 64 monochrome, use `core/stacks/ui/lcd/tiny_ui.c` and not LVGL.

## Files

| Path | Content |
|---|---|
| `experience/shell/bharat_shell.h` | Screens, navigation, provider |
| `experience/shell/shell_ui.c` | The screens |
| `experience/shell/shell_layout.c` | Layout for a display size |
| `experience/shell/shell_model.c` | Data from the provider |
| `core/stacks/ui/components/` | Cards, tiles, buttons, meters, badges |
| `core/stacks/ui/theme/` | The four themes, made from `delivery/assets/themes/` |
| `tools/ui_simulator/` | The simulator and its tests |

## Limits

- LVGL has a heap of 128 KB. The largest screen uses about 41 KB, and Diagnostics with a full boot log about 70 KB.
- A guest program may be at most 1 MiB. `gui_showcase` is close to that on x86_64 and ARM64.
