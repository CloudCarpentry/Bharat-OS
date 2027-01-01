---
title: Cloud Hypervisor & Data Centre Roadmap
status: Proposed
owner: Virtualization & Cloud Working Group
last_updated: 2026-12-28
tags:
  - roadmap
  - hypervisor
  - virtualization
  - cloud
  - datacenter
see_also:
  - ../MASTER-PLATFORM-ROADMAP.md
  - ../CLOUD_BOOT_ROADMAP.md
  - ../CORE-KERNEL-ROADMAP.md
---

# Hypervisor and Data Centre Operating System Roadmap

Bharat-OS's capability model, per-core ownership, VM management, and HMEM provide a clean foundation, but **hardware virtualization requires a dedicated implementation and qualification workstream**.

![Bharat-OS Virtualization and Hypervisor Architecture](../../assets/architecture/hypervisor-architecture.svg)

<details>
<summary>Mermaid diagram (text fallback)</summary>

```mermaid
flowchart TB
  subgraph G["Guest Operating Systems"]
    G1["Linux Guest<br/>vCPUs & virtual devices"]
    G2["Bharat-OS Guest<br/>vCPUs & virtual devices"]
    G3["Other Guest OS<br/>vCPUs & virtual devices"]
  end
  VMM["Userspace Virtual Machine Monitor<br/>VirtIO · Guest lifecycle · Virtual disks · Virtual networking"]
  KRN["Bharat-OS Kernel Virtualization Mechanisms<br/>vCPU scheduling · Stage-2 memory translation · Interrupt injection · Isolation"]
  HW["Hardware Virtualization: Intel VT-x / AMD-V | ARM EL2 | RISC-V H Extension"]
  G --> VMM --> KRN --> HW
```

</details>

---

## 1. Execution Model Distinction

| Approach | What Runs |
|---|---|
| **Linux personality** | Unmodified Linux programs directly on the Bharat-OS kernel |
| **Container-style isolation** | Isolated applications sharing the Bharat-OS kernel |
| **Hardware hypervisor** | A complete guest operating system with its own kernel |

---

## 2. Development Work Packages

| Work Package | Development Scope |
|---|---|
| `BH-HYP-001` | Hardware virtualization feature discovery |
| `BH-HYP-002` | Virtual CPU (`vCPU`) objects and capability authority |
| `BH-HYP-003` | Guest physical memory and Stage-2 page tables |
| `BH-HYP-004` | Guest execution, VM exits, and exception handling |
| `BH-HYP-005` | Virtual interrupts and timers |
| `BH-HYP-006` | Minimal userspace Virtual Machine Monitor (VMM) |
| `BH-HYP-007` | Boot first guest OS |
| `BH-HYP-008` | VirtIO block, network, and console backends |
| `BH-HYP-009` | SMP guests and vCPU scheduling |
| `BH-HYP-010` | IOMMU and PCI device passthrough |
| `BH-HYP-011` | VM snapshots and recovery |
| `BH-HYP-012` | NUMA-aware memory placement |
| `BH-HYP-013` | SR-IOV and accelerator sharing |
| `BH-HYP-014` | VM live/cold migration |
| `BH-HYP-015` | Cluster management and administration SDK |

*(Start on one architecture with available hardware virtualization, then port progressively across x86_64, ARM64 EL2, and RISC-V H.)*

---

## 3. Proposed Capability Packs
`cloud/hypervisor`, `cloud/compute_node`, `cloud/storage_node`, `cloud/network_node`, `cloud/ai_compute_node`.
