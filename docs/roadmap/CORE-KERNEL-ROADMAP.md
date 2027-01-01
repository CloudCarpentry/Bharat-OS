---
title: Bharat-OS Core Kernel Platform Roadmap
status: Proposed
owner: Kernel Working Group
last_updated: 2026-12-28
tags:
  - roadmap
  - kernel
  - scheduler
  - mixed-criticality
  - virtualization
see_also:
  - MASTER-PLATFORM-ROADMAP.md
  - ../../ROADMAP.md
  - ../architecture/kernel/scheduler/roadmap.md
  - ../architecture/kernel/smp-performance-baseline.md
---

# Core Kernel Development Roadmap

Common microkernel mechanisms are implemented **once** in `core/kernel/`, `core/arch/`, and `core/hal/` and reused across all industry capability packs. Policy remains strictly in `core/services/`.

---

## 1. Shared Kernel Work Packages

| Work Package | Development Scope | Priority | Industries Benefiting |
|---|---|---|---|
| `BH-KRN-001` | Scheduler correctness, RT admission, and CPU reservations | P0 | Automotive, drones, robotics, industrial |
| `BH-KRN-002` | CPU affinity, processor isolation, and mixed-criticality scheduling | P0 | All |
| `BH-KRN-003` | Copy-on-write, efficient page faults, and process lifecycle | P0 | Desktop, Linux, Android, server |
| `BH-KRN-004` | Bounded interrupt handling and IRQ affinity | P0 | Robotics, networking, RAN |
| `BH-KRN-005` | DMA, IOMMU, memory pinning, and device isolation | P0 | AI, networking, storage, virtualization |
| `BH-KRN-006` | HMEM and zero-copy shared buffers | P1 | AI, graphics, robotics, multimedia |
| `BH-KRN-007` | High-resolution timers and deterministic event delivery | P0 | Industrial, drone, telecom |
| `BH-KRN-008` | Secure boot hooks and hardware trust integration | P1 | All production products |
| `BH-KRN-009` | SIMD/vector/FPU state management and architecture acceleration | P1 | AI, multimedia, robotics |
| `BH-KRN-010` | Power states, DVFS, idle, and thermal-control hooks | P1 | Mobile, TV, drones, edge |
| `BH-KRN-011` | Hardware virtualization mechanisms (VT-x/AMD-V, ARM EL2, RV H-ext) | P2 | Data centre, automotive domain controllers |
| `BH-KRN-012` | NUMA and heterogeneous processor topology | P2 | Data centre, AI compute |
| `BH-KRN-013` | ECC error handling and hardware fault containment | P1 | Automotive, industrial, server |
| `BH-KRN-014` | Low-overhead tracing and performance counters | P1 | All |
| `BH-KRN-015` | Resource budgets for memory, CPU, IPC, and devices | P0 | All |

---

## 2. Mixed-Criticality Scheduler Architecture (`BH-KRN-001` / `BH-KRN-002`)

Different workloads running on the same SoC have fundamentally different scheduling requirements:

| Program Class | Required Behaviour |
|---|---|
| Drone flight control | Predictable hard deadlines |
| Industrial motor control | Very low jitter |
| Desktop application | Responsiveness and fairness |
| AI inference | Compute throughput |
| RAN signal processing | Predictable high-throughput execution |
| Hypervisor vCPU | Reserved capacity and isolation |
| Background telemetry | Low priority and power efficiency |

### Capability-Authorized Scheduling Policy
Launchers and system management services express scheduling constraints via capability-mediated policy:
- Allowed CPU set and hard affinity; preferred CPUs and soft affinity.
- Real-time priority, execution budget, period, and deadline requirements.
- Migration permissions, processor reservation/isolation, and IRQ affinity.
- Budget overrun response and power/performance hints.

### Example: 8-Core Mixed-Criticality Robot Controller

![Mixed-Criticality Robot Controller 8-Core Partitioning](../assets/architecture/mixed-criticality-scheduler.svg)

<details>
<summary>Mermaid diagram (text fallback)</summary>

```mermaid
flowchart TB
  subgraph RT["Reserved Real-Time Processors (RT)"]
    C0["CPU 0: Motor control"]
    C1["CPU 1: Motion control"]
    C2["CPU 2: Sensor fusion"]
    C3["CPU 3: Safety monitor"]
  end
  subgraph GP["General-Purpose Processors (GP)"]
    C4["CPU 4: AI vision"]
    C5["CPU 5: AI vision"]
    C6["CPU 6: Navigation"]
    C7["CPU 7: GUI & network"]
  end
  RT ---|"Strict CPU, IRQ, memory & DMA isolation"| GP
```

</details>

Bharat-OS prevents background GP workloads from consuming CPU capacity reserved for critical RT control tasks. Interrupts, shared locks, memory bandwidth, and DMA interference must be bounded alongside CPU scheduling.

## 3. Timing and deterministic delivery (BH-KRN-007)

![Deadline engine](../assets/architecture/timing/per-core-deadline-engine.svg)

See [timing production roadmap](TIME-PRODUCTION-ROADMAP.md) for the P0 conversion/clock validation, per-core queue, hardware comparator, scheduler integration and qualification work. The proposal preserves memory-profile and GP/RT/MIX selection; a hardware counter with ns representation does not establish ns scheduling or hard RT.
