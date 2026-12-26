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
`--target` takes every graphical QEMU target. `--input` also sends a Tab key and expects a change; it fails until
the guest has input.

The harness retains the QMP screenshot and serial/QEMU logs under
`build/x86_64-dev/artifacts/gui-smoke/`. It fails when the captured dimensions
disagree with the broker-queried mode or when scanout is blank/uniform.

## Boundaries and limitations

- The showcase draws through the display broker, see
  [ADR-041](../adr/ADR-041-user-space-screen-ownership.md). One program at a time can use the display.
- Mouse and keyboard do not work in the guest until the service runtime publishes `inputmgr` and owns the
  VirtIO-input path. The showcase looks for that service once a second and never reads devices itself.
- Runtime data is intentionally injected through a provider. The UI never reads
  kernel globals or driver internals.
- Only the time since the start is real in the guest. The shell writes "Not available" for the rest.
