---
title: Capability Space (CSpace)
status: Proposed
owner: Documentation Working Group
last_updated: 2026-12-31
tags:
  - docs
  - architecture
  - kernel
see_also:
  - README.md
---
# Capability Space (CSpace)

## Overview
A **Capability Space (CSpace)** is the complete set of capabilities available to a Thread or Task. It defines the boundary of what the task is permitted to access within the entire system.

## The CNode Tree
The CSpace is not a flat array; it is a directed graph built from nodes called **CNodes**.

1.  **CNode:** A kernel object that holds a fixed-size array of "slots" (entries).
2.  **Slots:** Each slot can hold exactly one capability and tracks its state using metadata (e.g., `in_use`, `generation`).
3.  **Hierarchy:** A capability in a CNode slot can point to another CNode, creating a tree or directed graph.

To ensure strict parent/child tracking across tables (e.g., during delegation), each capability slot holds a `cap_handle_t` referencing:
- `parent`: The slot and table that created this capability.
- `first_child`: The first child capability delegated directly from this slot.
- `next_sibling`: Other capabilities derived from the same parent.

All three links stay on one CPU. [Distributed Capability Consistency](distributed-capability-consistency.md) describes children on other CPUs.

These links form the backbone of the kernel's revocation algorithm. To avoid stale pointers, a `generation` counter is tied to every handle link, verifying validity before traversal.

```mermaid
graph TD
    Root(Root CNode) -->|Slot 0| Endpoint(IPC Endpoint)
    Root -->|Slot 1| CNodeA(Level 1 CNode)
    Root -->|Slot 2| CNodeB(Level 1 CNode)
    CNodeA -->|Slot 0| Frame1(4KB Memory Frame)
    CNodeA -->|Slot 1| Frame2(4KB Memory Frame)
    CNodeB -->|Slot 0| TCB(Thread Control Block)
```

## What the Kernel Implements Today

A process has one table of slots (`capability_table_t`), not yet a tree of CNodes.

| | Slots | Kernel memory |
|---|---|---|
| New process | 20 | 1 page |
| Each time all slots are in use | 25 more | 1 more page |
| Limit, with address translation | 1,020 | 41 pages |
| Limit, MPU-only builds | 220 | 9 pages |

- The CPU that owns the table adds the page when a grant, a delegation or a received message needs a slot. This is also the case when another CPU asks for it. At the limit, or without memory, the operation fails as it did with a full table before. The pages count towards the memory limit of the process, see [memory-limits.md](../../memory/memory-limits.md).
- An entry never moves, so locators and links stay valid when the table grows. The table keeps its pages until the process ends.
- A capability id holds the slot number + 1 in its low 16 bits, and the kernel goes straight to that slot. The format did not change.
- The high 16 bits are the low half of the slot's generation, which rises when the slot is filled and when it is freed. 0 is left out, because it means no capability. The kernel counts in 32 bits, and locators compare all of them. A handle therefore comes back after its slot was used 65,535 times. A program must drop a handle that it closed or that fails, and not keep it for later.
  - Such a handle can only name another capability of the **same program**. What the kernel keeps itself compares more: messages, parents and children use locators, and a working copy on another CPU is checked against its parent.
  - Ruling it out for the program as well needs a wider handle. That would change the ABI and needs a review of its own.
- An entry knows its neighbours in the list of its siblings, so it leaves the list without a search. With up to 1,020 children in one table, searches would add up when a process ends.
- Use `cap_table_entry()` and `cap_table_slots()`. `entries[]` is only the first page.

`vm_manager` holds one capability for each mapping of its clients. It keeps at most 256, and at most 128 and 8 address spaces for one client. A boot test runs a program that holds 100 mappings at once.

## Addressing Capabilities (CSpace Index)
When a user thread performs a system call to invoke a capability (e.g., `ipc_endpoint_send`), it passes a **CSpace Index (CPTR)** instead of a pointer.

- **CPTR (Capability Pointer):** A multi-level index (often an integer) that the kernel uses to traverse the CNode tree to find the correct capability slot. This is analogous to how a Virtual Address traverses a multi-level page table to find a physical frame.

For example, a 32-bit `CPTR` might use the top 10 bits to index the root CNode, the next 10 bits for a level 1 CNode, and the final 12 bits for a level 2 CNode slot.

## CSpace Construction
When a task is created (`process_create()`), the kernel allocates a root CNode and populates it with a base set of capabilities (e.g., its own TCB, its root VSpace, an IPC endpoint to its parent). All other capabilities must be explicitly granted (delegated) by other tasks or retyped from Untyped memory.