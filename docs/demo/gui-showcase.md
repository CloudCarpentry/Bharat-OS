---
title: "Bharat-OS GUI Shell Demo"
status: "experimental"
owner: "Experience Working Group"
last_updated: "2026-12-26"
tags: [gui, shell, qemu]
see_also:
  - "docs/architecture/display_subsystem.md"
  - "docs/architecture/boot/boot_display_architecture.md"
---

# Bharat-OS GUI Shell Demo (DEMO-P0-001)

The first GUI shell turns the existing LVGL path into an operating-system-shaped
demo. It deliberately remains an experience-layer application: the kernel exports
mechanisms and capabilities, display and input adapters connect those mechanisms to
LVGL, and the shell owns navigation, presentation, and device-label policy.

The screens, layouts and data of the shell are described in [the shell guide](../gui/gui_shell_demo.md). This page
is about running it in QEMU.

## QEMU demo target

Build, package, and run the dedicated 512 MiB x86_64 graphical target using the Nirmaan Developer CLI:

```bash
# Using Nirmaan (Recommended):
.\nirmaan.ps1 build --target-yaml delivery/targets/qemu/x86_64_showcase_gui.yaml --smoke
.\nirmaan.ps1 run --target-yaml delivery/targets/qemu/x86_64_showcase_gui.yaml --interactive

# Or using tools/build directly:
./tools/build.sh all --target-yaml delivery/targets/qemu/x86_64_showcase_gui.yaml --smoke
python3 tools/build.py run --target-yaml delivery/targets/qemu/x86_64_showcase_gui.yaml
```

Expected serial milestones include `[gui] display-ready width=<w> height=<h>`
and `[gui] first-frame-presented`. To prove pixels rather than only control-flow
progress, run the visual gate:

```bash
python3 tools/test/qemu_gui_smoke.py \
  --target delivery/targets/qemu/x86_64_showcase_gui.yaml
```

The harness takes a picture of the splash screen and one of Home, and rejects blank pictures and two equal ones.
`--target` takes every graphical QEMU target. `--input` also presses Tab and clicks the System tile, and requires a
visible answer to both. On the desktop targets it first opens three programs from the menu, and uses them with the mouse, the keyboard and, where
the target has a touch screen, with fingers: it moves them, types, turns the wheel, opens a menu, changes the window
with Alt+Tab, writes with the keyboard on the screen, zooms and turns a picture, and lets one program crash.
Then it starts a closed program again, hides and shows its window with the taskbar, and changes the theme. Last
it opens the system monitor, checks its values, and types three commands in the terminal.

The harness retains the QMP screenshot and serial/QEMU logs under
`build/x86_64-dev/artifacts/gui-smoke/`. It fails when the captured dimensions
disagree with the broker-queried mode or when scanout is blank/uniform.

## Boundaries and limitations

- The showcase draws through the display broker, see
  [ADR-041](../adr/ADR-041-user-space-screen-ownership.md).
  Programs have windows, see [ADR-043](../adr/ADR-043-windows-of-several-programs.md). They cannot change their size.
  The user starts them from the taskbar, see [ADR-045](../adr/ADR-045-taskbar-programs-and-gui-levels.md).
- Mouse and keyboard need virtio devices on PCI (`virtio-keyboard-pci`, and `virtio-tablet-pci` or
  `virtio-mouse-pci`), see [ADR-042](../adr/ADR-042-user-space-input-devices.md). Touch needs
  `virtio-multitouch-pci`, see [ADR-044](../adr/ADR-044-touch-and-advanced-input.md).
- The values in the guest are real, see [ADR-046](../adr/ADR-046-read-only-system-information.md). The shell writes
  "Not available" for what nobody reports, such as a battery.
