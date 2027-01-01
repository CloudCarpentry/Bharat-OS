---
title: TLB Shootdown Contract
status: Draft
owner: Documentation Working Group
last_updated: 2026-12-25
tags:
  - docs
  - architecture
  - memory
see_also:
  - README.md
---
# TLB Shootdown Contract

## Overview
This document defines the contract for TLB shootdowns in Bharat-OS. The shootdown protocol ensures that TLB invalidations are coordinated across multiple cores in a bounded and reliable manner.

## Rules for every architecture
- Remove or replace the page table entry first, invalidate second, and free the page or an emptied table last.
- A CPU is in an address space's `active_mask` whenever its hardware may use that space's tables: the bit is set before the root is loaded and cleared after another root has replaced it. A switch to a kernel thread loads the kernel root, because the previous address space may be destroyed while that thread runs.
- Acknowledge an invalidation only after it was done. If a backend lacks the requested operation, flush everything.
- If an invalidation fails, keep the memory allocated and return the error.
- Do not hold a lock while waiting for another CPU.

## Hardware broadcast (ARM64, ARM32)
A backend that sets `supports_broadcast_flush` never sends a message. `vmm_send_tlb_invalidate_ex()` calls its broadcast operations, and they return only when every CPU has finished. This also covers kernel mappings, which belong to no `active_mask`.

On ARM64 the page table code itself uses `dsb ishst`, `tlbi vaae1is`, `dsb ish`, `isb`. So `unmap_page`, `protect_page` and a `map_page` that replaces an entry leave no stale translation on any CPU. Changing a valid entry goes through an invalid one in between, except when a block is split into an identical table, because the kernel may be running from that block. TTBR0 carries no ASID, so invalidating one address space invalidates all.

Each `dsb ish` waits until every CPU has answered. `hal_pt_unmap_range()` therefore clears all entries first and waits once. With `FEAT_TLBIRANGE` (ARMv8.4) one `tlbi rvaae1is` names up to 64 pages, otherwise there is one `tlbi vaae1is` for each. Above 64 pages everything is invalidated. `demand_region_close()` passes pages that follow each other as one range. A change of access rights still takes one wait per page.

A backend that works like this sets `page_changes_reach_all_cpus`. Code that has changed page tables calls `tlb_invalidate_changed()`, which then has nothing left to do. `tlb_invalidate_all()` always flushes.

ARM32 uses `TLBIMVAAIS` and `TLBIALLIS` the same way, but from the TLB operations, not from the page table code. An empty second-level table is kept until its address space goes, because another CPU can still hold a pointer to it.

The four-CPU boot check behind `SMP_TLB_MASK` replaces kernel pages from every CPU in turn and fails if any CPU still reads an old one. It does not cover user addresses, and QEMU does not model table walk caches, so the order in which emptied tables are freed rests on review.

## Broadcast by firmware or interrupt (RISC-V, x86_64)
These set `supports_broadcast_flush` too, and give the same guarantee: the operation returns `K_OK` only when every CPU has finished. After an error the caller keeps the memory and may repeat the flush. `hal_tlb_invalidate_all()`, which follows changes of kernel mappings that cannot be undone, panics instead.

- **RISC-V** calls the firmware's remote fence (SBI RFENCE) for all harts. The machine-mode MPU build has no TLB.
- **x86_64** asks the other CPUs with an interrupt and waits (`core/arch/x86/x86_64/tlb_request.c`). A CPU answers from the interrupt, or from `arch_cpu_relax()` while it waits for something else with interrupts off. If one does not answer within 2 seconds the flush fails, because that CPU may still use the old mapping. Later flushes fail without waiting until that CPU has flushed everything, which it does when it next answers. A CPU joins after the boot CPU releases it and flushes everything at that moment.

Both ask only the CPUs that can know the pages (`flush_cpus` in `hal_tlb.h`). For the range of a program these are the CPUs in the `active_mask` of its address space, because loading another root forgets all pages of programs. All CPUs are asked for kernel mappings, for a range that is not entirely the program's, and for a space that is poisoned or ending. The bit in the mask is set before the root is loaded, and the mask is read after the page table has changed, each with a full barrier. So a CPU is either asked, or reads the changed table. A backend that keeps pages of a program after another root is loaded, for example by address space numbers, must not offer `flush_cpus` without a mask of its own.

Every root copies the kernel's top-level entries. `prepare_kernel_root` fills them in once and they never change, so a later kernel mapping reaches all address spaces.

QEMU does not show whether a newly added kernel page needs a fence on real RISC-V hardware.

## Messages (architectures without a broadcast)
The message path has no transport in production builds, so a request for another CPU returns `K_ERR_UNSUPPORTED`. No supported target uses it.

### Request Lifecycle
Every remote TLB invalidation request sent as a message has an explicit lifecycle:
1. **Allocation**: A tracking slot is allocated using `tlb_pending_alloc`.
2. **Dispatch**: The request is sent to target CPUs via URPC or legacy mailbox fallback.
3. **Acknowledgement**: Target CPUs execute the local flush and send an ACK.
4. **Completion**: The source CPU waits for all ACKs or a timeout.

## Failure Policies
Callers can specify a failure policy:
- `TLB_FAIL_RETURN_ERROR`: Return `K_ERR_TIMEOUT` to the caller.
- `TLB_FAIL_ISOLATE_ASPACE`: (Future) Mark the address space as unsafe.
- `TLB_FAIL_KERNEL_PANIC`: Panic the kernel to prevent memory corruption.

## Bounded Wait
The shootdown path uses a bounded wait loop with a configurable retry count and timeout. Unbounded spins are strictly forbidden.
