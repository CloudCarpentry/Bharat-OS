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
- **Empty pages** go back to the page allocator, see below.

### Return of empty pages

A burst can leave a cache with up to 64 pages, 256 KiB for each size, that nobody uses. `kfree()` does not
return them: it would then sometimes take much longer, and an interrupt handler may not free pages at all.
The monitor threads do it instead, with background priority, every 1,000 ticks:

1. Each CPU gives its stocks back, because one object in a stock holds back a whole page. A size with a single
   page is left alone.
2. CPU 0 returns each page that has no object in use and had none 1,000 ticks before. A page that is only
   empty for a moment therefore stays.
3. Every cache keeps one empty page, so that the next allocation is quick, also in an interrupt handler.

The lock of a cache is held for one page at a time. Two limits follow from this design: if threads of higher
priority never leave CPU 0 idle, nothing is returned, and one object in use holds back its whole page, because the
kernel cannot move objects.

## RT_POOL

![Reserved objects for real-time threads, and what each CPU reserves](../../assets/architecture/memory/rt-pool.svg)

A robot runs motor control next to camera processing and a user interface. If the camera program uses up a
size of SLAB, the motor control must still get its objects. With `BHARAT_KMEM_ALLOCATOR=RT_POOL` each CPU
therefore reserves objects when it starts, 52 KiB if the product does not choose [sizes](#sizes-for-a-product).

- The threads that get them are those above background priority (8 and more). That is the rule by which the
  scheduler places real-time and system threads.
- Any CPU may free a reserved object. It goes back to its pool.
- `rt_pool_state()` tells how many objects are free, the fewest that were ever free, and how often a pool
  was empty.
- **An empty pool is no failure.** The thread is then served like any other, without the independence that
  RT_POOL gives. The strict mode below is for products that cannot accept this.
- Kernel stacks are larger than a page, so starting a thread does not use reserved objects for them.

### Strict mode

With `BHARAT_KMEM_ALLOCATOR=RT_POOL_STRICT` a real-time thread gets a reserved object or `NULL`, and never
shared memory. The calling operation then fails with "no memory", and `rt_pool_refused()` counts it.

| | `RT_POOL` | `RT_POOL_STRICT` |
|---|---|---|
| Who gets reserved objects | priority 8 and more, also inherited | the thread's own priority is 8 to 23 |
| Such a thread, and the pool is empty | SLAB or the page allocator | `NULL`, counted |
| Such a thread wants more than 4,096 bytes | the page allocator | `NULL`, counted |
| System threads (24 and more) | reserved objects first | SLAB or the page allocator |
| Setup, such as the start of a thread | SLAB or the page allocator | SLAB or the page allocator |

- System threads and threads with an inherited priority get no reserved objects here, so that they cannot
  use up what a real-time thread needs.
- Setup is not real-time work, so it uses shared memory. The kernel marks it with `rt_pool_setup_begin()` and
  `rt_pool_setup_end()`. There are two such places: the start of a thread, and the table for copies of
  capabilities that each CPU creates once and keeps for good.
- A real-time thread can therefore not start a *program*, whose image is larger than any reserved object.
  That is the task of a system thread such as `init` or `rt-supervisor`.
- It covers the kernel's own objects. Memory that a program maps for itself, and page tables, come from the
  page allocator in every mode, so a real-time program maps its memory before its loop starts.

### A part for one program

![Eight objects of a CPU: four for one program, one for another, three common](../../assets/architecture/memory/rt-pool-programs.svg)

All real-time threads of a CPU share its objects, so one of them can use up what another one needs. Whoever
starts a program can prevent that and *admit* it: `BH_PROCESS_OP_RESERVE_OBJECTS` (53) on the capability to the
program, with `PROCESS_MANAGE`, gives it a part of its own on one CPU.

```c
bh_process_reserve_t request = {
    .version = BH_PROCESS_RESERVE_ABI_VERSION, .struct_size = sizeof(request), .cpu = 1,
    .objects = {0, 8, 4, 0, 0, 0, 0, 2},   /* of 32, 64, 128 ... 4,096 bytes */
};
```

- **All or nothing.** If the CPU has too few unpromised objects, the call fails and changes nothing. The
  launcher then knows it before the program does any real-time work.
- **It is also a limit.** The program gets no common objects on this CPU. With `RT_POOL` it is served by
  shared memory when its part is empty, and with `RT_POOL_STRICT` the request fails.
- **Only the first program can give what is common.** Each other launcher can give only from its own part, so
  a program cannot promise what was not promised to it.
- A program gets one part for each CPU, once. At most seven programs have a part on a CPU at the same time.
- The part goes back when the program is reaped. If somebody still uses one of its objects, that one follows
  later, and until then the CPU cannot use the part's number for a new program.
- System calls run mostly on the home CPU of a program, and some on the CPU that it computes on. A program
  that computes away from home may need a part on both.
- What others allocate for the program does not count, for example its first capability table, which its
  launcher creates.

The tables for this take 1.5 to 3 KiB for each CPU, depending on the largest number of
objects, only in kernels with `RT_POOL` or `RT_POOL_STRICT`.

This keeps memory for a program, and not CPU time. It is no proof that the numbers are large enough.

### Sizes for a product

`BHARAT_KMEM_RT_OBJECTS` in the YAML file of the target says how many objects of 32, 64, 128, 256, 512, 1,024,
2,048 and 4,096 bytes a CPU reserves. `/` separates CPUs: the first group is for CPU 0, and the last also for
all CPUs after it.

```yaml
    BHARAT_KMEM_ALLOCATOR: RT_POOL_STRICT
    BHARAT_KMEM_RT_OBJECTS: "0,64,32,16,8,0,0,0/0,64,32,16,8,0,0,4"   # CPU 0: 16 KiB, the others: 32 KiB
```

- `AUTO`, the default, is `128,64,32,16,8,8,4,4` for every CPU.
- Each number is rounded up to fill 1, 2, 4 or more whole pages, and may be 0 to 256. The build prints the KiB
  for each CPU, and stops for a list that is wrong.
- A size with 0 serves nobody. Then SLAB takes over, or with `RT_POOL_STRICT` the request fails.

To find the numbers, measure the real workload under its highest load:

1. Build with `BHARAT_KMEM_RT_REPORT: ON` and sizes that are too large rather than too small.
2. Run the workload. When a number has changed, CPU 0 prints a line, at most once in 1,000 ticks:
   `KMEM_RT: cpu 1 used 0/0 2/64 2/32 0/16 0/8 0/0 0/0 4/4+2 refused 2`. This is the most that was used at once,
   of how many, for each size. `+2` means that a thread found none twice, and `refused` counts the failures in
   the strict mode.
   An admitted program has a line of its own: `KMEM_RT: cpu 1 program 12 used 0/0 1/8 ...`. The line of the
   CPU counts its objects as well.
3. `python3 tools/bench/rt_pool_sizes.py boot.log` shows a table and suggests the setting, with 50 % on top
   (`--margin`). If a pool was empty, its real need is unknown, so use the suggestion and measure again.
   The suggestion does not add up the parts of admitted programs, so compare it with their sum.
4. Turn the report off in the product. Printing takes time on CPU 0.

This shows what one workload needed. It does not prove that another one never needs more.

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
    BHARAT_KMEM_ALLOCATOR: RT_POOL   # or RT_POOL_STRICT
```

| Product | Recommended | Today |
|---|---|---|
| Desktop, Linux desktop or server, Android and mobile, AI workstation | `SLAB` | available |
| Data centre | `SLAB` | available. Placement by NUMA node is open |
| Small device with an MPU | `SLAB` | available. 52 KiB for each CPU is too much for 2.5 MiB |
| Automotive control unit, industrial controller | `RT_POOL` with sizes for the workload | available. The sizes must be measured with the real workload |
| Infotainment together with control, robotics | `RT_POOL`, which contains `SLAB` | available |
| Hard real-time product with safety requirements | `RT_POOL_STRICT` | available, with sizes for each CPU. Nothing is qualified for safety |

At present `riscv32_rtos_mpu_smp_headless`, `arm64_rtos_mmu_lite_smp_headless` and their benchmark targets
use `RT_POOL`. `riscv32_rtos_mpu_smp_strict_headless` tests the strict mode: on each of four CPUs a real-time
thread takes all blocks of 4 KiB, is refused one more, and another thread still gets memory. `rt-supervisor`
then starts two programs on each CPU, one with a part of its own and one that takes all it can get. It has its own
sizes, 112 KiB for four CPUs instead of 208, and prints how many are used.

## Rules for kernel code

- An interrupt handler gets only what its CPU keeps or a cache holds, and `kmalloc()` can return `NULL`. It
  must not free whole pages. After a quiet time a cache may hold one page only, so a handler that needs many
  objects at once must have them before.
- Real-time code allocates when it starts, not in its loop.
- `kfree()` takes only what `kmalloc()` or `kzalloc()` returned, and only once. Everything else stops the
  kernel with `KMEM: bad free of <address> from PC: <caller>`: a second release, a pointer into the middle of
  an object or block, and memory from elsewhere. To go on could give one object to two owners.
- **One case cannot be seen.** If somebody else got the object between the two releases, the second one
  frees it for them, because a pointer does not say whose it was. So set a pointer to `NULL` after `kfree()`.

## What the allocators do not do

A fixed number of steps is not a fixed time. Waiting for a lock, caches, the memory bus and the fallback of
`RT_POOL` all add to it, and no time was measured on hardware.

| Priority | Open | Today |
|---|---|---|
| P1 | Detection of a second release after somebody else got the object | not possible with a pointer alone |
| P2 | Return of empty pages at once when memory runs out | only every 1,000 ticks |
| P1 | Measured times of locks and disabled interrupts | bounds in steps, in the report |
| P1 | Use and exhaustion of the pools in a running product | the log of a build with `BHARAT_KMEM_RT_REPORT`. Programs cannot ask for them, because that needs a new kernel interface |
| P2 | Bounded blocks of any size, such as TLSF | no path that has to be bounded needs one |
| P2 | Placement of caches by NUMA node | none |

## Tests

| Test | What it checks |
|---|---|
| `quality/tests/host/mm/test_page_allocator.c` | joining, bounded release, misuse, remote frees with threads |
| `quality/tests/host/mm/test_slab_stock.c` | stocks, exhaustion, wrong pointers and second releases, the return of empty pages while others allocate |
| `quality/tests/host/mm/test_rt_pool.c` | who gets reserved objects, the fallback or its absence, frees by other CPUs, the parts of programs. Built for both modes |
| `core/lib/include/reserved_objects_check.h` | both sides of the boot check with two programs (`RT_PROGRAMS: RESERVED_OBJECTS`) |
| `tools/build/tests/test_rt_pool_config.py` | sizes for each CPU, wrong settings, the suggested sizes |
| `quality/benchmarks/kernel/kmem_bench.c` | instructions and times on four CPUs |
