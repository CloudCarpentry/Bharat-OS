---
title: Bharat-OS Heterogeneous Compute Architecture and Roadmap
status: Proposed
owner: Architecture Team
last_updated: 2026-12-31
tags:
  - architecture
  - compute
  - accelerator
  - ai
  - memory
see_also:
  - README.md
reviewers: Core Maintainers
version: 1.0
---
# Bharat-OS Heterogeneous Compute Architecture and Roadmap

Status: **proposed composition architecture**, building on partial kernel, SDK and device-service foundations. H0–H4 do not imply hardware readiness or new mandatory kernel options.

![Heterogeneous execution architecture](../../assets/architecture/heterogeneous-compute-stack.svg)

## Execution paths

CPU scalar, SIMD and DSP instructions run directly in a process through supported SDK dispatch. ISA detection must be paired with enabled and correctly saved user state; a compiler feature alone is insufficient. No per-instruction system call or accelerator manager IPC.

A discrete accelerator is different: a driver owns device programming, a service selects a qualified backend and admits jobs, and kernel mechanisms enforce capabilities, allowed memory ranges, DMA mappings, interrupts and isolation. HMEM owns logical buffers, not workload scheduling. Userland runtimes own algorithms and graph compilation; the kernel does not embed AI frameworks.

## Compositional capability tiers

![H0 to H4](../../assets/architecture/heterogeneous-compute-tiers.svg)

| Tier | Typical device | Target capability set | Resource policy |
|---|---|---|---|
| H0 Micro | MCU, tiny sensor | Scalar CPU, optional DSP, DMA, crypto | Static bounded pools; no mandatory manager or IOMMU |
| H1 Embedded | ECU, PLC, drone | CPU, DSP, fixed-function device engines | Reserved buffers, bounded queues and device ownership |
| H2 Edge | Mobile, gateway, AI edge | SMP, SIMD, GPU, NPU, ISP | HMEM sharing, device service, power and admission |
| H3 Advanced | Workstation, RAN, network | GPU, FPGA, NPU, high-speed NIC | Device protection, bandwidth and independent queues |
| H4 Server | AI cluster, hypervisor | NUMA, multi-GPU, DPU, virtual devices | Topology, quotas, IOMMU domains and tenant isolation |

Each tier is orthogonal to CPU ISA, MPU/MMU-Lite/Full MMU, GP/RT/MIX, and enabled personalities. Select available supported devices through board manifests and resolved packs; do not infer tier from bit width or install unsupported components. An H0 build need not allocate H2–H4 data structures.

## Mixed-criticality example

![Robot execution example](../../assets/architecture/heterogeneous-robot-scheduling.svg)

This is a target assignment, not a qualified safety design. Existing CPU affinity and RT budgets provide foundations. Device queue reservation, interrupt placement, DMA bounds, backpressure, fault propagation and measured worst-case latency must be independently validated. GP work must not silently consume resources reserved for RT work.

## HMEM and managed device jobs

![Memory fabric](../../assets/architecture/hmem-fabric.svg)

An HMEM object exposes separately authorized CPU and device mappings. The physical backing may be ordinary RAM today; future domains include local SRAM, VRAM, HBM and NUMA nodes. Mapping does not guarantee coherency or zero-copy, nor does a memory capability grant permission to submit work to a device.

![Data pipeline](../../assets/architecture/hmem-data-pipeline.svg)

Admission validates rights, quota, ranges, direction and backend features. A completion fence and explicit synchronization establish visibility. If sharing is unsupported, use an accounted bounded copy or refuse the submission. On device failure, revoke access, quiesce, invalidate and quarantine any buffer that cannot safely be reclaimed.

## Implementation boundary and next work

| Area | Existing foundation | Required before production |
|---|---|---|
| CPU instructions | Scalar execution and architecture-specific feature work | State isolation and migration/signal tests for optional SIMD/vector state |
| HMEM | CPU-backed SYSTEM/SHARED memory and capability/mapping contracts | Per-owner quota, mapping rollback, device-failure reclamation and domain backends |
| DMA / IOMMU | DMA maps and architecture-specific interfaces | Programmed translation and invalidation, fault tests, physical device isolation |
| Accelerator broker | Job and admission interfaces; host test backends | Real authorized device endpoint, completion, cancellation, reset and no fabricated success |
| Device memory | Early accelerator allocation interfaces | Backing lifetime, partial allocation rollback, quotas and placement |
| RT accelerator jobs | CPU-side budgets and affinity | Device reservation, bounded queues and independently measured timing |

Source entry points: [HMEM](../../../core/kernel/src/mm/hmem.c), [accelerator memory](../../../core/kernel/src/mm/accel/accel_mem.c), [accelerator broker](../../../core/services/device/accelmgr/accelmgr_broker.c). GPU/NPU hardware execution and full hardware-enforced device isolation are not demonstrated by these contracts.

## Acceptance sequence

1. Test CPU-backed allocation, ownership, accounting and lifetime on every supported memory profile; unsupported calls fail explicitly.
2. Validate one real DMA device with isolation or a documented statically bounded trusted-device path on MPU/PMP, including timeout and failure.
3. Execute and verify one real accelerator job with completion, cache coherency, bounds and reset; compare CPU fallback.
4. Add mixed-criticality admission, bandwidth/latency evidence, topology and multi-tenant isolation only where supported.
5. Qualify product packs on actual hardware with measured footprint and timing.

See [HMEM contract](BHCF-001-heterogeneous-memory.md), [HMEM production roadmap](../../roadmap/HMEM-PRODUCTION-ROADMAP.md) and [AI roadmap](../../roadmap/industries/ai-compute.md).
