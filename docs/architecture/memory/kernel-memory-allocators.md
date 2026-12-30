---
title: Kernel Memory Allocators
status: Accepted
owner: Memory Working Group
last_updated: 2026-12-30
tags:
  - docs
  - architecture
  - memory
see_also:
  - pmm-per-core-ownership.md
  - ../../adr/ADR-023-kernel-heap-and-numa-fault-policy.md
  - ../../reviews/BH-KMEM-002-DETERMINISTIC-ALLOCATION.md
---
# Kernel Memory Allocators

How the kernel gets memory for its own objects, which allocator a product should use, and what the
allocators do not do yet. The decisions are in
[ADR-023](../../adr/ADR-023-kernel-heap-and-numa-fault-policy.md), and all measurements in the
[report on BH-KMEM-002](../../reviews/BH-KMEM-002-DETERMINISTIC-ALLOCATION.md).

## Overview

![kmalloc asks RT_POOL first, then SLAB or the page allocator](../../assets/architecture/memory/allocator-architecture.svg)

The hardware's unit of memory is a page, 4 KiB. Most kernel objects are smaller, and a page for an object of
32 bytes would waste more than 99 % of it. So `kmalloc()` stands above the page allocator. All personalities
use the same kernel objects, and so all of them gain from it without a change to their interfaces.

| Request | Served by |
|---|---|
| Up to 4,096 bytes, by a thread of priority 8 or more, with `RT_POOL` | a reserved object of its CPU |
| Up to 2,048 bytes, otherwise | SLAB, rounded up to 32, 64, 128 and so on |
| More | the page allocator, rounded up to 4, 8, 16 KiB and so on |

Examples of large blocks: the kernel stack of a thread (16 KiB) and capability tables (3.5 and 4 KiB).

## SLAB

![One page for each of the seven sizes](../../assets/architecture/memory/slab-size-classes.svg)

A request for 50 bytes gets an object of 64. The rounding wastes up to half of an object, and in return
every free object fits every request for its size.

![Stocks of four CPUs, shared caches and the page allocator](../../assets/architecture/memory/slab-four-cpus.svg)

- **Stocks.** Each CPU keeps up to 16 free objects of each of the four small sizes and needs no lock for
  them. It gets or returns 8 at a time.
- **Shared caches.** Each size has its own lock. One bit says whether a page has a free object, and one bit
  says whether an object is free.
- **Release.** The description of the page (`page_t`) names the cache. Nothing is searched.

## RT_POOL

![Reserved objects for real-time threads, and what each CPU reserves](../../assets/architecture/memory/rt-pool.svg)

A robot runs motor control next to camera processing and a user interface. If the camera program uses up a
size of SLAB, the motor control must still get its objects. With `BHARAT_KMEM_ALLOCATOR=RT_POOL` each CPU
therefore reserves 52 KiB when it starts.

- The threads that get them are those above background priority (8 and more). That is the rule by which the
  scheduler places real-time and system threads.
- Any CPU may free a reserved object. It goes back to its pool.
- `rt_pool_state()` tells how many objects are free, the fewest that were ever free, and how often a pool
  was empty.
- **An empty pool is no failure.** The thread is then served like any other, without the independence that
  RT_POOL gives. There is no strict mode yet.
- Kernel stacks are larger than a page, so starting a thread does not use reserved objects for them.

## Page allocator

![Instructions for the release of one of 401 pages, before and after](../../assets/architecture/memory/page-release-before-after.svg)

The large gain of BH-KMEM-002 comes from here and not from SLAB. The state of a page says whether it can
join its neighbour, so a release no longer searches a list, and it returns one page to the zone instead of
32. [PMM Per-Core Ownership](pmm-per-core-ownership.md) has the states and rules.

## SLUB and SLOB

Both are sound designs for other systems. What Bharat-OS had under these names was not, and it was removed.
Choosing one of them stops the build at configuration.

![First fit splits a block and leaves gaps](../../assets/architecture/memory/slob-first-fit.svg)

