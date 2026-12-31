---
title: "ADR-016: Owner-Local Scheduler Entities and Five-Phase Transactional Migration"
status: Accepted
owner: Kernel Working Group
last_updated: 2026-04-26
tags:
  - docs
  - adr
  - sched
see_also:
  - docs/architecture/000_KERNEL_ARCHITECTURE.md
  - docs/adr/ADR-010-distributed-kernel-ownership.md
---
# ADR-016: Owner-Local Scheduler Entities and Five-Phase Transactional Migration

## Status

Accepted

## Context

Prior versions of the Bharat-OS scheduler relied on thread structures (`bh_thread_t`) that resided on their home core's runqueue memory, even when the thread was migrated to and executed on a remote CPU. When another core attempted to wake, block, or adjust the priority of a migrated thread, it would follow the stable Thread ID (TID) to the home core's slot and mutate scheduling states.

This shared-state behavior violated the strict single-ownership invariants of Bharat-OS's multikernel design. It allowed cross-core mutations, created race conditions on runqueue lists and sched tree nodes (like CFS and EDF rb_nodes), and compromised SMP stress reliability under heavy load. To achieve absolute multikernel ownership closure, we need a complete separation between stable thread identity and core-local mutable scheduling state.

## Decision

We will transition the scheduler to a **Sovereign Owner-Local Execution Model**. This decision establishes a strict boundary between stable thread identity and owner-local execution, coordinated via a reliable transactional transport protocol.

### 1. Stable Identity vs. Execution Entity

We separate `bh_thread_t` (representing stable, immutable identity) from `sched_entity_t` (representing owner-local mutable execution state):

*   **Stable Thread Identity (`bh_thread_t`)**:
    *   Remains permanently allocated in the static `rq->threads` pool on the thread's original home CPU (the identity authority).
    *   The `TID` format `[generation:32 | identity_home_cpu:16 | identity_slot:16]` remains completely stable and never changes during migration.
    *   The `bh_tid_home_core(tid)` (and its new explicit alias `bh_tid_identity_home_cpu`) identifies the **identity authority**, not the execution owner.
    *   Contains process relationships, capability tables, process IDs, and stable lifecycle contexts.
*   **Owner-Local Execution Entity (`sched_entity_t`)**:
    *   Physically allocated from the current `owner_cpu`'s sovereign local `entities` pool.
    *   Holds all scheduling-mutable fields (priority, state, vruntime, absolute_deadline, rb_nodes, CPU register contexts, and scheduling-used affinity/constraints).
    *   No runqueue node, scheduler tree node, register context, or mutable scheduling state is ever shared or mutated remotely.

### 2. Owner Locator

Instead of cross-core raw pointers, `bh_thread_t` tracks its current location using an opaque, value-copied locator:

```c
typedef struct {
    uint16_t cpu;
    uint16_t slot;
    uint32_t entity_generation;
    uint32_t migration_epoch;
} sched_owner_locator_t;
```

This locator allows O(1) resolution from TID -> identity home CPU -> owner locator -> current owner CPU + local entity slot. Generation and epoch checks prevent any stale-owner resolving or ABA issues.

### 3. Five-Phase Transactional Migration

Migration transfers execution state strictly by value through a 5-phase transactional protocol, coordinated by Owner CPU A:

1.  **RESERVE (`MIGRATE_RESERVE`)**: CPU A sends a reservation request to Target CPU B. B allocates an empty slot in its local `entities` pool and transitions its state to `SCHED_MIG_TARGET_RESERVED`. B returns the locator details.
2.  **FREEZE**: CPU A receives the reservation details. It freezes the local source entity: state becomes `SCHED_MIG_SOURCE_FROZEN`, `runnable = false`, dequeued from A's ready queues (the slot is kept locked).
3.  **STAGE (`MIGRATE_STAGE`)**: CPU A builds an immutable migration image and sends it by value to B. B pre-installs the register context, vruntime, and deadlines on the reserved entity, transitioning its state to `SCHED_MIG_TARGET_PREPARED` (frozen but not runnable).
4.  **OWNER_COMMIT (`COMMIT_IDENTITY`)**: CPU A submits `COMMIT_IDENTITY` to the Thread's Home CPU C (identity authority). CPU C performs a CAS-like verification and updates the stable identity owner to B.
5.  **ACTIVATE (`MIGRATE_ACTIVATE`)**: CPU A sends `ACTIVATE` to B. B transitions the pre-installed entity to `SCHED_MIG_NONE` and enqueues it on its local ready queues.
6.  **RETIRE**: CPU A receives ACK for activation, frees the source entity slot on A, and releases the transaction.

### 4. Identity Commit Semantics

