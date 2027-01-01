---
title: DMA and IOMMU Lifecycle Contract
status: Proposed
owner: Documentation Working Group
last_updated: 2026-12-29
tags:
  - docs
  - architecture
  - memory
see_also:
  - README.md
---
# DMA and IOMMU Lifecycle Contract

### Contract Status
- **Spec**: ✅ Documented and versioned
- **Implemented**: ✅ Core kernel lifecycle guardrails merged (`mm/dma`)
- **Validated**: 🚧 Software only: host tests with fault injection against a model of an IOMMU, and a boot test of the address allocator. No hardware IOMMU is programmed yet, see [Hardware backends](#hardware-backends)


## Overview
This document defines the strict lifecycle and ownership model for device memory access, ensuring safe, coherent, and isolated data transfers between hardware accelerators and system memory. This contract spans the `hal_dma`, `hal_iommu`, and kernel `mm/iommu` layers.

## Core Principles
- **Explicit Ownership:** Memory mapped for DMA is strictly owned by the device until unmapped or synchronized back to the CPU.
- **Coherency Awareness:** The system explicitly distinguishes between hardware-coherent devices and non-coherent devices. Cache maintenance operations are mandatory for non-coherent transfers.
- **IOMMU Isolation:** If an IOMMU is present (`HW_CAP_STATE_PRESENT` or higher in `bharat_hw_caps_t`), all DMA-capable devices must be bound to a protection domain. Direct physical bypass is forbidden unless explicitly permitted by policy.
- **Capability-Based Authorization:** All DMA and IOMMU lifecycle operations (mapping, unmapping, attaching) must be authorized by the caller holding appropriate capabilities (`CAP_TYPE_DMA_GRANT`, `CAP_TYPE_DMA_DOMAIN`).
- **System-wide invalidation:** The IOTLB belongs to the IOMMU, not to a CPU. One invalidation command from any CPU covers the system.
- **Interrupt-Driven Faults:** IOMMU isolation violations are reported via the IRQ system to ensure immediate kernel response.

## DMA Lifecycle

### 1. Allocation
Allocations intended for DMA should be requested via the allocator with `MEM_DMA` as the `alloc_class_t`.

### 2. Mapping (`hal_dma_map`)
- CPU prepares the buffer.
- `hal_dma_map` is called to generate a device-visible address (IOVA or physical).
- Ownership transitions: **CPU -> Device**.
- For non-coherent architectures, this step implies a **cache clean** (flush to RAM).
- **Capability Enforcement:** Mapping requires a valid `CAP_TYPE_DMA_GRANT` with `CAP_RIGHT_DMA_MAP` right.
- Kernel enforcement: mapping is rejected unless the buffer is pinned and currently CPU-owned.
- Kernel enforcement: repeated map attempts without unmap are rejected.

### 3. Execution
- Device performs the read/write operations using the mapped address.
- CPU *must not* access the memory during this phase.

### 4. Synchronization (`hal_dma_sync`)
- Required for streaming/reused buffers.
- `hal_dma_sync(SYNC_FOR_CPU)`: Ownership transitions **Device -> CPU**. Implies **cache invalidate**.
- `hal_dma_sync(SYNC_FOR_DEVICE)`: Ownership transitions **CPU -> Device**. Implies **cache clean**.
- Kernel enforcement: sync operations are direction-validated and state-aware so invalid ownership transitions are ignored.

### 5. Unmapping (`hal_dma_unmap`)
- Device is finished with the buffer.
- `hal_dma_unmap` revokes device access.
- Ownership transitions: **Device -> CPU**.
- For non-coherent architectures, this implies a final **cache invalidate** (if device wrote data).
- **Capability Enforcement:** Unmapping requires a valid `CAP_TYPE_DMA_GRANT` with `CAP_RIGHT_MEMORY_UNMAP` right.
- Kernel enforcement: unmap direction must match the active mapping direction, and unmap on an unmapped buffer is rejected.

## IOMMU Insertion Points

If the system supports an IOMMU, it intercepts the `hal_dma_map` calls.
- `hal_iommu_attach_device`: Binds a hardware device to a specific IOMMU protection domain.
  - **Capability Enforcement:** Requires `CAP_TYPE_DMA_DOMAIN` with `CAP_RIGHT_BIND`.
- `hal_iommu_map`: Creates the IOVA -> Physical mapping in the IOMMU page tables.
  - **Capability Enforcement:** Requires `CAP_TYPE_DMA_DOMAIN` with `CAP_RIGHT_WRITE`.
- `hal_iommu_unmap`: Tears down the IOVA mapping.
  - **Capability Enforcement:** Requires `CAP_TYPE_DMA_DOMAIN` with `CAP_RIGHT_WRITE`.
- Kernel enforcement: if IOMMU map fails, the whole range is unmapped again. If that succeeds, no device-ownership transition has occurred. If it fails, the buffer counts as mapped.

## I/O virtual addresses

`core/kernel/src/mm/dma/iova.c` hands out the addresses of a domain (`iova_domain_t`) and takes them back. Builds without `BHARAT_ENABLE_IOMMU` leave it out, and creating a domain returns `K_ERR_UNSUPPORTED`.

### When an address may be reused

An address and the memory behind it are reused only after `hal_iommu_unmap()` has returned 0. That return value is a promise of the backend: the translation is gone, its invalidation has completed, and accesses that were under way have ended. Any error means that the device may still reach the memory. A backend must accept a range that is not mapped, or only in part, so that the call can be repeated.

| Event | Address and memory |
| :--- | :--- |
| Map fails, and the range can be unmapped | Stay with the buffer, which can be mapped again or freed |
| Map fails, and the unmap fails too | Quarantined: the buffer counts as mapped, the grant keeps its record of the access |
| Unmap or its invalidation fails | Quarantined in the same way |
| Revoking the grant fails for that reason | The revoke reports the error, and the next one tries again |
| Device times out without an IOMMU (`edu` driver) | The buffers stay mapped and the device is not used again |

A quarantined buffer has no list of its own. It keeps `mapped_to_device`, so it cannot be unpinned, freed or mapped again, and its domain cannot be destroyed. `dma_buffer_unmap_device()`, or a revoke, ends the quarantine once the unmap succeeds. The CPU caches are cleaned up after the unmap, because the device can write until then.

`dma_buffer_bind_domain()` only picks an address. The device gets access in `dma_buffer_map_device()`, where the grant is checked.

Only one call at a time may work on a buffer. The others return `K_ERR_BUSY` and do not wait, since the first one may be waiting for the IOMMU.

### The allocator

- Two bits per page: whether the page is taken, and whether it belongs to the same allocation as the page before. An address range can therefore only be freed exactly as it was allocated. A second free, a part, or a range over two allocations returns `K_ERR_NOT_FOUND` and changes nothing.
- A search starts behind the last allocation, so a freed address is not the next one handed out. A stale reference then usually faults instead of reaching a new buffer. This is a help for finding mistakes, not a guarantee.
- Address 0 is never handed out. `iova_domain_reserve()` takes out up to four ranges, such as the window for interrupt messages.
- `iova_domain_destroy()` returns `K_ERR_BUSY` while an address is allocated. The hardware state of a domain belongs to whoever created it.
- The lock is held for the search only, never during a call to the IOMMU. The calls are not for interrupt context.

### Size of a domain

| Aperture (4 KiB pages) | Bitmaps |
| ---: | ---: |
| 1 MiB | 64 bytes |
| 64 MiB (`DMA_MAX_PIN_BYTES_PER_PROCESS`) | 4 KiB |
| 512 MiB (budget for accelerators) | 32 KiB |
| 1 GiB (`IOVA_DOMAIN_MAX_PAGES`) | 64 KiB |

A larger aperture is refused with `K_ERR_UNSUPPORTED`. The kernel can pin less memory than 1 GiB for devices, so a domain never needs more addresses at once, and a device with a 48-bit aperture gets a window of it. A tree of free ranges would allow any aperture, but it has to allocate memory on the way to a mapping. It is not needed before the pin limits grow beyond a window.

The longest search looks at every page of the domain, when many single pages are free and a larger range is wanted. A request for more pages than are free is refused without a search.

### Hardware backends

The backends for VT-d, SMMU and IOPMP find or assume their device but do not program it, and nothing calls their detection yet. Their `map` and `unmap` return an error. Before, they returned success, which under the rule above would have claimed that a device's access has ended. What a real IOMMU does with an invalidation is therefore **not** qualified.

## Fault Handling
- IOMMU hardware triggers an interrupt upon detecting an isolation violation (e.g., unauthorized IOVA access).
- The kernel IRQ system dispatches the interrupt to `iommu_fault_handler`.
- If the fault is non-recoverable, the kernel enters a panic state to prevent data corruption or security breach.

## Implementation and tests

- `core/kernel/src/mm/dma/dma.c`: buffers, their states, and the capability check.
- `core/kernel/src/mm/dma/iova.c`: addresses of a domain.
- `core/kernel/src/mm/accel/accel_iova.c`: accelerator buffers, mapped piece by piece with the same rule. `iova_domain_t.generic_domain` is the IOMMU domain that they are mapped in.
- `core/kernel/src/mm/dma/dma_grant.c`: grants on an address that the caller chooses. They have no domain yet, so with an IOMMU a map is refused before it reaches the hardware.
- `quality/tests/test_dma_lifecycle_host.c` (`host_test_dma_lifecycle`): the allocator against a reference, several threads, and buffers with failed maps, unmaps and invalidations.
- `quality/tests/security/test_cap_revocation_mapping_audit.py`: revoking a grant ends the access, also after a failed map or unmap.
- `core/kernel/src/tests/ktest_iova.c`: the allocator on the heap of the running kernel, in builds with `BHARAT_ENABLE_IOMMU`.

## Coherent vs. Non-Coherent Path

| Architecture capability | DMA Mapping behavior | DMA Sync behavior |
| :--- | :--- | :--- |
| **Fully Coherent** (e.g., standard x86_64, some ARM64 servers) | No cache operations needed. Returns IOVA/Phys immediately. | No-op. Hardware snoops caches. |
| **Non-Coherent** (e.g., most ARM/RISC-V embedded, edge) | Cache Clean (flush to RAM) on mapping. | Cache Invalidate (CPU) or Clean (Device) based on sync direction. |
