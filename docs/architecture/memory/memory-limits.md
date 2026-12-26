---
title: Memory Limits per Program
status: Implemented
owner: Kernel Working Group
last_updated: 2026-12-26
tags:
  - docs
  - architecture
  - memory
see_also:
  - shared-memory.md
  - ../kernel/capabilities/cspace.md
---
# Memory Limits per Program

Each program has an account (`mem_account_t`) with a limit. What it makes the kernel allocate is charged to that account first. Above the limit the request fails and nothing is allocated, so one program cannot use up the memory of the others. It works the same with an MMU, MMU-Lite and an MPU.

This has run in QEMU only. No real hardware has been used.

## Who decides

The kernel enforces limits, and the programs that start others choose them.

- A new program has the limit of the program that created it, but at most a quarter of all RAM. On MPU builds the most is half of the RAM window for programs.
- `BH_PROCESS_OP_SET_MEMORY_LIMIT` on a process capability with `PROCESS_MANAGE` changes the limit. Nobody can give more than its own limit, or change its own.
- A limit below what the program uses takes nothing away. New requests fail until it uses less.
- `BH_PROCESS_OP_QUERY_MEMORY` tells the limit and the use, also to the program itself.

The children of a program do not share its limit. A program that may start others can use its limit once for each of them, so give that right only to programs that are trusted with it.

## What is charged

| Memory | Paid by |
| --- | --- |
| Image, user stack, startup page | The program |
| Kernel stack of each thread | The program |
| Capability table, each page of it | The program |
| Shared memory (whole block, a power of two in pages) | The program that created it, until the last capability to it is gone |
| Address space, its regions and page tables | The program that created the space |
| Blocks of the MPU window | The program, or the creator of the shared memory |
| Pages that a page fault adds | The owner of the address space |

- **Shared memory outlives its creator.** It stays charged to the creator's account, which exists until then. The programs that still hold it do not pay.
- **Mapping into another program.** The page tables belong to the address space, so its owner pays for them.
- **Page tables** are paid for in advance with the most that a mapping can need, and settled afterwards. Close to the limit a mapping can therefore be refused although it would just have fitted.

## Rules for kernel code

- Memory that a program can ask for needs a charge. Call `mem_account_charge()` before you allocate and `mem_account_uncharge()` after you have freed.
- Whoever holds a charge also holds a reference (`mem_account_get()`), because the program can be gone by the time the memory is freed.
- Page tables come from `mm_alloc_pt_page()` or `pt_cache_alloc()`, which count them. `prot_domain_map_region()` and `prot_domain_unmap_region()` do the rest.
- The numbers in an account are atomic, like the reference count of a page: any CPU can drop the last capability to shared memory.

## Not done

- Only memory is limited. Tables with a fixed size, such as those for endpoints, threads and processes, are still shared without a limit per program.
- With the default, more than four greedy programs can together use all the RAM. Set lower limits where that matters.
- Not charged: the extended register state of a thread, the copy of an image while a program is being created, and DMA and HMEM buffers.
- Pages added by a page fault are not freed when their mapping goes, so they stay charged until the program ends. Only Linux programs have such mappings.

## Evidence

`core/lib/include/memory_limit_check.h` holds both sides of the boot check. `init` (`USER_INIT: MEMORY_LIMIT_OK`) and `rt-supervisor` (`RT_PROGRAMS: MEMORY_LIMIT`) start a program on each CPU in turn that takes shared memory and page tables until it is refused. It must stop at its limit and get memory again after giving some back. Its creator must still get memory meanwhile, and use no more than before once the program has ended.

Host tests: `test_capability_ownership`, `host_test_vmm_fault`, `host_test_prot_domain_truth`, `host_test_mpu_user_window`, `test_vm_capability`.
