---
title: PMM Per-Core Ownership
status: Draft
owner: Documentation Working Group
last_updated: 2026-12-30
tags:
  - docs
  - architecture
  - memory
see_also:
  - README.md
  - kernel-memory-allocators.md
---
# PMM Per-Core Ownership

## Overview
Bharat-OS PMM uses per-core magazines for order-0 pages to reduce lock contention and improve performance.
[Kernel Memory Allocators](kernel-memory-allocators.md) shows where it stands below `kmalloc()`.

## Ownership Rules
- Each page has an `owner_core_id`: the CPU that allocated it last.
- A single page goes back to its owner. The owner keeps up to 128 for each NUMA node, and further ones go to the zone.
- Another CPU puts the page into the owner's `remote_inbox`. The owner takes back at most 8 of them in one allocation.

## States of a free page
| State | Where the page is | Who may change it |
|---|---|---|
| `FREE`, order 0 or more | first page of a block on a free list of the zone | the holder of the zone's lock |
| `FREE`, order -1 | behind the first page of such a block | the holder of the zone's lock |
| `CACHED` | kept by one CPU | that CPU, with interrupts disabled |
| `REMOTE_FREE_PENDING` | in the owner's inbox | the owner |

Only a page on a free list is `FREE` with an order. So a release finds out from the neighbour's description
whether the two can join, and never searches a list. A page's state changes before others can find the page.

## Invariants
- Pinned pages cannot enter the per-core cache.
- A second release of a page in any of these states stops the kernel.
- If the inbox of the owner is full, the page goes to the zone.
- Before a larger block fails, the CPU gives what it keeps to the zone.
- An interrupt handler gets only what its CPU keeps. Releasing a page that needs a lock stops the kernel there.

## Stats
Per-core stats track:
- Alloc hits/misses.
- Refills and drains.
- Remote enqueue counts and failures.
