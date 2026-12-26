---
title: GUI Product P0 Plan
status: Active
owner: UI and Display Working Group
last_updated: 2026-12-26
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

`gui_showcase` finds the broker through nameservice, reads the mode, takes a lease, and gets one shared buffer. It
writes `[gui] display-ready` after the mode and the lease are checked, and `[gui] first-frame-presented` after the
broker has copied the first picture to the screen.

Still open: the lease of a crashed program is not taken back, and one program at a time can use the display.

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

## GUI-003 — input round trip (P0/P1, client and harness implemented)

Replace the zero-event showcase provider with the input-service client. Preserve
the driver -> input service -> LVGL adapter -> shell boundary; the application
must not read QEMU devices directly. Extend GUI-002 to inject a key or pointer
event through QMP, capture a second frame, and require a bounded visible change in
the intended HOME control. Add malformed, unauthorized, queue-full, stale-device,
and no-change tests.

**Gate:** boot -> frame -> injected input -> visibly changed frame, with before
and after artifacts.

The showcase now resolves the versioned `inputmgr` endpoint through nameservice
and drains a bounded, fixed-width event response over IPC; lookup, transport,
version, status, size, and count failures produce no events. The LVGL adapter
accepts only supported relative axes, the primary pointer button, and navigation
keys, and emits `[gui] input-observed` on the first accepted event. The QMP smoke
harness, with `--input`, sends a Tab press/release, waits for that guest marker, retains before and
after PPM files, and requires a configurable bounded pixel delta.

The end-to-end gate remains pending until the independently tracked input service
runtime owns and publishes the `inputmgr` endpoint and the x86_64 VirtIO input
driver routes its queue into that service. The application deliberately does not
fall back to direct device access or an in-process input queue when discovery
fails.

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
3. Deliver GUI-003 and make before/after interaction the second product gate.
4. Add GUI-004 and GUI-005 without weakening either gate.
5. Complete GUI-006 and then extend the proven harness per architecture.
