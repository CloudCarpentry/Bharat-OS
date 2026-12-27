---
title: Bharat-OS Unified Execution Core (BUEC) Architecture
status: active
owner: Kernel & Personality Architecture Team
last_updated: 2026-12-27
tags:
  - docs
  - architecture
  - kernel
  - buec
  - personalities
see_also:
  - ../personalities/windows-compat-personality.md
  - ../personalities/linux-compat-personality.md
  - ../personalities/android-compat-personality.md
  - smp-performance-baseline.md
version: 1.0
---

# Bharat-OS Unified Execution Core (BUEC)

## Overview

The **Bharat-OS Unified Execution Core (BUEC)** is the architectural blueprint for evolving Bharat-OS's process, thread, synchronization, and multi-personality execution model without sacrificing its capability-based microkernel and per-core ownership foundations.

**Core Design Objective:**
> One small, secure, highly optimized kernel execution engine, with native Bharat-OS applications receiving the shortest execution path and compatibility personalities (Linux, Android, Windows) translating directly onto the same underlying kernel mechanisms without duplicate schedulers, duplicate process databases, or unnecessary translation overhead.

![Bharat-OS Unified Execution Core Architecture](assets/buec-architecture.svg)

---

## Five Foundational Architectural Decisions

1. **Decouple process lifetime from the primary thread (`BH-PT-001`)**: Separate process state, thread execution state, and retained exit-status object references so Linux (`exit` vs `exit_group`), Windows (`ExitThread` vs `ExitProcess` + post-exit `HANDLE` queries), and Native apps share one lifecycle model.
2. **Distributed execution with owner-controlled resources (`BH-PT-007`)**: Keep routine execution and safe read paths local via the four-path operation model while routing authoritative mutations to the resource owner over bounded uRPC messages without migrating the calling thread.
3. **One universal synchronization engine (`BH-PT-008`)**: Back native mutexes, Linux `futex`, Android Bionic locks, and Windows `WaitOnAddress` / NT events on a single keyed wait-queue engine with monotonic HAL deadlines (`bh_ktime_now()`).
4. **Transactional process spawn & immutable executable sharing (`BH-PT-005`, `BH-PT-009`, `BH-PT-010`)**: Replace multi-hop eager-copy creation with atomic rollback transactions, reusable read-only image objects, and copy-on-write address spaces.
5. **Thin ABI personalities over common mechanisms (`BH-PT-011`, `BH-PT-013`, `BH-PT-014`)**: Personalities live strictly in `core/personalities/` and translate foreign ABIs into native kernel primitives without polluting `core/kernel/`.

---

## Four-Path Kernel Operation Model

```mermaid
flowchart LR
    Call["Application Operation"] --> Check{"Requires Kernel?"}
    Check -- "No" --> PathA["Path A: Userspace\nAtomics · TLS/TEB · Fast Info Page"]
    Check -- "Yes" --> Local{"Uses Home-CPU\nMutable State?"}
    Local -- "No (runs_on_any_cpu)" --> PathB["Path B: Local Kernel\nYield · TID/TEB · Monotonic Clock"]
    Local -- "Read-Only Validated Cap" --> PathC["Path C: Authorized Local\nGeneration-Checked Read Access"]
    Local -- "Authoritative Mutation" --> PathD["Path D: Owner-Directed\nBounded uRPC Request to Owner Core"]
```

---

## Independent Process Lifecycle State Machine

```mermaid
stateDiagram-v2
    [*] --> ALLOCATED
    ALLOCATED --> CONFIGURING: Reserve quotas & capabilities
    CONFIGURING --> READY: Map image, stack, TLS
    CONFIGURING --> REAPED: Rollback on failure
    READY --> RUNNING: Activate initial thread
    RUNNING --> TERMINATING: Last thread exits / Explicit terminate
    TERMINATING --> QUIESCED: All threads stopped & TLBs flushed
    QUIESCED --> EXITED: Release VM, retain exit status object
    EXITED --> REAPED: Parent reaps / Last HANDLE closed
    REAPED --> [*]
```

---

## Work Package Dependency Sequence

```mermaid
flowchart TD
    PT002["BH-PT-002: Performance Baseline"] --> PT001["BH-PT-001: Independent Lifecycle"]
    PT001 --> PT003["BH-PT-003: Remove Linear Scans"]
    PT001 --> PT004["BH-PT-004: Native Thread SDK & TLS"]
    PT001 --> PT005["BH-PT-005: Transactional Spawn"]
    PT003 --> PT008["BH-PT-008: Universal Wait Engine"]
    PT003 --> PT007["BH-PT-007: Distributed Syscall Execution"]
    PT005 --> PT009["BH-PT-009: Immutable Image Cache"]
    PT009 --> PT010["BH-PT-010: Copy-on-Write Address Spaces"]
    PT008 --> PT011["BH-PT-011: Linux fork/exec/wait/signals"]
    PT010 --> PT011
    PT011 --> PT013["BH-PT-013: Android Zygote Templates"]
    PT008 --> PT014["BH-PT-014: Windows NT Lifecycle & Handles"]
    PT001 --> PT014
    PT011 --> HW["BH-PT-018: Real Hardware Qualification"]
    PT013 --> HW
    PT014 --> HW
```

---

## Profile-Dependent Feature Gating

BUEC mechanisms remain optional for tiny embedded profiles (`MPU` / `MMU_LITE`) while mandatory security invariants (capability mediation, generation checks, memory isolation, fault-safe usercopy) are **never** disabled:

| Mechanism | Tiny / MPU | MMU-Lite | Desktop / MMU-Full |
|---|---|---|---|
| Native process & thread engine | Yes | Yes | Yes |
| Capability mediation & isolation | Mandatory | Mandatory | Mandatory |
| Universal wait engine | Compact | Yes | Yes |
| Copy-on-write (`BHARAT_ENABLE_COW`) | No | Optional (default off) | Yes |
| Linux personality | Optional | Optional | Yes |
| Android personality | Off | Off | Optional |
| Windows/NT personality (`BHARAT_ENABLE_SUBSYS_WINDOWS`) | Off | Optional | Optional |
