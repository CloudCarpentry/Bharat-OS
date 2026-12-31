# BH-KMEM-002: Deterministic memory allocation

Compared with `developer` at `9a8ac81a`. The decisions are in
[ADR-023](../adr/ADR-023-kernel-heap-and-numa-fault-policy.md), and an introduction with diagrams in
[Kernel Memory Allocators](../architecture/memory/kernel-memory-allocators.md).

## What the backends were

| `BHARAT_KMEM_ALLOCATOR` | What it built | State |
|---|---|---|
| `AUTO`, `SLAB` | `slab.c` | in use by every target on every architecture |
| `SLUB` | `slub.c` | an old copy of `slab.c` without the CPUs' stocks and with a search bit by bit; no target, no test |
| `SLOB` | `slob.c` | first fit without joining free blocks, and `kfree()` guessed what a pointer was; no target, no test |
| `RT_POOL` | `slab.c` | a name only. Nothing reserved anything |

ADR-023 says that the last three fail at configuration. They did not.

Who allocates while programs run: processes, threads (stack of 16 KiB, FPU state), capability tables
(3.5 and 4 KiB), mappings, records of capability accesses, executables, Linux processes and pipes. The
paths for messages, wake-ups, timers and interrupts allocate nothing, except that a program which
receives many capabilities gets a further block for its table.

## What was wrong

1. **A release could take 32 pages of work with interrupts off.** When a CPU already kept 128 free pages,
   `mm_free_page()` gave 32 of them back at once and also filled each with `0xAA` a second time.
2. **A release searched a list.** To join two free blocks, it looked for the neighbour in the free list.
   The list has no limit.
3. **A page could belong to two owners.** When a CPU freed another CPU's page, it put it into that CPU's
   inbox and only then cleared the page's state. The owner could already have given it to somebody else.
4. **Memory for DMA could stop the kernel.** Freeing two or more pages reported a double free if one of
   them had been the second half of a joined block.
5. **`kmalloc()` of more than half of the address space never returned.** The size it counted up to
   overflowed.
6. `kfree()` compared an address with up to 448 pages, and an allocation looked at up to 64 full pages with
   interrupts off.
7. A large block failed although only this CPU's own 128 single pages were missing for it.
8. The page allocator takes locks with interrupts enabled. Nothing stopped an interrupt handler from
   using it and waiting for ever.
9. `kvmalloc()` lost memory on every failure and made an address space for each page. Nobody called it.

## What changed

**Page allocator.** The state of a page now says whether it is on a free list or kept by a CPU, so joining
needs no search: at most 11 steps. A release puts back one page. An allocation takes back at most 8 pages
from other CPUs, not 32. In an interrupt handler an allocation gets what the CPU keeps or fails, and a
release that needs a lock stops the kernel with a message. A page that waits for its owner is protected
against a second release too.

**SLAB.** The description of a page names its cache, and each cache has a bit for every page with a free
object. Each cache has its own lock. The smallest object of a cache of one's own is 32 bytes, not 16.

**RT_POOL now exists** (`rt_pool.c`). It stands in front of SLAB:

- Each CPU reserves objects when it starts: 128 of 32 bytes, 64 of 64, 32 of 128, 16 of 256, 8 of 512,
  8 of 1,024, 4 of 2,048 and 4 of 4,096. That is 52 KiB for each CPU that starts. If there is no memory
  for it, the kernel stops.
- Only threads above background priority get them (8 and more). That is the rule by which the scheduler
  already places real-time and system threads. Priority that a thread inherits counts.
- They depend neither on the page allocator, nor on a refill, nor on what other threads used up.
- If a pool is empty, the thread is served by SLAB, and the pool counts it (`rt_pool_state()`).

**Removed:** `slub.c`, `slob.c`, `kvmalloc()`, and a host test that no build ran. `SLUB` and `SLOB` now fail
at configuration.

## Single operations

1,000 instructions, counted by the emulator, with four CPUs. p50, then the largest of 401 samples. Reading
the clock is included: 0.05 on ARM64 and 4.4 on RISC-V 32.

| | ARM64 before | after | RISC-V 32 MPU before | after |
|---|---:|---:|---:|---:|
| Allocate 64 bytes | 0.16, 0.85 | 0.16, 0.85 | 4.5, 5.7 | 4.6, 5.0 |
| Free 64 bytes | 0.42, 0.85 | 0.18, 0.59 | 6.9, 7.5 | 4.6, 5.2 |
| Allocate 1,024 bytes | 0.35, 0.96 | 0.26, 0.58 | 4.7, 6.6 | 4.7, 6.0 |
| Free 1,024 bytes | 0.61, 0.67 | 0.19, 0.19 | 7.3, 8.0 | 4.6, 5.2 |
| The last free 1,024 bytes | 1.66, 1.68 | 0.26, 0.27 | 6.1, 6.7 | 4.7, 5.3 |
| None left | 1.62, 1.62 | 0.16, 0.18 | 6.0, 19.0 | 4.6, 22.6 |
| Free a page | 0.88, 0.93 | 0.35, 0.35 | 12.9, 13.5 | 12.1, 12.7 |
| Free one of 401 pages | 0.93, **12.4** | 0.45, **0.8** | 12.8, **265.1** | 12.3, **13.0** |
| Free 8 KiB in fragmented memory | 0.96, 2.2 | 0.40, 0.9 | 12.9, 13.6 | 12.3, 12.9 |

