---
title: Priority & Priority Inversion
status: Proposed
owner: Documentation Working Group
last_updated: 2026-12-30
tags:
  - docs
  - architecture
  - kernel
see_also:
  - README.md
---
# Priority & Priority Inversion

## Overview
Threads (`bh_thread_t`) in Bharat-OS have an assigned priority level that determines their relative importance to the system. Higher-priority threads receive more CPU time or preempt lower-priority threads.

## Static vs. Dynamic Priority
-   **Static Priority (RT):** Threads with a hard real-time profile (`BHARAT_KERNEL_PROFILE_RT`) have a static priority (e.g., 0 to 99, where 99 is highest). This priority *never changes* during normal execution unless explicitly modified by a capability-authorized system call.
-   **Dynamic Priority (GP):** General-purpose threads have a base priority (e.g., a "nice" value). The scheduler (CFS or MLFQ) dynamically adjusts their *effective* priority based on their recent CPU usage. Interactive threads (GUI) that frequently block on I/O are temporarily boosted to remain responsive, while CPU-bound threads (compilers, video encoders) are penalized to prevent starving the system.

## The Priority Inversion Problem
Priority inversion occurs when a high-priority thread (H) is forced to wait for a low-priority thread (L) because L holds a mutually exclusive resource (a mutex) that H needs. This becomes a severe problem if a medium-priority thread (M) preempts L, effectively delaying H indefinitely.

```mermaid
sequenceDiagram
    participant H as Thread H (High Prio)
    participant M as Thread M (Medium Prio)
    participant L as Thread L (Low Prio)
    participant Mutex as Mutex (Resource X)

    L->>Mutex: Locks Mutex X (Success)
    M->>L: Preempts L (M starts running)
    H->>M: Preempts M (H starts running)
    H->>Mutex: Attempts to Lock Mutex X (Fails, Blocked)
    H-->>L: H is now waiting on L
    L-->>M: L cannot run because M is higher priority
    M->>M: M continues running indefinitely (Inversion!)
```

## Solutions in Bharat-OS

### 1. Priority Inheritance (PI) Protocol (Real-Time Profile)
`bh_rt_mutex_t` of the SDK, and `PTHREAD_PRIO_INHERIT` locks of Linux programs, implement the Priority Inheritance Protocol for the threads of one program, see [Locks with priority inheritance](realtime.md#locks-with-priority-inheritance).

-   **Mechanism:** When Thread H blocks on a mutex held by Thread L, the kernel temporarily *boosts* Thread L's effective priority to match Thread H's priority.
-   **Effect:** Thread L now runs at priority H, preventing Thread M from preempting it. Thread L quickly finishes its critical section, unlocks the mutex, and its priority is immediately returned to its original low value. Thread H is then unblocked and acquires the mutex.
-   **Chain of Inheritance:** If Thread L was blocked on a second mutex held by Thread X, Thread X would also be boosted to priority H (transitive inheritance).

### 2. Fast User-Space Mutexes (Futex-like)
For GP-profile tasks using the standard user-space fast-path mutexes (futexes), there is *no* priority inheritance, because the kernel does not know who has the lock. That includes the usual locks of Linux programs.
-   **Alternative:** Native programs use `bh_rt_mutex_t` where priority inversion is a concern. It also needs the kernel only if a thread has to wait.

### 3. AI Governor Monitoring
The AI Governor service monitors context switches and thread blocking states (`ai_sched_update_telemetry()`). If it detects a long-running priority inversion scenario (a high-priority thread blocked for an excessive duration), it can issue an `AI_ACTION_ADJUST_PRIORITY` IPC message to manually boost the blocking thread, acting as a coarse-grained, asynchronous PI mechanism for non-RT tasks.