The TID's home CPU acts as the authoritative ownership serialization point. The `COMMIT_IDENTITY` command behaves like a distributed compare-and-swap (CAS), verifying that the old owner and epoch match exactly before committing the new owner locator. Duplicate identical commits are idempotent and safely ACKed, while conflicting ownership states fail closed.

### 5. Reliable Completion Transport

To prevent ring congestion and lost completions, we replace completion FIFOs with per-outbound-slot completion cells (`completions[SCHED_REMOTE_CMD_CAPACITY]`).
*   Every allocated outbound command slot owns its designated completion cell on the origin CPU.
*   The origin CPU arms the cell, publishes the remote command, and polls the cell.
*   The responder writes the ACK/NACK directly to the origin's cell with generation checks, preventing late ACKs from overwriting slot reuses.
*   This design guarantees zero-drop, ABA-safe completion delivery with bounded memory.
*   A core never sends itself a command. A kernel built for one core (`BHARAT_MAX_CORES=1`) therefore has a capacity of zero: no command slots, no inbox, no completion cells and no record of transactions.
*   The entity pool always has room for every thread slot of the core and for the threads that the kernel starts on it. With several cores it has at least 256 entries, and threads from other cores use what is left. A move that finds no room is refused in RESERVE.

### 6. Timeout and Reconciliation

*   A timeout during migration is treated as `OUTCOME_UNKNOWN`, never assumed as a NACK or failure.
*   Timed out command slots remain reserved (preventing slot reuse) while the coordinator sends `QUERY_STATE` to reconcile.
*   `QUERY_STATE` can query B for entity state (`QUERY_ENTITY_STATE`) or C for identity locator (`QUERY_IDENTITY_OWNER`) to deterministically decide on commit finalization or rollback.

### 7. Idempotency

Command identity is verified via `(origin_cpu, slot, generation)` and additionally validated against the TID and migration epoch. The receiver circular transaction cache optimizes replay ACK responses, but the authoritative entity/identity states remain the ultimate source of truth.

### 8. Rollback

*   **Before OWNER_COMMIT**: A cancels B's reservation, unfreezes the source entity, and returns it to the local ready queues.
*   **After OWNER_COMMIT**: A cannot rollback unilaterally. It must first transactionally commit the identity back to A before unfreezing, ensuring that at no point can two runnable scheduler entities exist for the same TID.

### 9. Inbox-Processing Rules

*   Remote envelopes are fully validated (active CPUs, valid slots, correct targets) before indexing any CPU state.
*   Draining of remote commands is strictly bounded by a budget (e.g., 64) per reschedule, preventing remote traffic from creating unbounded scheduler latency.
*   Runqueue locks are acquired strictly around narrow local mutations, never held during completion publishing or remote command submissions.

## Implementation Notes

