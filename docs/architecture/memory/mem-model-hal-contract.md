---
title: Memory Model HAL Contract
status: Draft
owner: Documentation Working Group
last_updated: 2026-04-25
tags:
  - docs
  - architecture
  - memory
see_also:
  - README.md
---
# Memory Model HAL Contract

## Overview
Standardizes how the kernel validates hardware memory capabilities against the selected system profile.

## HAL Capabilities
- `supports_mmu_full`
- `supports_mmu_lite`
- `supports_mpu_only`
- `supports_user_kernel_split`
- `supports_page_protection`
- `supports_execute_disable`

## Boot Validation
The kernel calls `mem_model_validate_hal_caps` early in the boot sequence. If the hardware does not support the required features of the selected memory model (e.g., MMU_FULL on an MPU system), the kernel fails closed with a panic.

An omitted selection is `MEM_MODEL_NONE` and is rejected. `MMU_FULL` describes
CPU virtual-memory semantics only; it does not imply DMA mapping or an IOMMU.
Those optional capabilities are published exclusively by HAL discovery and
validated separately against the selected profile contract.

## Flash/XIP Execution Model (MPU Targets)

On MPU-only embedded targets with executable Flash, immutable application `.text` and `.rodata` execute directly in place from Flash (`R+X` / `R`, never `W`), while only initialized `.data` (copied from Flash LMA to SRAM VMA), `.bss`, and the application stack occupy private SRAM (`R+W`, never `X`).

![Current MPU execution vs Proposed XIP execution](../../assets/architecture/memory/app-xip-vs-ram-execution.svg)

![Native Flash/XIP Application Loader Architecture](../../assets/architecture/memory/native-xip-loader-architecture.svg)


