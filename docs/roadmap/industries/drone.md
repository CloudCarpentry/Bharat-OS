---
title: Drones & Unmanned Systems Roadmap
status: Proposed
owner: Robotics & Embedded Working Group
last_updated: 2026-12-28
tags:
  - roadmap
  - drone
  - uas
  - real-time
  - mavlink
see_also:
  - ../MASTER-PLATFORM-ROADMAP.md
  - robotics.md
  - ../CORE-KERNEL-ROADMAP.md
---

# Drones and Unmanned Systems Roadmap

Bharat-OS targets two primary civilian unmanned-system configurations sharing the same sensor, actuator, and capability contracts:

| Feature | Small Drone | Advanced Autonomous Drone |
|---|---|---|
| **Processor** | `ARM32` / `RISC-V 32` | `ARM64` / `RISC-V 64` |
| **Memory** | `MPU` or `MMU-Lite` | `Full MMU` + isolated RT control |
| **Scheduler** | `RT` | `MIX` |
| **Personality** | Native | Native + optional Linux |
| **Main workload** | Flight and sensor control | Vision, mapping, and navigation |
| **GUI** | None | Optional ground-station interface |

> **Simulation Boundary**: Develop and validate civilian drone workloads first via Software-in-the-Loop (SITL) and Hardware-in-the-Loop (HITL) simulation. Never present an emulator demonstration as a flight-qualified OS.

---

## 1. Development Work Packages

| Work Package | Development Scope |
|---|---|
| `BH-DRN-001` | IMU, pressure sensor, magnetometer, and GNSS virtual-device interfaces |
| `BH-DRN-002` | Timestamped sensor acquisition and calibration |
| `BH-DRN-003` | PWM, servo, and motor-control abstraction |
| `BH-DRN-004` | Sensor-fusion library and simulated control-loop demonstration |
| `BH-DRN-005` | MAVLink telemetry integration |
| `BH-DRN-006` | Arming policy, watchdog, actuator authorization, and safe-state handling |
| `BH-DRN-007` | Software-in-the-loop (SITL) simulation |
| `BH-DRN-008` | Hardware-in-the-loop (HITL) testing |
| `BH-DRN-009` | Camera and optional AI perception pipeline |
| `BH-DRN-010` | Flight logging and post-flight diagnostics |

---

## 2. Proposed Capability Packs
`drone/flight_controller`, `drone/inspection`, `drone/agriculture`, `drone/autonomous`.