*   The source keeps the answer to each phase until the next phase has been sent. A full ring or an empty command pool therefore delays a move and does not fail it.
*   A completion cell cannot lose an answer, so after a timeout the source keeps the slot and waits. It does not send `QUERY_STATE`: the retained cell gives the same answer as soon as the target can give one.
*   If the target has served nothing for 5 seconds (`sched_cpu_is_silent()`), the source gives the move up, but only before OWNER_COMMIT. It raises the epoch and takes the thread back. This is safe because the target runs nothing before ACTIVATE. The command stays, and a late answer makes the target free its reservation (ROLLBACK). The same happens if the home CPU is silent before the commit was sent.
*   After OWNER_COMMIT the thread belongs to the target, whatever its state. The source does not commit it back, as section 8 would allow, because it cannot know whether the thread already runs. It keeps its entity and the command until the answer comes.
*   A thread that may only run on the silent CPU, or is on its way home from a visit, waits for that CPU. See [When a CPU Does Not Answer](../architecture/kernel/cpu-failure-handling.md).
*   The source freezes a thread only when it is ready and not running. A sleeping thread moves after it wakes.
*   A thread terminated between FREEZE and ACTIVATE is ended by the target on arrival.
*   A program's thread may run on any CPU, but only the CPU that created its CSpace may use or change it. A trap from the program therefore, with the exceptions below, first moves the thread home (`sched_begin_kernel_work()`), and the return lets it go where its placement allows (`sched_end_kernel_work()`). Only a thread that an interrupt stopped in the program can be moved away. If it enters the kernel while a move is being reserved, the move is cancelled.
*   This makes such a trap cost two moves when the program computes away from its home. A program that calls the kernel often should compute at home.
*   Four native system calls use nothing that the home owns, and run where the program is (`native_runs_on_any_cpu()`, `sched_begin_kernel_work_here()`): do nothing, yield, sleep and read the clock. The thread stays on that CPU until the call is complete. Everything that is not listed goes home. The Linux and the Windows personality have lists of their own, `linux_runs_on_any_cpu()` and `windows_runs_on_any_cpu()`. A call that the kernel does not have is refused where the program is.
*   Sending and receiving messages, also both in one call, run where the program is. They use copies of its endpoint capabilities, which a revoke ends before it returns, and they go home to receive a capability. See [Working Copies](../architecture/kernel/capabilities/distributed-capability-consistency.md#working-copies).
*   Reading the clock writes to the program's memory. Another CPU may look up the regions of the address space only with its lock, and does not wait for it. It accepts a clear yes. If the lock is taken, the address is refused, or the page is copy-on-write, the thread goes home in the middle of the call and the home decides (`mm_user_range_validate_current()`).
*   The counters of two CPUs may differ. A thread's clock therefore never returns less than it returned before (`last_clock_ns`). Between threads on different CPUs the kernel relies on the hardware to keep the counters together.
*   The launcher chooses the home with `BH_BOOTSTRAP_ON_CPU(cpu)` in the opcode of `LAUNCH` or `CREATE_IMAGE`, and reads the result with `bh_process_image_home_cpu()` or `bh_bootstrap_launch_home_cpu()`. The kernel refuses a CPU outside the launcher's own limit. A launcher that names none gets its own CPU, or the next one where the program's priority may run (`sched_choose_home()`): in a mixed-critical build CPU 0 takes only system work, and a program at home there travels twice for nearly every call. Which CPU to take is policy: init puts `process_manager` on the CPU after its own, also in a mixed-critical build where it travels, because that boot has to prove a home on another CPU. `process_manager` takes the CPUs that a request allows in turn. It asks first which of them run the program's priority (`bharat_bootstrap_cpus_that_run()`), and refuses a request that names only others. The kernel answers in the last field of `QUERY_SYSTEM`, from the same rule that it places threads by. The answer grants nothing.
*   The kernel creates and manages such a program with the launcher's own thread. `sched_visit_cpu()` takes it to the CPU that will own, or owns, the program, and back. It uses user memory and the launcher's CSpace only at home. No second lifecycle protocol is needed, and each object is still changed by its owner only.
*   A thread that is terminated during a visit first completes its kernel work, so no half-made program stays behind.
*   All threads of a program have the same home CPU, so their system calls are served there one after the other. `process_end_threads()` ends them wherever they are, and the process is released after the last one. See [Several Threads in One Program](../architecture/kernel/tasks-threads/program-threads.md).
*   A priority may change while a thread is asleep or on its way to another CPU. `sched_enqueue()` and `sched_switch_to()` therefore set the entity's priority to the thread's before queueing it. Dequeueing finds the queue by the entity's priority, and an empty queue with its ready bit set stops the CPU from picking anything.
*   `BH_PROCESS_OP_PLACE` restricts a program to a set of CPUs and sets its priority. A program may place its calling thread, but only within the CPUs and the priority its launcher gave it, and its children inherit the CPU limit.

## Consequences

### Positive

*   **Absolute Single-Ownership**: Mutual exclusion of ready list/tree nodes is physically guaranteed by local entity confinement.
*   **Predictable Concurrency**: Eliminated cross-core mutable pointer chases and locks.
*   **High SMP Reliability**: Staging and CAS-like commits eliminate double-runnable races and stale-owner wakeups.

### Negative

*   **Staging Overhead**: Copying context by value during STAGE introduces minor latency but yields complete memory isolation.

## Verification

The new architecture is fully verified by:
*   `host_test_sched_migration`: Moves, refusals, slow targets, termination during a move and load balancing, using the kernel sources.
*   `SMP_MOVE_MASK` in every four-CPU target: Threads move through four CPUs at the same time.
*   `SMP_USER_MASK` in every four-CPU target: Each CPU was interrupted while it ran a program. `USER_INIT: ALL_CPUS_OK` or `RT_PROGRAMS: ON_ALL_CPUS` shows that the program kept its registers and memory, and in the second case that it was ended away from home.
*   `USER_INIT: PROGRAM_ON_ANOTHER_CPU`, `PROCESS_MANAGER: PROGRAM_ON_ANOTHER_CPU` and `RT_PROGRAMS: AT_HOME_ON_ALL_CPUS`: Programs were created on other CPUs, and made their system calls and IPC there. The first covers MMU-Lite, the second MMU, the third MPU and the static MMU-Lite runtime.
*   `*_smp_fault_headless`: One of four CPUs stops while threads move to and from it. The others take back what had not been committed.
*   `test_sched_remote_lost_ack`: Verification of reserve/freeze/stage/commit/activate stages and deterministic lost ACK reconciliation.
*   `test_sched_remote_ownership`: Verifies absolute owner-local scheduling confinement.
*   `test_sched_remote_cmd` & `test_sched_remote_completion`: Verifies reliable, slot-designated completion cell delivery.
*   `check_scheduler_ownership.py`: Static linter verifying zero remote runqueue field writes.
*   `x86_64_desktop_headless` target build & QEMU self-tests.
