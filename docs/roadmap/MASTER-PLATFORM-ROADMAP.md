---
title: Bharat-OS Multi-Industry Platform Development Roadmap
status: Proposed
owner: Architecture & Platform Working Group
last_updated: 2026-12-28
tags:
  - roadmap
  - platform
  - architecture
  - capability-packs
  - multi-industry
see_also:
  - ../../ROADMAP.md
  - CORE-KERNEL-ROADMAP.md
  - CORE-SERVICES-ROADMAP.md
  - DRIVER-ROADMAP.md
  - HARDWARE-BOARD-ROADMAP.md
  - PRODUCT-DELIVERY-ROADMAP.md
  - ../architecture/hardware-capability-packs.md
  - ../architecture/device-profiles-and-use-cases.md
---

# Bharat-OS — Multi-Industry Platform Development Roadmap

Bharat-OS is designed as a **single composable operating system platform**, not separate OS forks for desktops, automobiles, robots, drones, smartphones, telecom equipment, and data centres.

The same microkernel runs across:
- A resource-constrained battery management controller (MPU, RT).
- A real-time industrial robot controller (mixed-criticality RT + GP).
- A smartphone with a native Bharat-OS UI and optional Android compatibility.
- An AI-enabled desktop or edge computer.
- A network router or telecom RAN node.
- A data centre hypervisor hosting multiple guest virtual machines.

Each product includes **only** the kernel facilities, drivers, services, libraries, protocols, and applications declared in its capability pack. An industrial battery controller must never pull in Android, GUI, GPU, or hypervisor code simply because Bharat-OS supports those elsewhere.

> **Evidence Honesty Notice**: This document is a **proposed multi-industry platform programme**. Machine-readable current implementation maturity remains governed by [`interface/contracts/implementation_maturity.json`](../../interface/contracts/implementation_maturity.json), and active P0/P1/P2 convergence work is tracked in the root [`ROADMAP.md`](../../ROADMAP.md). Work-package IDs (`BH-KRN-*`, `BH-IND-*`, etc.) and M1–M12 timelines below are planning proposals, not delivery commitments or claims of physical hardware certification.

---

## 1. Current Position of Bharat-OS

| Area | Current Position |
|---|---|
| **Native kernel** | Working across five architecture families (`x86_64`, `ARM64`, `ARM32`, `RISC-V 64`, `RISC-V 32`) in QEMU emulation |
| **SMP** | Implemented and exercised across 4-CPU / 2-CPU QEMU targets; further production qualification required |
| **Memory protection** | Full MMU, MMU-Lite, and MPU/PMP configurations |
| **Native desktop GUI** | Working windowed desktop and basic applications in QEMU |
| **Native mobile GUI** | Mobile-specific targets and simulated device services |
| **Linux personality** | Processes, threads, `fork`, `exec`, `wait`, pipes, futexes, and signals; incomplete filesystem, COW, and dynamic application support |
| **Android personality** | Partial compatibility implementation; Binder and syscall coverage incomplete |
| **Windows personality** | Partial implementation |
| **Industrial devices** | Simulated monitoring, conveyor, and Modbus/energy-meter demonstrations |
| **Hardware board support** | Declarative board manifests, linker generation, Renode, and QEMU infrastructure |
| **Industry capability packs** | Manifest format, component registry, and resolver implemented (`tools/pack_resolver/`) |
| **Device management** | Partial |
| **Persistent filesystem** | Partial |
| **Accelerator management** | Partial |
| **Real-time guaranteed execution** | Still requires RT admission, budget enforcement, and qualification |
| **Hypervisor** | Requires dedicated virtualization implementation and qualification programme |
| **Physical hardware certification** | Not established by QEMU emulation results |

**Canonical Repository Authorities**:
- [Hardware Capability Pack Architecture](../architecture/hardware-capability-packs.md)
- [Device Profiles and Use Cases](../architecture/device-profiles-and-use-cases.md)
- [Implementation Maturity Registry](../../interface/contracts/implementation_maturity.json)
- [Component Registry](../../delivery/packs/components.yaml)
- [Service Catalogue](../../interface/contracts/services_catalog.yaml)
- [Build and Deployment Guide](../../BUILD.md)

