---
title: Bharat-OS Core Services Platform Roadmap
status: Proposed
owner: Services Working Group
last_updated: 2026-12-28
tags:
  - roadmap
  - services
  - userland
see_also:
  - MASTER-PLATFORM-ROADMAP.md
  - DRIVER-ROADMAP.md
  - ../../interface/contracts/services_catalog.yaml
---

# Core Services Development Roadmap

`core/services/`, `core/drivers/`, and `core/stacks/` represent the highest-leverage area for parallel multi-contributor development. Every service is an isolated, capability-mediated userland process rather than a kernel module.

---

## 1. Strategic Priority: The Four Foundational Services

Prioritize these four services first across all verticals:
1. **Persistent Storage & Filesystem** (`Storage Manager`, `Filesystem Service`)
2. **Networking** (`Network Manager`)
3. **Device Discovery & Binding** (`Device Manager`)
4. **Service Supervision & Recovery** (`Process Manager`, `Fault Manager`)

A single production-grade **Network Manager**, for example, simultaneously unlocks industrial MQTT gateways, network routers, AI inference servers, Android apps, Smart TVs, data centres, automotive Ethernet, and telecom infrastructure.

---

## 2. Shared System Services Catalogue

| Service | Primary Responsibility | Priority |
|---|---|---|
| **Process Manager** | Application lifecycle, supervision, restart, and resource policies | P0 |
| **VM Manager** | Memory mapping, application isolation, and memory objects | P0 |
| **Device Manager** | Device discovery, binding, hotplug, and ownership | P0 |
| **Storage Manager** | Block devices, volumes, and removable storage | P0 |
| **Filesystem Service** | Persistent files, directories, and access control | P0 |
| **Network Manager** | Interfaces, routing, and connection configuration | P0 |
| **Time Synchronization** | Monotonic clock, RTC, PTP, NTP, and hardware timestamps | P0 |
| **Fault Manager** | Crash monitoring, recovery, and controlled degradation | P0 |
| **Sensor Hub** | Sensor registration, timestamps, and measurements | P0 |
| **Actuator Manager** | Authorized and bounded actuator operations | P0 |
| **Security Manager** | Identity, keys, certificates, and attestation | P1 |
| **Power Manager** | CPU/device power, sleep, suspend, and thermal management | P1 |
| **Update Manager** | Signed updates, rollback, and recovery | P1 |
| **Accelerator Manager** | GPU, NPU, DSP, and FPGA resource management | P1 |
| **Media Service** | Audio/video encoding, decoding, and streaming | P1 |
| **Display Service** | Display surfaces, composition, and output | P1 |
| **Input Service** | Touch, keyboard, pointer, controller, and gestures | P1 |
| **Telephony Service** | SIM, modem, cellular, and call lifecycle | P1 |
| **Package & Application Manager** | Application installation, permissions, and updates | P1 |
| **VM Lifecycle Manager** | Virtual machine creation, configuration, and monitoring | P2 |

---

## 3. Architectural Constraints
- Every service interface must be backed by a capability-checked IPC contract registered in `interface/contracts/services_catalog.yaml`.
- Services that are excluded by a product capability pack (e.g., `Display Service` or `Telephony Service` on an industrial BMS) must not be compiled into or launched in that product image.

## 4. Time synchronization service

![Clock synchronization](../assets/architecture/timing/time-synchronization-plane.svg)

RTC, NTP/NTS, PTP, PPS/GNSS and civil-clock policy are planned composable providers; the kernel owns monotonic time. See [service design](../architecture/services/time-synchronization.md) and [timing roadmap](TIME-PRODUCTION-ROADMAP.md). Keep synchronization outside the privileged scheduler; unqualified or unavailable clocks explicitly report their state.
