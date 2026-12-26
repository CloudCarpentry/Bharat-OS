---
title: Demand Paging of Private Memory
status: Implemented
owner: Kernel Working Group
last_updated: 2026-12-26
tags:
  - docs
  - architecture
  - memory
see_also:
  - memory-limits.md
  - shared-memory.md
  - tlb-shootdown-contract.md
---
# Demand Paging of Private Memory

A program reserves a range of its address space for private memory. Each page is allocated, cleared and paid for when somebody first touches it. A program can therefore reserve much more than it uses.

This has run in QEMU only. No real hardware has been used.

## For programs

`bharat/vm/memory.h` has `bh_private_reserve()`, `bh_private_protect()` and `bh_private_release()`. They use the program's own process capability with the operations `BH_VM_OP_PROCESS_RESERVE`, `_PROTECT` and `_UNMAP`, so a program can also lend this power to a service. The `mmap()` and `brk()` of Linux programs use the same kernel code for anonymous memory.

| Build | When the pages come |
| --- | --- |
| MMU with `BHARAT_ENABLE_DEMAND_PAGING` | On the first touch |
| MMU-Lite, and MMU without the option | All at once when the range is reserved, so no later access waits for memory |
| MPU | The kernel refuses, because there are no pages. The library then creates a memory object for the whole size. |

- The memory is readable, or readable and writable. Nothing can be written and run.
- **Out of memory.** Reserving does not promise that the pages exist. A program that touches a page above its [limit](memory-limits.md), or when RAM is used up, is ended like after any other fault. A system call that is given such memory fails instead.
- A native program protects and releases a range only as a whole. Linux programs can name any part of it.

## In the kernel

`core/kernel/src/mm/vm/demand_region.c` keeps a list of the pages in each region. Only the CPU that owns the address space changes the list or the page tables, so two CPUs can never both add a page.

- **A program that computes on another CPU** goes home for a missing page, like for any other fault, and continues there.
- **System calls** get the missing pages of the memory they are given before they do anything, in `mm_user_range_validate_current()`. A call that runs away from home only looks in the page tables. If a page is missing it goes home first.
- **Page tables are not freed before the address space ends**, because another CPU may be reading them. A new table is visible to other CPUs only with its contents.
- **Kernel mappings do not count.** The kernel has mappings of its own at addresses that programs may use. Such an entry has no user right, so the page still counts as missing. When a program's page replaces it, every CPU flushes the address.
- **Releasing** removes the entries, waits until every CPU has flushed its TLB, and frees the pages after that. If a CPU does not answer, the pages stay with the region, it gets no new ones, and the release can be repeated.

## Rules for kernel code

- Check user memory with `mm_user_range_validate_current()` or usercopy before you change anything. A page can be missing in a valid range.
- To ask if a program has a page, use `demand_page_is_present()`. A plain query of the page tables also finds the kernel's own mappings.
- Do not hold the lock of an address space when you call `demand_region_*`, because they wait for other CPUs.

## Not done

- No page is written to disk, so memory that is touched stays in RAM until it is released.
- Files cannot be mapped this way, and shared memory is still allocated at once.
- The image and the stack of a program are still allocated when it starts.
- Page tables stay, and stay charged, until the address space ends.
- NUMA migration leaves these pages where they are.
- A program has one thread. Two threads of one program that touch the same page at once have been tested only as a repeated fault in the host test.

## Evidence

`core/lib/include/private_memory_check.h` holds both sides of the boot check. `init` (`USER_INIT: PRIVATE_MEMORY_OK`) and `rt-supervisor` (`RT_PROGRAMS: PRIVATE_MEMORY`) start a program on each CPU in turn that reserves memory, checks that it is zero and what it costs, changes its protection and releases it. On builds with demand paging it also reserves more than its limit, and is ended when it touches too much.

Host tests: `host_test_demand_region`, `host_test_no_demand_paging` (the same code without the option), `host_test_user_range`, `host_test_vm_capability`.