---

## 2. Target Architecture: One Kernel, Many Products

![Bharat-OS Target Architecture: One Kernel, Many Products](../assets/architecture/platform-architecture.svg)

<details>
<summary>Mermaid diagram (text fallback)</summary>

```mermaid
flowchart TB
  subgraph P["Product & Application Layer"]
    P1["Desktop · Mobile · Industrial · Automotive"]
    P2["Drone · Robotics · AI Compute · Data Centre"]
    P3["Router · Telecom / RAN · Smart TV · IoT / Energy"]
  end
  PACK["Composable Capability Packs<br/>Applications · Protocols · Drivers · Resource Budgets · Security Policies"]
  PERS["Execution Personalities: Native | Linux | Android | Windows"]
  SVC["Reusable Services & Technology Stacks<br/>Graphics & Media · Networking · Storage · Device Mgmt · AI & Accel · Security · Industrial Control · Telephony · Virtual Machines"]
  KRN["Bharat Microkernel<br/>RT/GP/MIX Scheduler · Capabilities & IPC · Memory Mgmt · SMP & Interrupts · Virtualization · Time & Sync · DMA & IOMMU · Resource Accounting · Fault Isolation"]
  HAL["HAL · BSP · Hardware Drivers (x86_64 | ARM64 | ARM32 | RISC-V 64 | RISC-V 32)"]
  NIRM["Nirmaan — Build & Delivery Platform<br/>Board selection · Pack resolution · Image creation · Installation · Verification · Publishing · OTA"]
  P --> PACK --> PERS --> SVC --> KRN --> HAL --> NIRM
```

</details>

**Architectural Rule**: Android, Linux, robotics, drone, AI, and automotive policy must stay strictly outside the native microkernel (`core/services/`, `core/personalities/`, `core/stacks/`).

---

## 3. Product Configuration Dimensions

Every Bharat-OS product is composed along ten orthogonal configuration dimensions:

| Dimension | Available or Proposed Selections |
|---|---|
| **CPU architecture** | `x86_64`, `ARM64`, `ARM32`, `RISC-V 64`, `RISC-V 32` |
| **Board** | QEMU, Renode, or physical board manifest |
| **Memory protection** | `MPU`, `MMU-Lite`, `Full MMU` |
| **Execution profile** | `RT`, `GP`, `MIX` |
| **Personality** | `Native`, `Linux`, `Android`, `Windows` |
| **Userspace runtime** | `Direct`, `Static`, `Light`, `Full` |
| **Industry pack** | Automotive, Industrial, AI, Robotics, Mobile, Drone, Cloud, Network, Telecom, Media, etc. |
| **Display** | Headless, Embedded GUI, Desktop, Mobile, TV |
| **Security policy** | Development, Hardened, Safety-oriented |
| **Delivery format** | Firmware, Flash image, SD image, ISO, VM image |

### Example Product Compositions

| Product | CPU | Memory | Scheduler | Personality |
|---|---|---|---|---|
| Battery controller | ARM32 | MPU | RT | Native |
| Small drone controller | RISC-V 32 | MPU | RT | Native |
| Industrial gateway | ARM64 | MMU-Lite | MIX | Native |
| Advanced robot | ARM64 | Full MMU | MIX | Native + Linux |
| Smartphone | ARM64 | Full MMU | MIX | Native + optional Android |
| AI inference appliance | ARM64 / x86_64 | Full MMU | MIX | Native + Linux |
| Smart TV | ARM64 | Full MMU | GP / MIX | Native + optional Android |
| Telecom RAN device | ARM64 / x86_64 | Full MMU | MIX | Native + Linux |
| Data centre server | x86_64 / ARM64 | Full MMU | GP / MIX | Native + virtualization |

*(These are recommended compositions, not artificial restrictions on architecture combinations.)*

---

## 4. Production Qualification Framework (`L0`–`L6`)

This maturity ladder complements [`interface/contracts/implementation_maturity.json`](../../interface/contracts/implementation_maturity.json) by tracking per-feature, per-board, and per-pack qualification evidence:

