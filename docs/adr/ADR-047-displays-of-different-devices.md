---
title: Displays of Different Devices
status: Accepted
owner: Documentation Working Group
last_updated: 2026-04-25
tags:
  - docs
  - adr
see_also:
  - ADR-035-tiered-display-and-kernel-zero-bloat-policy.md
  - ADR-041-user-space-screen-ownership.md
  - ADR-045-taskbar-programs-and-gui-levels.md
  - ADR-048-user-space-virtio-gpu-driver.md
date: 2026-12-27
---
# Context

The shell has layouts for a watch, a phone, a panel, a car and a desktop, but in QEMU every target showed 1024 x 768.
The kernel had that size in two copies of the same code, one for ARM64 and one for RISC-V 64. The 32-bit boards had no
display code, so the panels `arm32_edge_gui` and `riscv32_edge_gui` started without a picture, and
`arm64_desktop_smp_gui` did not start.

# Decision

1. **The monitor chooses the size.** The kernel reads the first detailed timing from the EDID of the monitor and sets
   this mode. A damaged EDID, or a size that does not fit in the memory of the display, gives 1024 x 768. There is no
   build option for the size: one image serves each display.
2. **One file for all boards with a device tree**, `core/platform/boards/qemu-virt-common/machine_display.c`, for ARM and
   RISC-V with 32 and 64 bits. It is in the kernel only with `BHARAT_BOOT_GUI`. It finds the display, gives it addresses
   and hands it over. It draws nothing.
3. **Panels and cars get the level `single`.** This is what `edge` and `automotive_infotainment` have when the target has a
   boot screen. The computer that controls a vehicle (`automotive_ecu`) and all RTOS profiles stay without a GUI.
4. **The targets in QEMU name the size of their product.**

   | Target | Device | Display | Level |
   |---|---|---|---|
   | `arm64_mobile_gui`, `riscv64_mobile_gui` and both `_android` targets | Phone | 480 x 800 | `single` |
   | `arm32_edge_gui`, `riscv32_edge_gui` | Operator panel, 32 bit | 800 x 480 | `single` |
   | `arm64_infotainment_gui` | Car | 1280 x 480 | `single` |
   | `*_desktop_gui`, `arm64_desktop_smp_gui`, `x86_64_showcase_gui` | Desktop | 1024 x 768 | `windows` |

# Security

- The kernel believes nothing of an EDID but a size, after it has checked the sum and the header. The size must fit in
  the memory that the display reported.
- The addresses of the display must be inside the PCI window from the device tree and outside every RAM region.
- The screen still leaves the kernel once, to `display_broker` (ADR-041). No system call was added.

# Consequences

- `tools/test/qemu_gui_smoke.py --display WIDTH HEIGHT` gives a target another monitor, for example 240 x 240 for a watch.
- `arm32_edge_gui` needs `highmem=off`. Without it QEMU puts the PCI configuration space above 4 GiB, where a 32-bit
  kernel cannot reach. The kernel then reports `BHARAT_DISPLAY:FAIL=ECAM_OUT_OF_REACH` and starts without a picture.

# Limits

- x86_64 gets its size from the boot loader, not from the EDID.
- The size is chosen once, at the start. A monitor that is connected later is not noticed.
- The detailed timing of an EDID ends at 4095 x 4095.
- There is no driver for the display controller of a real board. ADR-048 adds the virtio GPU.
- Displays of ADR-035 Tier 1, such as 128 x 64 monochrome, still work only in the simulator.
- `arm64_infotainment_gui` shows the shell in the layout for cars. It has no speed, navigation or other vehicle data.

# Alternatives

- **The size as a field of the target file.** Rejected: the image would fit one display, and the file and the display
  could disagree.
- **The display broker sets the mode.** Later: it needs the control registers of the display as a second capability, and
  the first picture must have a size before the broker runs.
