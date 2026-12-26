---
title: Several Threads in One Program
status: Implemented
owner: Kernel Working Group
last_updated: 2026-12-26
tags:
  - docs
  - architecture
  - kernel
see_also:
  - thread-model.md
  - ../../memory/memory-limits.md
  - ../../../adr/ADR-016-owner-local-scheduler-entities.md
---
# Several Threads in One Program

A program can start more threads. They share its memory and its capabilities, and can compute on several CPUs at the same time. It works the same with an MMU, MMU-Lite and an MPU.

This has run in QEMU only. No real hardware has been used.

## Using threads

`core/lib/include/thread_user.h` has three functions:

- `bh_thread_run()` starts a function on a stack that the program supplies, and chooses the CPUs and the priority.
- `bh_thread_exit()` ends the calling thread. Returning from the function does the same.
- `bh_thread_has_ended()` tells whether a thread is gone. Only then may its stack be used again.

They use `BH_PROCESS_OP_START_THREAD` and `BH_PROCESS_OP_HAS_THREAD` on the program's own process capability, which must have `RESOURCE_ALLOC`. A program can start threads only in itself, and only on the CPUs and with the priority that its launcher allows.

## Where the work is done

All threads of a program have the same home CPU, the one that owns its address space and CSpace. They compute on any CPU. What they ask of the kernel is done at home, apart from the four calls listed in ADR-016.

- **Threads that compute gain from more CPUs.** Threads that mostly make system calls do not, because they take turns at home.
- **Between two points where a call can wait, no other thread of the program acts in the kernel.** The kernel is not preempted. At each of those points any of them may close a capability, unmap memory or end the program.
- **New memory reaches every CPU.** After a mapping, the CPUs that run the program drop what they remembered about the address. On an MPU build they load the new regions.
- **Removed memory** is not used again before every such CPU has confirmed, as in the [invalidation contract](../../memory/tlb-shootdown-contract.md).

## How a program ends

A program ends, with all its threads, when:

- its first thread ends,
- any of its threads faults, or
- somebody with the right to do so terminates it.

A thread on another CPU is stopped there. A thread that waits for a message stops waiting. One that is moving ends where it arrives. The memory and the capabilities are released after the last thread is gone. If a CPU does not answer they stay in use, because a thread may still run there.

`BH_PROCESS_OP_PLACE` from the launcher places all threads. From the program itself it places only the thread that calls.

## Limits

A program has a [limit for threads](../../memory/memory-limits.md#endpoints-programs-and-threads) and pays for each kernel stack. The program supplies the user stacks, so it has already paid for them.

## Rules for kernel code

- Do not assume that a process has one thread. Go through them with `process_next_thread()`, and end them with `process_end_threads()`.
- After anything that can wait (`sched_sleep()`, `sched_visit_cpu()`, waiting for a message), look up again what you hold: another thread may have changed it.
- Set `process.launching` while a program is being created. Nobody may manage it before that is done.

## Not done

- Waiting in the kernel for a thread to end, or for a word in memory to change (futex). A program sleeps and asks again.
- Thread-local storage.
- Ending one other thread. A thread ends itself, or the whole program ends.
- `bh_thread_create()` of the SDK and `BH_SYS_THREAD_CREATE`. Both still answer that they are unsupported, because their request has no stack.
- `clone`, `fork` and `futex` for Linux programs.
- The four-CPU targets run threads on all CPUs, but how much faster a program becomes has not been measured.

## Evidence

`core/lib/include/thread_check.h` holds both sides of the boot check. `init` (`USER_INIT: THREADS_OK`) and `rt-supervisor` (`RT_PROGRAMS: THREADS`) start a program on each CPU in turn. Its threads use the kernel together, wait for messages, write to memory that is mapped while they run, and start others until the program is refused. It then ends in different ways while they wait and compute, and must leave nothing behind.

Host tests: `host_test_sched_migration` (ending all threads wherever they are, and the limit), `host_test_prot_domain_truth` (a new region reaches another CPU).
