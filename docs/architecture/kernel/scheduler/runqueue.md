---
title: Runqueue Design
status: Proposed
owner: Documentation Working Group
last_updated: 2026-04-25
tags:
  - docs
  - architecture
  - kernel
see_also:
  - README.md
---
# Runqueue Design

## Overview
In the Bharat-OS multikernel design, scheduling is fundamentally decentralized. There is no single global lock or global runqueue for the entire system, as this would become a massive bottleneck on 64+ core machines.

## Per-CPU Runqueues
Every CPU core maintains its own completely independent `runqueue_t` structure.

-   **Locality:** A thread (`bh_thread_t`) is assigned to a specific CPU's runqueue when it becomes `Ready`.
-   **Locking:** Because only the local CPU accesses its own runqueue during a context switch, the scheduler can operate locklessly (or with a very fast, uncontended local spinlock disabled with local IRQs off) in the fast path.
-   **Cache Affinity:** Keeping a thread on the same CPU maximizes the L1/L2 cache hit rate, improving performance.

```mermaid
graph TD
    subgraph Core 0
        RQ0[Runqueue 0] -->|Dispatches| CPU0((CPU 0))
        RQ0 --> ThreadA[Thread A]
        RQ0 --> ThreadB[Thread B]
    end

    subgraph Core 1
        RQ1[Runqueue 1] -->|Dispatches| CPU1((CPU 1))
        RQ1 --> ThreadC[Thread C]
    end

    subgraph Core N
        RQN[Runqueue N] -->|Dispatches| CPUN((CPU N))
        RQN --> ThreadD[Thread D]
        RQN --> ThreadE[Thread E]
    end
```

## Remote Enqueue and Cross-Core Wakeup

When a thread must be awakened or migrated to a core different from the one currently executing (e.g., Core X enqueuing to Core Y), Bharat-OS utilizes a decoupled, asynchronous enqueue mechanism to preserve local runqueue ownership:

1. **Pending Inbox:** Core X briefly acquires the remote runqueue lock of Core Y, places the newly runnable thread into a specialized `pending_inbox` list, and sets a `resched_pending` flag.
2. **Inter-Processor Interrupt (IPI):** Core X issues an IPI to Core Y.
3. **Local Dispatch:** Core Y receives the IPI, triggering a `sched_reschedule()`. Core Y then drains its `pending_inbox` natively, evaluates priorities, and potentially preempts its currently running thread.

This architecture ensures that the remote core always retains ultimate authority over its local `ready_queue` and preemption decisions, maintaining strict multikernel isolation boundaries while minimizing cross-core lock duration. Successive remote enqueues before the inbox is drained are coalesced into a single IPI to prevent interrupt storms.

## Load Balancing (Cross-Core Migration)
While per-CPU runqueues are fast, they can lead to imbalance (e.g., Core 0 has 10 busy threads, Core 1 is idle). The kernel moves threads that wait to CPUs that have less to do. A thread moves only to a CPU that its affinity allows.

The code is in `core/kernel/src/sched/sched_migrate.c`. It has run in QEMU only.

### 1. What the kernel does itself
-   **A new thread of a program starts where the fewest threads are** (`sched_spread_new_thread()`). It holds nothing in the kernel and has nothing in a cache yet, so this is the cheapest moment to move it.
-   **A new thread stays if it would be through before it could start elsewhere.** Nothing says how long a new thread will run, so the kernel goes by the threads that this program had before: how long they ran from their start to their end (`thread_run_ns`), and how much later one started that was sent to another CPU (`thread_send_ns`). One long thread is enough to let the next ones go, and it takes several short ones to keep them here again, because a long thread that has to wait loses more than a short one that travels. If another thread waits here already, or if nothing is known yet, the new one goes.
-   **Two threads that only wake each other in turn come together** (`sched_note_wakeup()`). Two CPUs do no more work than one for them, but each wake-up needs a message to the other CPU. The sign for it: within two ticks, 16 waits of a thread were ended by the same other CPU, and that CPU had nothing to do each time. Then the thread moves there when it leaves the kernel. Only one of the two moves: the one that is away from home, and if both are, the one on the CPU with the higher number.
-   **Every fourth tick a CPU gives away a thread that waits**, if another CPU has fewer threads than wait here (`sched_share_load()`). Each CPU gives, and none takes from another, so no CPU touches the run queue of another one.
-   **The load that a CPU publishes counts the running thread.** Threads that are on their way to a CPU count there as well, so several threads that start at once do not all go to the same CPU.
-   **A thread that leaves is taken off the run queue at once.** It does not run here while the move goes on. If the other CPU refuses it, it is queued here again.
-   **An idle CPU does not look for work.** It sleeps without a tick, and the CPU with the waiting threads finds it.

NUMA nodes, CPUs of different speed and shared caches are not considered yet.

### 2. AI Governor Directed Migration (Control-Plane), proposed
The user-space AI Governor service has a global view of all cores' telemetry (IPC, CPI, cache misses, thermal status).

-   **Push Migration:** The AI Governor sends a suggestion (`AI_ACTION_MIGRATE_TASK`) to the kernel to move Thread A from Core 0 to Core 1 (perhaps because Core 1 is a "big" performance core and Thread A is compute-bound, or Core 0 is getting too hot).
-   **Execution:** The kernel validates the capability, dequeues the thread from Core 0's runqueue, updates the thread's CPU affinity mask, and enqueues it on Core 1's runqueue.

### 3. URPC and Multikernel Invariants
Because Bharat-OS is a multikernel, migrating a thread across cores is more complex than in a monolithic SMP kernel.

-   **Capability Table Replication:** The thread's Task relies on a capability table (`CSpace`). If the task has never run on Core 1 before, Core 1's local replica of the capability table must be synchronized (via a URPC message) before the thread can execute safely.
-   **Page Table Roots:** The thread's `ASpace` root must be loaded into the hardware MMU (e.g., CR3 on x86, TTBR0 on ARM) of the new core.