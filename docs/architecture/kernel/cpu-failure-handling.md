---
title: "When a CPU Does Not Answer"
status: Active
owner: Kernel Working Group
last_updated: 2026-12-25
tags:
  - docs
  - kernel
  - smp
see_also:
  - docs/adr/ADR-016-owner-local-scheduler-entities.md
  - docs/architecture/kernel/capabilities/distributed-capability-consistency.md
  - docs/architecture/memory/tlb-shootdown-contract.md
---
# When a CPU Does Not Answer

Work package `BH-DK-P0-001`. This document says what the kernel does when a CPU is slow, or stops, while others depend on it, and lists every wait of one CPU for another.

## 1. Rules

1. A timeout says nothing about the operation. It may still happen later.
2. A thread belongs to exactly one CPU at every moment.
3. Memory, slots and identifiers are not reused while another CPU could still use them.
4. A stopped CPU does not make the others wait without a limit.
5. A silent CPU is not a dead CPU. Nothing that it owns or may use is taken from it.
6. No failure leads to a path with fewer checks.

There is no recovery from a CPU that has died. The kernel cannot prove from outside that a CPU has stopped, so what it owns stays reserved. Fencing a CPU (power control or reset by hardware) would be needed for that and does not exist.

## 2. Silence

Each CPU counts how often it serves its queues. Every other CPU looks at that count on its own tick. If it has not changed for 5 seconds, `sched_cpu_is_silent()` is true on the CPU that looks (`core/kernel/src/sched/sched_cpu_watch.c`). No clocks are compared, and no message is needed. The console shows `SCHED: CPU n does not answer` and `answers again`.

Silence has one effect: nothing new starts to depend on that CPU. When it answers again, everything continues without further action.

| Operation | While the CPU is silent |
| :--- | :--- |
| Moving or queueing a thread there, visiting it | Refused with `K_ERR_DEV_OFFLINE` |
| Load balancing | Skips the CPU |
| Sharing, fetching or revoking a capability | Fails at once with `K_ERR_TIMEOUT` |
| System call of a program whose home it is | Returns `BH_ERR_TRY_AGAIN`; nothing was done. Doing nothing, yielding, sleeping and reading the clock still work. |
| Fault of such a program | Ends the thread, because only its home could handle the fault |

## 3. Outcomes

| Operation | Not confirmed in time | What is kept | Who continues |
| :--- | :--- | :--- | :--- |
| Thread move, before `COMMIT` | The source takes the thread back once the target is silent. A late answer makes the target free its reservation. | nothing | source |
| Thread move, after `COMMIT` | The thread belongs to the target. | the source's entity and command | source, when the answer comes |
| Way home at the end of a visit | The thread sleeps. It can do nothing without its home. | the thread | the thread |
| Share of a capability | Reported as failed. | a note at the sender (8 for each CPU; without a free one, sharing fails with `K_ERR_NO_RESOURCES`) | the monitor thread repeats `DISCARD` every second until it is confirmed |
| Receiving a capability | Reported as failed. A late answer installs nothing. | nothing | receiver |
| Revoke | Reported as failed. Every CPU that answers has stopped using its copies. | the root, quarantined | the caller revokes again |
| End of a process | `process_destroy()` succeeds, and the process can never run again. | slot, CSpace and memory, until every CPU has confirmed | the monitor thread, every second |
| TLB flush on x86_64 | `K_ERR_TIMEOUT` after 2 seconds. Later flushes fail without waiting until that CPU has flushed everything. | the memory behind the mapping | the caller repeats the flush |
| Change of a kernel mapping that cannot be undone | Panic | | |
| Removing an interrupt handler | `K_ERR_TIMEOUT` after 1 second | the handler and its context | the caller |
| Waiting for a lock | Panic after 30 seconds, because what the lock protects may be half changed | | |

A panic is the controlled stop for the cases in which continuing could corrupt memory. Whether the system then restarts is for the platform to decide.

## 4. Every Wait for Another CPU

