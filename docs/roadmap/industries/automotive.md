---
title: Automotive, EV & ECU Roadmap
status: Proposed
owner: Automotive Working Group
last_updated: 2026-12-28
tags:
  - roadmap
  - automotive
  - ev
  - ecu
  - can
  - bms
see_also:
  - ../MASTER-PLATFORM-ROADMAP.md
  - ../CORE-KERNEL-ROADMAP.md
  - ../../adr/ADR-012-can-subsystem-architecture.md
---

# Automobiles, EVs and ECU Devices Roadmap

Modern vehicles contain multiple distinct compute domains with different memory, timing, and isolation requirements — automotive is therefore modeled as a **family of composable packs**, not a single monolithic image.

> **Safety Assurance Disclaimer**: A real-time scheduler and MPU/PMP isolation do not by themselves establish automotive safety compliance (e.g., ISO 26262). Hazard analysis, physical hardware verification, and certification are separate qualification programmes. Begin with a **virtual Battery Management System (BMS)** and **native digital instrument cluster**.

---

## 1. Automotive Product Profiles

| Product | Primary Profile | Required Capabilities |
|---|---|---|
| Body control ECU | `MPU + RT` | GPIO, CAN, LIN, watchdog |
| Battery management (BMS) | `MPU + RT` | ADC, SPI, CAN, diagnostics |
| Vehicle gateway | `MMU-Lite + MIX` | CAN-FD, Ethernet, routing |
| Digital instrument cluster | `Full MMU + MIX` | Display, CAN, graphics |
| Infotainment | `Full MMU + GP/MIX` | Media, Bluetooth, optional Android |
| ADAS compute | `Full MMU + MIX` | Camera, AI, DMA, sensor fusion |
| Central vehicle computer | `Full MMU + MIX` | Isolation, IOMMU, virtualization |

---

## 2. Development Work Packages

| Work Package | Development Scope |
|---|---|
| `BH-AUTO-001` | Complete CAN / CAN-FD controller and service framework |
| `BH-AUTO-002` | Virtual CAN bus demonstration |
| `BH-AUTO-003` | LIN and Automotive Ethernet |
| `BH-AUTO-004` | UDS diagnostics and ISO-TP transport |
| `BH-AUTO-005` | SOME/IP and service discovery |
| `BH-AUTO-006` | Vehicle signal catalogue and capability authorization |
| `BH-AUTO-007` | Simulated battery management ECU |
| `BH-AUTO-008` | Native digital instrument cluster |
| `BH-AUTO-009` | Secure firmware update and recovery |
| `BH-AUTO-010` | Vehicle domain isolation and virtual ECUs |
| `BH-AUTO-011` | Timing, fault injection, and safety evidence tooling |

---

## 3. Proposed Capability Packs
`automotive/body_ecu`, `automotive/bms`, `automotive/gateway`, `automotive/cluster`, `automotive/infotainment`, `automotive/adas`, `automotive/domain_controller`.
