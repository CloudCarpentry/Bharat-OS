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

`core/lib/include/thread_user.h` has these functions:

- `bh_thread_run()` starts a function on a stack that the program supplies, and chooses the CPUs and the priority.
- `bh_thread_exit()` ends the calling thread. Returning from the function does the same.
- `bh_thread_join()` waits until a thread is gone, and `bh_thread_has_ended()` only asks. Only then may its stack be used again.
- `bh_thread_wait()` sleeps while a word in memory has a certain value, until another thread calls `bh_thread_wake()` or a time has passed.
- `bh_thread_lock()` and `bh_thread_unlock()` are a lock made from these two. The kernel is needed only if a thread has to wait.
- `bh_thread_set_data()` gives the calling thread a pointer of its own, and `bh_thread_data()` reads it without the kernel.

They use the operations from `BH_PROCESS_OP_START_THREAD` to `BH_PROCESS_OP_SET_THREAD_POINTER` on the program's own process capability, which must have `RESOURCE_ALLOC`. A program can start threads only in itself, and only on the CPUs and with the priority that its launcher allows.

## Where the work is done

All threads of a program have the same home CPU, the one that owns its address space and CSpace. They compute on any CPU. What they ask of the kernel is done at home, apart from the calls listed in ADR-016, among them sending and receiving messages.

- **Threads that compute gain from more CPUs.** Threads that mostly make system calls do not, because they take turns at home.
- **Between two points where a call can wait, no other thread of the program acts in the kernel.** The kernel is not preempted. At each of those points any of them may close a capability, unmap memory or end the program.
- **New memory reaches every CPU.** After a mapping, the CPUs that run the program drop what they remembered about the address. On an MPU build they load the new regions.
- **Removed memory** is not used again before every such CPU has confirmed, as in the [invalidation contract](../../memory/tlb-shootdown-contract.md).

## Waiting and waking

Both sides do their part on the home CPU, which serves one request at a time. So there is no lock and no list: each thread notes what it waits for (`thread_wait_begin()`), and `thread_wake()` looks through the threads of the program and takes the one that has waited longest.

No wake-up is lost. The thread that wakes changes the word first. The one that waits makes its note first and then reads the word, so it either sees the new value or is found.

A wait ends with the thread, because the note is part of the thread. Linux `futex` uses the same functions. Its former own list kept a pointer to the stack of a thread that was ended while it waited.

Waiting works between the threads of one program. Programs that share memory cannot wake each other this way, and use IPC.

## Data of its own

The pointer of a thread is in the register that compilers expect for thread-local storage.

| CPU | Register | Set by |
| --- | --- | --- |
| x86_64 | FS base | The kernel, which refuses an address that the CPU would fault on |
| ARM64 | `TPIDR_EL0` | The kernel, or the program itself |
| ARM32 | `TPIDRURO` | The kernel |
| RISC-V | `tp` | The program |

The kernel saves and loads it at each switch, so no other program sees it.

## How a program ends

A program ends, with all its threads, when:

- its first thread ends,
- any of its threads faults, or
- somebody with the right to do so terminates it.

A thread on another CPU is stopped there. A thread that waits for a message, a word or another thread stops waiting. One that is moving ends where it arrives. The memory and the capabilities are released after the last thread is gone. If a CPU does not answer they stay in use, because a thread may still run there.

`BH_PROCESS_OP_PLACE` from the launcher places all threads. From the program itself it places only the thread that calls.

## Limits

A program has a [limit for threads](../../memory/memory-limits.md#endpoints-programs-and-threads) and pays for each kernel stack. The program supplies the user stacks, so it has already paid for them.

## Rules for kernel code

- Do not assume that a process has one thread. Go through them with `process_next_thread()`, and end them with `process_end_threads()`.
- After anything that can wait (`sched_sleep()`, `sched_visit_cpu()`, waiting for a message), look up again what you hold: another thread may have changed it.
- Set `process.launching` while a program is being created. Nobody may manage it before that is done.

## Not done

- Variables marked `_Thread_local` in native programs. The register is there, but nothing sets up their memory yet.
- Waiting for a word in memory that two programs share.
- Locks that lend the holder the priority of the thread that waits.
- Ending one other thread. A thread ends itself, or the whole program ends.
- `bh_thread_create()` of the SDK and `BH_SYS_THREAD_CREATE`. Both still answer that they are unsupported, because their request has no stack.
- `fork` for Linux programs, and Linux programs on RISC-V 32. See [Running Linux Programs](../../personalities/linux/running-linux-programs.md#threads).
- The four-CPU targets run threads on all CPUs, but how much faster a program becomes has not been measured.

## Evidence

`core/lib/include/thread_check.h` holds both sides of the boot check. `init` (`USER_INIT: THREADS_OK`) and `rt-supervisor` (`RT_PROGRAMS: THREADS`) start a program on each CPU in turn. Its threads use the kernel together, wait for messages, count under a lock, keep data of their own, write to memory that is mapped while they run, and start others until the program is refused. It then ends in different ways while they wait and compute, and must leave nothing behind.

Threads of Linux programs are checked with the GNU C library in `x86_64_desktop_headless_linux`, `arm64_desktop_headless_linux`, `arm32_edge_headless_linux` and `riscv64_desktop_headless_linux`, and in `host_test_linux_threads`.

Host tests: `host_test_sched_migration` (ending all threads wherever they are, the limit, waiting and waking, the pointers), `host_test_prot_domain_truth` (a new region reaches another CPU).
