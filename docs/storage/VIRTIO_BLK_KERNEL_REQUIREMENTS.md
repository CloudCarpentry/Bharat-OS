---
title: Kernel Requirements for User-Space VirtIO Block Devices
status: Draft
owner: Documentation Working Group
last_updated: 2026-04-25
tags:
  - docs
  - storage
see_also:
  - README.md
---
# Kernel Requirements for User-Space VirtIO Block Devices

**Status:** Proposal (modeled on [ADR-042](../adr/ADR-042-user-space-input-devices.md))
**Scope:** Documentation only — no kernel, `core/drivers/virtio/`, or ABI changes are included here.

## Context

`core/drivers/block/virtio_blk/` now provides a freestanding VirtIO MMIO v2 split virtqueue driver (`virtio_blk_queue.{h,c}`) and removes the invented 512 MB fallback capacity. It is tested against a simulated VirtIO-MMIO v2 device in `host_test_virtio_blk`.

A userland storage service (`storagemgr` or `filesystem`) cannot yet drive a real QEMU or board VirtIO block device because no kernel handoff mechanism grants it access to the device's registers or DMA memory.

## What Is Missing in the Kernel

Following the single-owner capability handoff pattern established for input devices in ADR-042:

1. **Device discovery without reading sectors**: During boot, the kernel enumerates VirtIO block devices (PCI or MMIO DT node), assigns BAR/MMIO addresses if unset, leaves interrupts disabled (or bound to a notification object), and records them in a single-handoff table.
2. **One-shot bootstrap capability transfer**: A bootstrap operation analogous to `BH_BOOTSTRAP_OP_TAKE_INPUT_DEVICE` (for example, `BH_BOOTSTRAP_OP_TAKE_BLOCK_DEVICE`) that hands out each block device once to the authorized storage service:
   - One device-memory capability (`CAP_MEMORY_FLAG_DEVICE`) covering the VirtIO register region.
   - One DMA-capable memory capability whose guest-physical address is returned so the driver can program `QueueDesc`, `QueueDriver`, and `QueueDevice` registers without raw kernel pointers.
3. **IOMMU confinement (required before lowering trust)**: Without an active IOMMU driver, any bus-mastering VirtIO block device can DMA to arbitrary physical memory, so the receiving storage service is effectively kernel-trusted. When an IOMMU driver exists, the kernel must restrict the device's DMA domain to the granted DMA buffer capability before handing out the register capability.
4. **Revocation / restart safety**: The bootstrap authority retains ownership of the DMA page capability so the memory is never recycled for another process if the storage service crashes or exits before device reset completes.
5. **Optional completion notification**: The split virtqueue driver currently supports polling (`bh_virtio_blk_poll_completions()`). High-throughput or low-power targets will later benefit from a capability-mediated IRQ event object.
6. **Stable block-device capability contract**: Once handed off, `filesystem` and `storagemgr` should only accept client requests accompanied by verified caller capabilities (no `dummy_cap` fallbacks).
