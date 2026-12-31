---
title: AI, ML & Heterogeneous Compute Roadmap
status: Proposed
owner: AI & Accelerator Working Group
last_updated: 2026-12-28
tags:
  - roadmap
  - ai
  - ml
  - hmem
  - accelerators
see_also:
  - ../MASTER-PLATFORM-ROADMAP.md
  - ../HMEM-PRODUCTION-ROADMAP.md
  - ../CORE-KERNEL-ROADMAP.md
---

# AI, ML and Heterogeneous Computing Roadmap

Bharat-OS provides a deterministic, capability-secured execution platform for AI workloads without embedding ML frameworks inside the kernel.

---

## 1. Kernel vs. Userland Separation
- **Kernel mechanisms**: SIMD/vector state (`BH-KRN-009`), HMEM zero-copy shared buffers (`BH-KRN-006`), DMA/IOMMU isolation (`BH-KRN-005`), memory pinning, accelerator queues/notifications, CPU/accelerator scheduling, power/thermal hooks, and topology discovery.
- **Userland & SDK**: Math/tensor primitives, `accelmgr` runtime backends, ONNX Runtime, `llama.cpp`, and model signing/registry.

---

## 2. Userland & SDK Work Packages

| Work Package | Development Scope |
|---|---|
| `BH-AI-001` | CPU and accelerator capability discovery |
| `BH-AI-002` | Optimized math, matrix, and tensor primitives |
| `BH-AI-003` | Accelerator Manager (`accelmgr`) runtime backend |
| `BH-AI-004` | Shared CPU / GPU / NPU buffer ownership |
| `BH-AI-005` | CPU inference backend |
| `BH-AI-006` | ONNX Runtime integration |
| `BH-AI-007` | `llama.cpp` integration |
| `BH-AI-008` | OpenCL / Vulkan compute backend where hardware supports it |
| `BH-AI-009` | Camera-to-inference zero-copy pipeline |
| `BH-AI-010` | AI inference service and SDK |
| `BH-AI-011` | Model package registry and signed model loading |
| `BH-AI-012` | Multi-tenant accelerator resource management |

---

## 3. First Milestone & Proposed Packs
- **First Demonstration**: Run a small native AI inference model on CPU (`BH-AI-005`), then benchmark the identical model across Native Bharat-OS, Bharat-OS Linux Personality, and Actual Linux before adding vendor GPU/NPU backends.
- **Proposed Packs**: `ai_compute/edge_inference`, `ai_compute/vision`, `ai_compute/local_llm`, `ai_compute/workstation`, `ai_compute/inference_server`, `ai_compute/node`.

## Compute capability tiers

![H0–H4](../../assets/architecture/heterogeneous-compute-tiers.svg)

Use the [heterogeneous compute architecture](../../architecture/compute/heterogeneous-compute-architecture.md) to select qualified components rather than assume every platform includes an NPU. The first physical accelerator milestone is a checked job with isolated buffers, completion, error recovery and comparison to a CPU backend. Larger multi-device and server products depend on that evidence.