| Level | Meaning |
|---|---|
| **L0 — Planned** | Design and contract exist |
| **L1 — Implemented** | Source code exists and builds cleanly |
| **L2 — Host verified** | Unit and host integration tests pass |
| **L3 — Emulated** | Real Bharat-OS execution passes QEMU or Renode |
| **L4 — Hardware verified** | Tested and verified on an identified physical board |
| **L5 — System qualified** | Meets defined performance, isolation, and reliability budgets |
| **L6 — Production release** | Release signing, security review, SBOM, and domain assurance complete |

> **Fail-Closed Pack Rule**: A production pack must never resolve if any mandatory facility is `STUB`, `UNSUPPORTED`, or lacks required qualification evidence.

---

## 5. Master Development Sequence

![Bharat-OS Master Development Sequence (M1–M12)](../assets/roadmap/master-roadmap-timeline.svg)

<details>
<summary>Mermaid diagram (text fallback)</summary>

```mermaid
flowchart LR
  P1["Phase 1 (M1–4)<br/>Kernel + COW + Device Mgr<br/>FS + TCP/IP + Modbus<br/>Board Catalogue + Virtual BMS"]
  P2["Phase 2 (M4–7)<br/>Industrial Controller & Gateway<br/>Automotive BMS & Cluster<br/>Mobile Robot Sim + Native Mobile<br/>Router + CPU AI + First Physical Boards"]
  P3["Phase 3 (M7–10)<br/>Android Runtime + Accelerators<br/>Mixed-Criticality Robotics<br/>Hypervisor Prototype + Physical Modem<br/>Smart TV Multimedia"]
  P4["Phase 4 (M10–12+)<br/>Data Centre Hypervisor<br/>Autonomous Robots + Telecom RAN<br/>Automotive Domain Controller<br/>Signed OTA & Production Qualification"]
  P1 --> P2 --> P3 --> P4
```

</details>

### Phase Breakdown
- **Phase 1 — Common Foundations & Complete Demonstrations**: Scheduler & COW (in progress), Device Manager, persistent filesystem & storage, TCP/IP networking, Modbus integration, board catalogue & image tooling, native desktop/mobile GUI refinement, virtual BMS.
- **Phase 2 — First Complete Product Families**: Industrial controller & gateway, automotive BMS & instrument cluster, mobile robot simulation, native smartphone environment, network router, CPU-based AI inference appliance, first physical target boards (1 ARM64 + 1 32-bit embedded).
- **Phase 3 — Advanced Platform Capabilities**: Android application runtime, hardware accelerator integration, mixed-criticality robotics, advanced networking, hardware virtualization prototype, physical modem integration, Smart TV multimedia.
- **Phase 4 — Specialized Production Programmes**: Data centre hypervisor, advanced autonomous robots, telecom RAN, high-speed packet processing, automotive domain controller, industrial real-time qualification, signed release & OTA infrastructure.

---

## 6. Parallel Agent Ownership & Top 12 Independent Tasks

Assign independent contributors/agents at the **subsystem level** to avoid merge conflicts in core kernel structures (`sched/`, `cap/`, `mm/`, `linux/`):

| Rank | Task | Proposed Work Package | Target Area |
|---:|---|---|---|
| 1 | Board catalogue & product compatibility checker | `BH-DEL-001` | `tools/board/`, `tools/nirmaan/` |
| 2 | Complete industrial Modbus RTU/TCP integration | `BH-IND-001` / `002` | `core/stacks/modbus/`, `core/drivers/` |
| 3 | Persistent filesystem backend | `BH-FS-001` | `core/services/fs/` |
| 4 | MQTT protocol & industrial gateway integration | `BH-IND-003` | `core/stacks/`, `delivery/packs/industrial/` |
| 5 | Virtual CAN service & simulated vehicle bus | `BH-AUTO-001` / `002` | `core/drivers/can/`, `core/services/` |
| 6 | Native GUI file manager & settings UI | `BH-GUI-005` / `006` | `core/services/gui/` |
| 7 | Simulated battery management ECU | `BH-AUTO-007` | `delivery/packs/automotive/` |
| 8 | Multi-sensor robotic device simulation | `BH-ROB-001` | `core/drivers/`, `core/services/` |
| 9 | Image manifests & reproducible packaging | `BH-DEL-002` | `tools/build/`, `delivery/` |
| 10 | Network interface & socket qualification | `BH-NET-001` / `004` | `core/services/netmgr/` |
| 11 | Binder compatibility conformance test suite | `BH-AND-002` | `core/personalities/android/`, `quality/` |
| 12 | Native CPU AI inference demonstration | `BH-AI-005` | `core/services/accelmgr/`, `interface/sdk/` |