| Wait | Where | Limit |
| :--- | :--- | :--- |
| Answer to a scheduler command | `sched_migrate.c`, `sched_core.c` | None is needed: no CPU spins. The command is looked at again every 10 ms. |
| Load snapshot | `sched_read_load_snapshot()` | 64 tries, then `K_ERR_AGAIN` |
| Start of a CPU that a program visits | `sched_visit_cpu()` | 1000 ticks |
| Capability request | `cap_remote_call()` | 50 ms; a fetch is tried 4 times |
| Operation that has pinned a capability | `cap_revoke.c` | 5 ms |
| TLB flush, x86_64 | `core/arch/x86/x86_64/tlb_request.c` | 2 s, once for each stop. The waiting CPU has interrupts off and does nothing else, which a real-time system has to allow for. |
| TLB flush, ARM | `dsb` instruction | Hardware. The other CPU does not take part in software. |
| TLB flush, RISC-V | SBI remote fence | In the firmware. It reaches a CPU whose kernel has interrupts off, but not one whose firmware hangs. |
| TLB flush by message | `tlb_shootdown.c` | 3 times 10 ms. Not used by any target. |
| Interrupt handler that is still running | `bh_irq_unregister()`; `bh_irq_synchronize()` | 1 s; set by the caller |
| Spinlock, console lock | `spinlock.h`, `console_core.c`, watched by `lock_watch.c` | 30 s, then panic |
| CPU start during boot | `smp_boot.c` | `ap_boot_timeout_ms` |
| Secondary CPU that waits for its release | `smp_boot.c` | None, on purpose: the boot CPU has to release it |

Removed: the IOMMU code sent invalidations to all CPUs over a channel that nobody read, and waited for ever if one was bound. One IOMMU command already covers the system.

Known limits:

- A CPU that stops halfway through writing a message blocks that queue. Senders then see a full queue and fail; they do not wait.
- `mcs_lock` has no limit and no users. Do not start using it.
- A message on the fabric is dropped if it is older than 1000 ticks when it is received. Protocols must repeat what has to arrive.
- A capability that a program sends in a message is lost if the receiver cannot fetch it.

## 5. Evidence

| Situation | Host test | QEMU, `*_smp_fault_headless` |
| :--- | :--- | :--- |
| Slow CPU, late answer | `host_test_capability_ownership`, `host_test_sched_migration` | first, short stop |
| CPU stops before `COMMIT` | `host_test_sched_migration`, at each step | yes |
| CPU stops after `COMMIT` | `host_test_sched_migration` | threads move all the time while the CPU stops, but nothing checks at which step it hit them |
| Home CPU stops | `host_test_sched_migration` | no |
| No free command, full queue | `host_test_sched_migration`, `test_mk_mpsc_ring` | no |
| Repeated request | `host_test_sched_migration`, `host_test_capability_ownership` | yes |
| Too many unconfirmed shares | `host_test_capability_ownership` | no |
| Revoke with a silent CPU | `host_test_capability_ownership` | yes |
| Process ends while a capability is on its way to it, and its slot is reused | no | yes, with kernel process objects |
| Process ends after sharing with the silent CPU | `host_test_sched_migration`, at each step of the clean-up | yes |
| TLB flush not confirmed | `host_test_x86_tlb_request`, `host_test_tlb_shootdown` | x86_64 |

In the QEMU targets the last CPU stops twice with interrupts disabled: for a moment, and for more than 5 seconds. `BHARAT_SMP_FAULT_TEST` builds this into the image (`core/kernel/src/sched/sched_fault_check.c`); no other image contains it. `SMP_STOP: OTHERS_CONTINUE` means that the other CPUs went on and that no operation was reported as complete. `SMP_STOP: RECOVERED` means that all of it was completed or taken back afterwards. A failure prints its line in the source.

The targets cover x86_64 and RISC-V 64 with an MMU, ARM64 with MMU-Lite and RISC-V 32 with an MPU. Nothing was run on real hardware, and no CPU was stopped by a hardware fault.
