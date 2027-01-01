---
name: bharat-os-memory-model
description: Apply when working on VM, PMM, MMU, MMU-Lite, MPU, PMP, DMA, HMEM, address spaces, page tables, or memory backends.
---

# Bharat-OS Memory Model Skill

## Tri-Model Memory Architecture

Bharat-OS targets diverse hardware profiles using three distinct protection models:

1. **`MMU_FULL`**:
   - Paged virtual memory with hierarchical page tables, page faults, demand paging, COW, and TLB shootdown across cores.
   - Used in desktop, server, mobile profiles (x86_64, aarch64, riscv64).
2. **`MMU_LITE`**:
   - Page tables with a small feature set: fixed mappings, no demand paging, no COW. ARM32 short descriptors, RISC-V Sv32, or the 64-bit MMU backends with those features off.
   - Low-latency embedded and lightweight systems (arm32, riscv32 mmu_lite and 64-bit rtos_mmu_lite profiles).
3. **`MPU/PMP`**:
   - Region-based hardware protection registers (ARM Cortex-R52 MPU, RISC-V PMP).
   - Zero-virtualization deterministic RTOS profiles without address translation.
   - Programs are position independent (`bharat_configure_userspace_binary`). Each gets its own power-of-two block from the window in `mm/mpu_user_window.h`, which its regions cover, and the block is cleared and freed when the program ends. The RISC-V 32 kernel runs in machine mode, because only machine mode can change the PMP.
   - Runs on RISC-V 32 and on the ARM32 Cortex-R52 (`arm32_rtos_mpu_headless`). The kernel refuses to boot on a board without an MPU, such as the `virt` board of QEMU with a Cortex-A15.
   - The Cortex-R52 differs from the PMP: the kernel is subject to the regions too, and two regions that overlap fault. The kernel therefore keeps the top two regions for its own memory, below and above the program window, and programs can only be given memory inside that window.
   - The cores of a Cortex-R52 have no coherent data caches. The kernel leaves the data cache off as soon as it finds more than one core.

## Architectural Invariants for Memory

1. **Backend Neutrality**:
   - Core kernel memory mechanisms must operate through the canonical abstraction: `aspace` (address space) -> `region` (virtual memory area) -> `vm_object` (backing physical memory or anonymous frame source).
   - Never hardcode MMU page table manipulation into general kernel mechanisms. Route through HAL/architecture memory operations table.
2. **Fail Closed**:
   - If a requested memory configuration or mapping type is unsupported by the current target's memory model (e.g. demanding demand-paging on MPU), the operation MUST return `BH_STATUS_ERR_UNSUPPORTED` immediately. Never silently downgrade security protections.
3. **No Recursive Memory Operations**:
   - Paging, fault-handling, and allocation routines must never trigger recursive allocations or nested faults that could blow the kernel stack.
   - Enforced by `python3 tools/lint/check_no_recursive_memops.py`.
4. **Physical Memory Management (PMM)**:
   - Core-local caching via `pmm_pcache` (magazines/slabs) avoids global lock contention.
   - Allocate and free in a fixed number of steps: no search of a list, no batch with interrupts disabled. Not in the handler of a device interrupt. `BHARAT_KMEM_ALLOCATOR=RT_POOL` reserves objects for threads above background priority, and `RT_POOL_STRICT` gives a real-time thread nothing else. `BHARAT_KMEM_RT_OBJECTS` sets how many for each CPU. `BH_PROCESS_OP_RESERVE_OBJECTS` gives one program a part of them, which is also its limit. An object that the kernel keeps for good must not come from a program's part: allocate it between `rt_pool_setup_begin()` and `rt_pool_setup_end()`. Empty SLAB pages are returned by the monitor threads (`kmem_return_pages()`), never by `kfree()`. `kfree()` stops the kernel for a second release or a pointer that is not the start of an allocation. See `docs/architecture/memory/kernel-memory-allocators.md` and ADR-023.
   - Remote page frees must use bounded remote-free queues or messages, never direct remote lock acquisition.
   - HMEM/NUMA nodes must be respected during allocation passes.
5. **Fault-Safe Usercopy**:
   - **Never dereference user-provided pointers directly in the kernel.**
   - All data transfer between userland and kernel must occur through explicit, fault-isolated usercopy functions (`bh_usercopy_from_user()`, `bh_usercopy_to_user()`) that catch page faults, unmapped regions, and invalid address ranges safely.