---

## 7. Strategic Product Priorities

1. **Priority 1 — Industrial & Embedded Edge OS**: Common protocols, sensors, actuators, RT scheduling, small RAM footprint.
2. **Priority 2 — Automotive & Intelligent Robotics**: Mixed-criticality execution, isolated control, capability-based resource management.
3. **Priority 3 — AI-Enabled Edge & Native Desktop**: Heterogeneous computing, low-overhead inference, Linux application compatibility.
4. **Priority 4 — Native Mobile & Android Ecosystem**: Sovereign native mobile UI with optional Android application compatibility.
5. **Long-Term Strategic — Data Centre Hypervisor & Telecom RAN**: High-performance networking, hardware isolation, virtualization, and accelerated signal processing.

---

## 8. Roadmap Index

### Core Platform Roadmaps
- [Core Kernel Roadmap](CORE-KERNEL-ROADMAP.md) (`BH-KRN-001`..`015`, mixed-criticality scheduler)
- [Core Services Roadmap](CORE-SERVICES-ROADMAP.md) (20 reusable userland system services)
- [Driver Roadmap](DRIVER-ROADMAP.md) (16 reusable driver families)
- [Hardware Board Roadmap](HARDWARE-BOARD-ROADMAP.md) (`BH-BSP-001`..`010`, reference boards)
- [Product Delivery & Nirmaan Roadmap](PRODUCT-DELIVERY-ROADMAP.md) (`BH-DEL-001`..`016`, image formats, pack structure)

- [Time and timer production roadmap](TIME-PRODUCTION-ROADMAP.md) — BH-KRN-007, clock quality, RTC/NTP/NTS/PTP, hardware-adaptive scheduling and physical qualification.

### Industry Vertical Roadmaps
- [Desktop, Mobile & AI Workstation](industries/desktop-mobile.md) (`BH-GUI-001`..`012`)
- [Android Compatibility](industries/android.md) (`BH-AND-001`..`012`)
- [Industrial & Industry 4.0](industries/industrial.md) (`BH-IND-001`..`010`)
- [Automotive, EV & ECU](industries/automotive.md) (`BH-AUTO-001`..`011`)
- [Drones & Unmanned Systems](industries/drone.md) (`BH-DRN-001`..`010`)
- [Robotics & Industrial Robotics](industries/robotics.md) (`BH-ROB-001`..`011`)
- [AI, ML & Heterogeneous Compute](industries/ai-compute.md) (`BH-AI-001`..`012`)
- [Cloud Hypervisor & Data Centre](industries/cloud-hypervisor.md) (`BH-HYP-001`..`015`)
- [Networking Devices](industries/networking.md) (`BH-NET-001`..`015`)
- [Telecom, Modem & RAN](industries/telecom-ran.md) (`BH-TEL-001`..`008`, `BH-RAN-001`..`010`)
- [Smart TV, Multimedia & Additional Sectors](industries/multimedia-tv.md) (`BH-TV-001`..`010`)

### Proposed Future Domain Agent Skills
As industry packs mature beyond L1/L2, add canonical domain skills under `.agents/skills/` for:
`bharat-os-product-packs`, `bharat-os-board-support`, `bharat-os-device-drivers`, `bharat-os-image-delivery`, `bharat-os-industrial`, `bharat-os-automotive`, `bharat-os-robotics`, `bharat-os-gui`, `bharat-os-android`, `bharat-os-ai-compute`, `bharat-os-virtualization`, `bharat-os-telecom`, and `bharat-os-qualification`.
