---
title: GUI Product P0 Plan
status: Active
owner: UI and Display Working Group
last_updated: 2026-12-26
tags:
  - docs
  - gui
see_also:
  - README.md
---
# GUI product P0 plan

## Lane and evidence rule

This is a Demo/Product lane. It does not replace capability, service-runtime, or
kernel-correctness P0 work. A serial message proves only the state named by that
message; visual completion additionally requires a QEMU screenshot captured from
scanout. Generated screenshots and logs are CI artifacts and are not source files.

The display broker owns display enumeration, leases, surfaces, buffers, and
presentation. Applications render only into mappings granted for
compositor-owned buffers. They must not map physical scanout or call a platform
display backend directly. Every operation fails closed on nameservice, transport,
handle-generation, rights, mode, or presentation-status failure.

The shell also runs on the developer's computer, see
[`tools/ui_simulator`](../../tools/ui_simulator/README.md). Host simulation is not
evidence for any gate below: it proves layout, themes and navigation, not a boot
or a scanout.

## GUI-001 — x86_64 first-frame vertical slice

**Done.** The kernel gives the screen to user space once, `init` passes it to `display_broker`, and `gui_showcase`
draws the shell through the broker, see [ADR-041](../adr/ADR-041-user-space-screen-ownership.md). The kernel draws
nothing any more.

`gui_showcase` finds the broker through nameservice, reads the mode, opens the desktop window, and gets one shared buffer. It
writes `[gui] display-ready` once its window is open, and `[gui] first-frame-presented` after the
broker has copied the first picture to the screen.

Several programs have windows, and the window of a crashed program goes away, see
[ADR-043](../adr/ADR-043-windows-of-several-programs.md). The user starts them from a taskbar, and each kind of device
has a GUI level, see [ADR-045](../adr/ADR-045-taskbar-programs-and-gui-levels.md). A system monitor and a terminal show
real values, see [ADR-046](../adr/ADR-046-read-only-system-information.md). Phones, 32-bit panels and a car display
show the shell in their own size, see [ADR-047](../adr/ADR-047-displays-of-different-devices.md). The display can
also be a virtio GPU, see [ADR-048](../adr/ADR-048-user-space-virtio-gpu-driver.md).

## GUI-002 — QEMU visual smoke harness (done)

`tools/test/qemu_gui_smoke.py` uses the canonical target
`delivery/targets/qemu/x86_64_showcase_gui.yaml` as its default, and takes every graphical QEMU target. The gate 1 workflow runs it for `x86_64_desktop_gui`. The host unit
suite covers command construction, marker timeout and parsing, malformed PPM,
dimension mismatch, uniform and successful frames, and forced termination.

1. Validate and build exclusively from the target YAML.
2. Start QEMU with a serial log and a private QMP socket.
3. Wait with a bounded monotonic deadline for `[gui] display-ready` and
   `[gui] first-frame-presented`.
4. Issue QMP `screendump` for the splash screen and for Home, and parse the resulting PPM without optional image
   packages. The two pictures must differ.
5. Require the queried/captured dimensions to agree and reject blank or uniform
   frames using documented pixel-diversity thresholds.
6. Preserve the screenshot and serial log under the selected build artifact
   directory, shut QEMU down through QMP, and return a stable CI exit status.
7. Test command construction, timeout, malformed PPM, wrong dimensions, uniform
   frame, successful frame, and forced QEMU termination with host unit tests.

**Gate:** one command builds, boots, captures a non-uniform real scanout frame,
and exits successfully. A serial-only pass is forbidden.

## GUI-003 — input round trip (done)

The kernel gives the virtio input devices to `init` once, `init` passes them to `input_service`, and the shell asks
that service for events, see [ADR-042](../adr/ADR-042-user-space-input-devices.md). The shell shows a mouse pointer
after the first movement.

`tools/test/qemu_gui_smoke.py --input` boots, presses Tab, requires a small change of the picture, clicks the System
tile, and requires that its screen opens. Gate 1 runs it for `x86_64_desktop_gui`. It passes with a tablet (absolute
position) and with a mouse (movement only).

The wheel, all buttons, several fingers, shortcuts and a keyboard on the screen came later, see
[ADR-044](../adr/ADR-044-touch-and-advanced-input.md). Still open: PS/2 and USB, other keyboard layouts, and taking the
devices back from a service that crashed.

## GUI-004 — readiness-driven splash state machine (P1)

Implement the service-owned sequence `STATIC_BOOT_LOGO -> DISPLAY_READY ->
SPLASH_ANIMATION -> SHELL_READY -> HOME`. Display and shell readiness are events,
not delays. Decoration never blocks boot: early readiness shortens the transition,
while delayed readiness lets animation continue within a bounded loop. Target a
500–900 ms animation after graphics readiness and add early-ready, late-ready,
timeout, and degraded-display tests.

The shell part is implemented: the splash screen follows the boot events, stays
for 0.8 to 3 seconds, and opens the recovery screen after a failed start. The
host tests cover ready, failed and unreported starts. The guest does not send
boot events to the shell yet, so there the splash uses its longest time.

## GUI-005 — versioned brand asset pipeline (P1)

Adopt one reviewed SVG master plus symbol, horizontal, monochrome, dark/light,
and splash-safe variants. Record clear space, minimum size, typography, and
semantic theme tokens. Generate PNG/raw/C runtime assets in the build directory;
do not hand-maintain embedded byte arrays or commit generated output. Brand
review must verify monochrome recognition, licensing/provenance, and avoidance of
government-emblem confusion.

## GUI-006 — one UI path and architecture qualification (P1/P2)

`experience/shell` is the only shell, and the unused copy in `core/apps/ui_demo`
is gone. Still open:

Declare the shell/LVGL/display-broker path authoritative, migrate remaining
consumers, then quarantine or remove `experience/user/ui/fbui`. Add a layer/build
check preventing applications from selecting competing display authorities.
GUI-002 passes on x86_64, ARM64 and RISC-V64. Unsupported
targets fail explicitly rather than silently falling back to a shadow buffer.

## Delivery order

1. Done: GUI-001, the shell reaches the screen.
2. Done: GUI-002, a real picture from QEMU is the first product gate.
3. Done: GUI-003, a key and a click that change the picture are the second product gate.
4. Add GUI-004 and GUI-005 without weakening either gate.
5. Complete GUI-006 and then extend the proven harness per architecture.