| | Buddy | SLAB | SLUB design | SLOB design | RT_POOL |
|---|---|---|---|---|---|
| Unit | pages | objects of fixed sizes | objects of fixed sizes | blocks of any size | objects of fixed sizes |
| Finds free memory by | a list for each order | bitmaps | lists of free objects | searching one list | a bitmap |
| Small objects | wasteful | good | good | good | good, within the reservation |
| Many CPUs | pages kept by each CPU | stocks for small sizes | lists for each CPU | poor with one lock | own pools for each CPU |
| Steps | bounded, see the report | bounded, see the report | depends on the implementation | not bounded | bounded |
| In Bharat-OS | yes | yes, the default | removed | removed | yes, by choice |

The removed `slub.c` was an old copy of SLAB with one lock and without stocks. The removed `slob.c` never
joined free blocks and guessed in `kfree()` what a pointer was. ADR-023 lists what a new one must bring.

## Which one for which product

The allocator is a setting of its own and does not follow from the scheduler. `AUTO` means `SLAB`.
A target chooses the reservation in its YAML file:

```yaml
    BHARAT_KMEM_ALLOCATOR: RT_POOL
```

| Product | Recommended | Today |
|---|---|---|
| Desktop, Linux desktop or server, Android and mobile, AI workstation | `SLAB` | available |
| Data centre | `SLAB` | available. Placement by NUMA node is open |
| Small device with an MPU | `SLAB` | available. 52 KiB for each CPU is too much for 2.5 MiB |
| Automotive control unit, industrial controller | `RT_POOL` with sizes for the workload | the sizes are the same for all products |
| Infotainment together with control, robotics | `RT_POOL`, which contains `SLAB` | available |
| Hard real-time product with safety requirements | reserved objects only, without a fallback | **not available** |

At present `riscv32_rtos_mpu_smp_headless`, `arm64_rtos_mmu_lite_smp_headless` and their benchmark targets
use `RT_POOL`.

## Rules for kernel code

- An interrupt handler gets only what its CPU keeps or a cache holds, and `kmalloc()` can return `NULL`. It
  must not free whole pages.
- Real-time code allocates when it starts, not in its loop.
- `kfree()` takes only what `kmalloc()` or `kzalloc()` returned.

## What the allocators do not do

A fixed number of steps is not a fixed time. Waiting for a lock, caches, the memory bus and the fallback of
`RT_POOL` all add to it, and no time was measured on hardware.

| Priority | Open | Today |
|---|---|---|
| P0 | A strict mode for real-time threads | an empty pool falls back to SLAB and is counted |
| P0 | Two values that CPUs read without a lock while others change them | the number of free pages, which only says where to try first while the lists under the lock decide, and the mark that a CPU is active. The thread sanitizer reports both |
| P0 | Wrong pointers in `kfree()` | a second release does no harm to an object and stops the kernel for a page. A pointer into the middle of an object frees that object. A second release after somebody else got the object frees it for them |
| P1 | Sizes of the reservation for each product and CPU | one table in `rt_pool.c` |
| P1 | Reservation for admitted programs | only the priority counts |
| P1 | Return of empty pages from SLAB | a cache keeps every page, up to 64 |
| P1 | Measured times of locks and disabled interrupts | bounds in steps, in the report |
| P1 | Display of use, peak and exhaustion | `rt_pool_state()` for the kernel only |
| P2 | Bounded blocks of any size, such as TLSF | no path that has to be bounded needs one |
| P2 | Placement of caches by NUMA node | none |

## Tests

| Test | What it checks |
|---|---|
| `quality/tests/host/mm/test_page_allocator.c` | joining, bounded release, misuse, remote frees with threads |
| `quality/tests/host/mm/test_slab_stock.c` | stocks, second release, exhaustion |
| `quality/tests/host/mm/test_rt_pool.c` | who gets reserved objects, the fallback, frees by other CPUs |
| `quality/benchmarks/kernel/kmem_bench.c` | instructions and times on four CPUs |
