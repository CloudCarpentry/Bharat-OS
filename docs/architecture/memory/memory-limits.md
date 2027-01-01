---
title: Limits per Program
status: Implemented
owner: Kernel Working Group
last_updated: 2026-12-26
tags:
  - docs
  - architecture
  - memory
see_also:
  - shared-memory.md
  - demand-paging.md
  - ../kernel/capabilities/cspace.md
---
# Limits per Program

Each program has an account (`mem_account_t`) with a limit for its memory, and one each for the endpoints, the programs and the threads that it creates. What it makes the kernel allocate is charged to that account first. Above the limit the request fails and nothing is allocated, so one program cannot use up the memory of the others. It works the same with an MMU, MMU-Lite and an MPU.

This has run in QEMU only. No real hardware has been used.

## Who decides

The kernel enforces limits, and the programs that start others choose them.

- A new program has the limit of the program that created it, but at most a quarter of all RAM. On MPU builds the most is half of the RAM window for programs.
- `BH_PROCESS_OP_SET_MEMORY_LIMIT` on a process capability with `PROCESS_MANAGE` changes the limit. Nobody can give more than its own limit, or change its own.
- A limit below what the program uses takes nothing away. New requests fail until it uses less.
- `BH_PROCESS_OP_QUERY_MEMORY` tells the limit and the use, also to the program itself.

The children of a program do not share its limit. A program that may start others can use its limit once for each of them, so give that right only to programs that are trusted with it.

## Endpoints, programs and threads

Endpoints, processes and threads come from tables that all programs on a CPU share. The kernel counts each entry for the program that asked for it, and refuses the next one at the limit.

| Object | Counts for | Until |
| --- | --- | --- |
| Endpoint | The program that created it | No program has a capability to it any more |
| Process | The program that started it | It has been reaped, and every CPU has let go of it |
| Thread, also the first one | The program that it runs in | It has ended and no CPU uses its stack |

- A new program has the limits of the program that created it, but at most a quarter of the table of one CPU. That is 8 programs, 32 threads, and 4 to 16 endpoints depending on the profile.
- `BH_PROCESS_OP_SET_OBJECT_LIMITS` and `BH_PROCESS_OP_QUERY_OBJECTS` work like the operations for memory, with the same rules.
- The first program (`init` or `rt-supervisor`) has no limit, because it starts all the others.
- [Several Threads in One Program](../kernel/tasks-threads/program-threads.md) tells how threads are started. `BH_SYS_THREAD_CREATE` and the Linux calls `clone` and `fork` are refused as unsupported.

## What is charged

| Memory | Paid by |
| --- | --- |
| Image, user stack, startup page | The program |
| Kernel stack of each thread | The program |
| Capability table, each page of it | The program |
| Shared memory (whole block, a power of two in pages) | The program that created it, until the last capability to it is gone |
| Address space, its regions and page tables | The program that created the space |
| Blocks of the MPU window | The program, or the creator of the shared memory |
| Private memory, each page when it is added ([demand paging](demand-paging.md)) | The owner of the address space |
| HMEM backing (page-rounded), HMEM object and VM-object metadata | The program that creates the HMEM object |

- **Shared memory outlives its creator.** It stays charged to the creator's account, which exists until then. The programs that still hold it do not pay.
- **Mapping into another program.** The page tables belong to the address space, so its owner pays for them.
- **HMEM mappings.** The backing is charged once to its creator; mapping metadata and page tables remain charged to the address space as usual. The VM object references the same HMEM backing and does not charge it again.
- **HMEM resource capabilities.** HMEM creation is charged to the caller's trusted process account. Cross-process delegated charging is not defined; a `resource_cap` naming another process is rejected as unsupported. User syscalls without a process memory account are denied rather than treated as kernel allocations.
- **HMEM destroy failures.** Mapped-object preflight failures preserve the capability and charge for later cleanup. A CSpace-revocation or physical-release failure after revocation starts can still leave a charged registry object without a user-accessible cleanup capability; transactional retirement is not implemented.
- **Page tables** stay, and stay charged, until the address space ends. They are paid for in advance with the most that a mapping can need, and settled afterwards. Close to the limit a mapping can therefore be refused although it would just have fitted.

## Rules for kernel code

- An object from a table of a fixed size needs `mem_account_take_object()` before the table is searched, and `mem_account_give_object()` when its entry is free again.
- Memory that a program can ask for needs a charge. Call `mem_account_charge()` before you allocate and `mem_account_uncharge()` after you have freed.
- Whoever holds a charge also holds a reference (`mem_account_get()`), because the program can be gone by the time the memory is freed.
- Page tables come from `mm_alloc_pt_page()` or `pt_cache_alloc()`, which count them. `prot_domain_map_region()` and `prot_domain_unmap_region()` do the rest.
- The numbers in an account are atomic, like the reference count of a page: any CPU can drop the last capability to shared memory.

## Not done

- The limits are for one program, not for a group. A program with the right to start others can have its limit once for each of them.
- With the default, more than four greedy programs can together use all the RAM. Set lower limits where that matters.
- Not charged: the extended register state of a thread, the copy of an image while a program is being created, and DMA buffers.
- HMEM capability-table teardown does not yet reclaim the object when its creator exits. The HMEM object retains its account reference and charge, but process-exit reclamation and shared-capability reference ownership remain incomplete; no production support for those lifetimes is claimed.

## Evidence

`core/lib/include/memory_limit_check.h` holds both sides of the boot check. `init` (`USER_INIT: MEMORY_LIMIT_OK`) and `rt-supervisor` (`RT_PROGRAMS: MEMORY_LIMIT`) start a program on each CPU in turn that takes shared memory and page tables until it is refused. It also creates endpoints and starts programs until it is refused. It must stop at each limit and get memory, endpoints and programs again after giving some back. Its creator must still get memory meanwhile, and use no more than before once the program has ended.

Host tests: `test_capability_ownership`, `host_test_vmm_fault`, `host_test_prot_domain_truth`, `host_test_mpu_user_window`, `test_vm_capability`, `host_test_ipc_transfer_lifetime` (endpoints), `host_test_sched_migration` (processes and threads), `host_test_linux_ecosystem_phase4`.
