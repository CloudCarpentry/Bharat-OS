---
title: 'ADR-023: Explicit Kernel Heap and NUMA Fault Policy'
status: Accepted
owner: Memory Working Group
last_updated: 2026-12-30
tags:
- doc
see_also:
- none
---
# ADR-023: Explicit Kernel Heap and NUMA Fault Policy

## Decision

Kernel heap selection is an orthogonal generated build capability named
`BHARAT_KMEM_ALLOCATOR`; kernel code must not infer it from a scheduler enum.
`AUTO` currently resolves to the existing SLAB backend for every profile.
`SLUB` and `SLOB` fail during configuration, because they do not exist.

`RT_POOL` (since BH-KMEM-002) is the SLAB backend with objects in front of it
that each CPU reserves when it starts. Only threads above background priority
get them, which is the class rule of the scheduler. Such an allocation asks
neither the page allocator nor a shared cache, whatever other threads used up.
An empty pool is counted, and the thread is then served like any other. A CPU
that cannot reserve its objects stops the boot.

`RT_POOL_STRICT` is the same backend for products in which a real-time thread
must never depend on shared memory. There a thread whose own priority is above
background and below system gets a reserved object or `NULL`, for every size,
and nobody else gets reserved objects. Setup uses shared memory in both modes:
the start of a thread, and a table that a CPU creates once and keeps. An inherited priority does not count here,
because otherwise the holder of a lock could fail, or could use up the pools.

How much a CPU reserves is a decision of the product, `BHARAT_KMEM_RT_OBJECTS`,
with its own numbers for each CPU. It is fixed when the kernel is built: a
reservation that could change at run time could also fail at run time.

A priority says who may use reserved objects, but not that there are enough for
each program. So the launcher can admit a program: operation 53 of
`CAPABILITY_INVOKE`, `BH_PROCESS_OP_RESERVE_OBJECTS`, divides what the CPU has
reserved already. It needs `PROCESS_MANAGE` on the program. It takes all objects
or none, and an admitted program never uses the common ones, so its part is also
its limit. The first program gives from what is common, and every other launcher
only from its own part. The kernel knows no deadlines and no roles here: which
program gets how much is the decision of the service that starts it. The number
and the 32 bytes of `bh_process_reserve_t` are part of the native ABI.

`kfree()` stops the kernel for everything that it can recognise as wrong: a
second release, a pointer that is not the start of an allocation, and memory
that `kmalloc()` did not give out. Ignoring a second release would hide an error
that hands one object to two owners as soon as the timing changes.

This fail-closed resolver is intentional. SLOB is not a hard-real-time or
safety allocator: first-fit search and fragmentation make its latency
unbounded.

A SLAB cache gives empty pages back to the page allocator, but only from a
background thread and never in `kfree()`, whose length must not depend on
whether an object was the last one of its page. Each cache keeps one page.

An interrupt handler may allocate only what its CPU keeps or what a cache holds,
and may not free pages beyond that. The page allocator refuses the rest.

Threads retain the complete `numa_affinity_t`, including `LOCAL_PREFERRED`,
`BIND`, and `INTERLEAVE`. Demand faults pass the policy and fault virtual
address to PMM. `BIND` and the selected `INTERLEAVE` node are strict and never
fall back; `LOCAL_PREFERRED` may fall back. Invalid strict nodes fail allocation.
The node identifier remains 16-bit so `NUMA_NODE_ANY` cannot be truncated.

Anonymous fault zeroing uses the physical-map abstraction. A physical page
that cannot be mapped for initialization is released and the fault fails
closed. Fault addresses and object offsets are checked before allocation.

## Ownership and synchronization

The thread owner core owns its NUMA policy. Scheduler migration transfers that
policy with the thread; remote code must not directly mutate it. PMM retains
ownership of node-zone and per-core page-cache state and performs fallback only
when the supplied policy permits it.

## Qualification boundary and production roadmap

This ADR does **not** claim that the current heap or VM objects are production
complete. Enabling an advanced heap requires, in the same change:

* SLUB: owner-core fast paths, bounded remote-free queues, slab lifecycle and
  reclaim, corruption detection, NUMA creation, and 2/4-CPU SMP stress.
* SLOB: overflow-safe alignment, split/coalesce, invalid-free rejection,
  exhaustion/reuse and fragmentation tests; only for constrained non-hard-RT.
* VM objects: synchronized resident-page indexing, same-page reuse,
  destruction reclamation, shared backing, and PTE access translation.
* MEM-P0 kernel VA authority: one kernel address space, an SMP-safe VA arena,
  physical-page tracking, complete rollback, overlap protection, and `kvfree`
  reclamation. The former `kvmalloc` was not that authority and is gone.

Capability CSpace ownership is unchanged. Its transitional global table pool is
a separate P0: owner cores must mutate their own CSpaces and cross-core
grant/revoke must use the typed capability command path.

## Guide

[Kernel Memory Allocators](../architecture/memory/kernel-memory-allocators.md) explains the allocators with
diagrams, and says which one suits which product.

## Backends

The policy compiles for MMU, MMU-Lite, and MPU builds. Profiles without demand
paging do not execute the fault path; they still use the explicit heap resolver.