The same release of one of 401 pages went from 34.6 to 1.5 at most on x86_64, and from 47.5 to 2.5 on
RISC-V 64. The two largest numbers for "None left" on RISC-V 32 contain an interrupt.

A real-time thread takes a reserved object of 1,024 bytes in 4.6 (largest 5.2) and frees it in 6.6 (7.2) on
RISC-V 32, while the cache for that size has nothing left.

**Slower:**

- Allocating and freeing 32 objects of 32 bytes in a row, which the old search always found first:
  11 to 12 % on the 64-bit architectures. Behind full pages the same work needs 45 to 57 % less.
- Allocating many single pages in a row, or a block of 16 KiB: 40 to 100 instructions, 8 to 17 %. The
  release saves more than that.

**Programs.** Linux programs on x86_64: no operation is more than 1 % slower. `fork()` of a program with
16 MiB that is copied at once needs 20 % less, and with `exec` 10 % less. Native programs: starting a
thread needs 3 % less on ARM64, messages the same.

**Four CPUs at once** on ARM64, in microseconds, median of 3 starts, p50 and p99:

| | Before | After |
|---|---:|---:|
| Allocate and free 64 bytes, one CPU | 0.70, 3.2 | 0.62, 1.0 |
| the same, four CPUs | 1.46, 3.6 | 1.16, 3.2 |
| Allocate 1,024 bytes while the others do too | 1.31, 8.3 | 1.63, 10.7 |
| Free 1,024 bytes while the others do too | 1.39, 6.9 | 1.18, 15.3 |
| Allocate and free a page, four CPUs | 1.31, 6.6 | 2.20, 5.0 |

The last three rows show no reliable difference. The same version varied by a factor of up to 2.8 between
two starts on this shared host, and in the third start both versions needed the same for pages (1.27 and
1.34). Objects of 512 bytes and more still go to one lock for all CPUs.

## Interrupts off and locks

Nothing measures these times directly. The bound is the number of steps:

| Section | Interrupts off | Lock held |
|---|---|---|
| Take or return a CPU's own object or page | one | none |
| Take or return 8 objects | 8, in at most 8 pages | the cache |
| Return a page or block | none | the zone: at most 11 joins |
| Get up to 32 single pages | 32 | the zone |
| Get a block | none | the zone: at most 192 lists and 11 splits |
| A reserved object | at most 4 words | the pool |

Two loops have no such limit. An allocation that must lie below 4 GiB skips free blocks above it, so
memory for such devices is not for a real-time thread. And a lock is not fair: a CPU can lose it to others
again and again. The pool's lock is only wanted by its own CPU and by those that free its objects.

## Memory

| Kernel for RISC-V 32, 2.5 MiB, in bytes | Before | After |
|---|---:|---:|
| `.text` | 470,104 | 467,264 |
| `.bss` | 364,920 | 353,720 |

`slab_caches` and `g_stocked` are 11 KiB smaller on every architecture. With `RT_POOL` add 52 KiB for each
CPU, and 3.5 KiB of tables on RISC-V 32 with 8 CPUs. The small targets therefore stay on `SLAB`.

## What is not solved

This is the state at the end of BH-KMEM-002. The guide has the [whole list with priorities](../architecture/memory/kernel-memory-allocators.md#what-the-allocators-do-not-do).

- SLAB never gives pages back, and a size ends at 64 pages. A program can use up a size for other
  programs with many mappings. With `RT_POOL` real-time threads do not depend on it any more.
- Up to 128 single pages of each *other* CPU cannot help a large block.
- Starting a program or a thread stays unbounded work: it needs blocks larger than a page and clears them.
- The number of reserved objects is a first choice for all targets. `rt_pool_state()` says how many were
  needed, and nothing shows it to a person yet.
- Freeing a page fills it with `0xAA`. On RISC-V 32 that is most of the 7,700 instructions.

**Another allocator such as TLSF** would add bounded blocks of any size. No path that has to be bounded
needs one: they use fixed sizes of at most 4 KiB. So it was not added.

## Decision of the owner

`RT_POOL` is on in `riscv32_rtos_mpu_smp_headless`, `arm64_rtos_mmu_lite_smp_headless` and their
benchmark targets. `AUTO` still means `SLAB` everywhere. The owner decided on 2026-12-30 that
it stays opt-in, because it costs 52 KiB for each CPU.

These are counts and times of an emulator. They compare two versions, and are no bounds for the worst case
on any hardware.
