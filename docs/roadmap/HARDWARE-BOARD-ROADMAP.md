---
title: Bharat-OS Hardware Board Support Roadmap
status: Proposed
owner: Platform & BSP Working Group
last_updated: 2026-12-28
tags:
  - roadmap
  - boards
  - bsp
  - embedded
  - hardware
see_also:
  - MASTER-PLATFORM-ROADMAP.md
  - DRIVER-ROADMAP.md
  - PRODUCT-DELIVERY-ROADMAP.md
  - ../../BUILD.md
---

# Board Support and Hardware Enablement Roadmap

Bharat-OS already includes declarative board manifest validation (`platform/boards/`), templated linker script generation (`tools/board/`), MMIO collision checks, unified board catalogue and pack compatibility (`nirmaan board`, `nirmaan pack`), product-oriented build/manifest verification (`nirmaan product`), and QEMU/Renode simulation runners. This roadmap expands that foundation into a complete physical hardware enablement system without scattering board-specific constants in the kernel.

> **Prioritization Rule**: Qualify **one physical ARM64 board** and **one physical 32-bit embedded board** end-to-end before expanding the physical hardware matrix broadly.

---

## 1. Reference Board Candidates

> These are **candidate reference boards** for the enablement programme, not a claim that Bharat-OS currently boots on every listed physical board.

| Target Board / Family | Architecture | Initial Use |
|---|---|---|
| QEMU PC / Q35 | `x86_64` | Desktop, server, networking |
| QEMU ARM Virt | `ARM64` | Mobile, AI, industrial |
| QEMU RISC-V Virt | `RISC-V 32/64` | Architecture and embedded testing |
| Cortex-R52 MPS3 simulation | `ARM32` | Mixed-criticality RT (MPU) |
| STM32F407 Discovery | `ARM Cortex-M4` | Small embedded & RT demonstrations |
| HiFive1 Rev B | `RISC-V 32` | Small embedded devices |
| STM32H7 / Nucleo family | `ARM32` | Industrial controller, drone |
| NXP i.MX RT family | `ARM32` | Embedded GUI, industrial control |
| Raspberry Pi 4 / 5 | `ARM64` | Desktop, edge, robotics |
| PinePhone | `ARM64` | Native mobile |
| BeaglePlay | `ARM64` | Industrial and gateway |
| VisionFive 2 | `RISC-V 64` | RISC-V desktop and edge |
| NVIDIA Jetson Orin family | `ARM64` | AI robotics and computer vision |
| x86 mini-PC | `x86_64` | Router, desktop, industrial computer |
| x86 server | `x86_64` | Hypervisor and data centre |

---

## 2. Machine-Readable Board Definition Requirements

Every board manifest under `platform/boards/` must declare:
1. CPU architecture, features, and online CPU topology.
2. Physical memory regions and reserved zones.
3. Flash layout and persistent partitions.
4. Device MMIO address ranges (checked for collisions pre-build).
5. Interrupt controller, timer, and clock tree.
6. GPIO and pin multiplexing tables.
7. DMA controllers, cache, and coherency characteristics.
8. Boot protocol and Device Tree / ACPI configuration.
9. Storage devices and firmware dependencies.
10. Supported image, flashing, and simulator (QEMU/Renode) bindings.

---

## 3. Board Enablement Work Packages

| Work Package | Development Scope |
|---|---|
| `BH-BSP-001` | Unified board capability schema |
| `BH-BSP-002` | Memory map and linker configuration generation |
| `BH-BSP-003` | Device Tree and ACPI runtime discovery integration |
| `BH-BSP-004` | Clock, reset, and pin-control abstractions |
| `BH-BSP-005` | Board-specific driver binding |
| `BH-BSP-006` | QEMU / Renode board qualification |
| `BH-BSP-007` | Hardware bring-up self-test application |
| `BH-BSP-008` | Physical board boot and peripheral validation |
| `BH-BSP-009` | Firmware dependency registry |
| `BH-BSP-010` | Hardware compatibility and qualification database |