6. **Address Space Lifecycle**:
   - Modifying an address space requires holding that aspace's lock.
   - Never hold an address space lock during cross-core operations (e.g. TLB shootdown). Release or stage the invalidation mask before waiting.
   - Order an unmap as: clear the entry, invalidate on every CPU, then free the page or table. If the invalidation fails, keep the memory. See `docs/architecture/memory/tlb-shootdown-contract.md`.
   - A mapping made through a capability must be recorded with `cap_access_begin()` before it is made, so that revoking the capability removes it. Its `end` function returns an error instead of success if the unmap or the invalidation fails, and may be called again.
   - A mapping in a program's own space (`vm_process_space.c`) hangs on a copy of the memory capability in that program's CSpace. Then everything about it is on the CPU that owns the space, and it ends with the program. Before a space is destroyed, `cap_access_end_object()` ends what still hangs on capabilities.

   - Memory shared between programs is one `memory_object` with a capability per program. Allocate it with `memory_object_alloc()`: on an MPU build it must come from the RAM window for programs, because program regions may not overlap the kernel's. See `docs/architecture/memory/shared-memory.md`.
   - Memory that the kernel allocates because a program asks is charged to that program first: `mem_account_charge()` before the allocation, `mem_account_uncharge()` after the memory is free, and a reference for as long as the charge lasts. Page tables come from `mm_alloc_pt_page()` or `pt_cache_alloc()`, or nobody pays for them. An entry of a table that all programs share, such as an endpoint or a thread, is counted with `mem_account_take_object()`. See `docs/architecture/memory/memory-limits.md`.
   - Private memory of a program is a demand region (`mm/demand_region.h`). A page in a valid range can be missing, so check user memory with `mm_user_range_validate_current()` or usercopy before changing anything, and ask `demand_page_is_present()` instead of a plain page-table query, which also finds the kernel's own mappings. See `docs/architecture/memory/demand-paging.md`.
   - A page in a demand region may be shared with a copy of the program (`mm/vm/shared_pages.h`, ADR-054). Before the kernel writes to user memory by any way but usercopy, let `demand_region_fill()` with `VM_PROT_WRITE` give the program its own page. Never free a program's page other than with `mm_free_page()`, which counts its holders.
   - Other threads of a program may run on other CPUs while its memory changes. After a map, flush them, or reload their regions on an MPU build. After an unmap, reuse nothing until every one of them has confirmed.
   - Never free a page table while its address space exists. Another CPU may be reading it. Publish a new table with `smp_wmb()` between its contents and its entry.
   - A read-only memory capability (`cap_memory_is_read_only()`) must be refused wherever a mapping becomes writable: at map and at protect. Every new path that maps or protects needs that check.

## Per-CPU rules of each model

- **Page tables**: every root copies the kernel's top-level entries. They are filled in once by `prepare_kernel_root` and must never be added, replaced or freed later, or other address spaces will not see the change.
- **TLB**: remove a mapping only through `tlb_invalidate_all()` or `hal_tlb_invalidate_*`. All 64-bit architectures and RV32 MMU-Lite then flush every CPU.
- **MPU/PMP**: the region registers belong to one CPU. Program them on the CPU that will run the thread, during the switch, and read them back or test an access to prove that they took effect. There is no TLB to flush. A program that computes on another CPU has its regions loaded there: an unmap or a protection change must interrupt that CPU and wait until it has loaded the regions again (`prot_domain.c`), before the memory is reused. A switch to a kernel thread must take the regions away (`prot_domain_deactivate()`).
- **New code in memory**: call `hal_cpu_publish_code(in_use)` after writing a program image, or another CPU may run old instructions. `in_use` is true if the program may already run: on RISC-V all CPUs then have to drop what they fetched.
- **User pointers without page tables**: an address in a valid range can belong to another program. Usercopy must check it against the caller's own regions.
- Boot selftests `mpu_enforcement` and `user_copy_fault` prove that hardware refuses a forbidden access and that the kernel survives it. A build that only fills in tables has not shown protection.

## Verification Checklist

- [ ] Check memory operations with `python3 tools/lint/check_no_recursive_memops.py`.
- [ ] Verify both 32-bit and 64-bit alignment and overflow checks before arithmetic on sizes/offsets.
- [ ] A failed TLB flush keeps the memory and returns the error. No page is freed or reused, and no protection change is reported as done, before a repeated flush succeeds.
- [ ] Test on MMU-Lite target: `arm32_mmu_lite_headless` and `riscv32_mmu_lite_headless`, and the `_smp_headless` target of each.
- [ ] Test on full MMU target: `x86_64_desktop_headless`.
- [ ] Test on the MPU targets: `riscv32_rtos_mpu_headless` and `arm32_rtos_mpu_headless`.
- [ ] For anything that several CPUs use, run `python3 tools/agents/verify.py --smp-smoke`.
- [ ] Confirm usercopy handles illegal addresses, unmapped pages, and cross-boundary buffers without panicking the kernel.
