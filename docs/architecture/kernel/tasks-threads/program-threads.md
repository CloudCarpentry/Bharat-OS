---
title: Several Threads in One Program
status: Implemented
owner: Kernel Working Group
last_updated: 2026-12-27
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

Applications use `bharat/thread.h` of the [SDK](../../../../interface/sdk/README.md#threads): create, join, exit, a mutex and a condition. The kernel chooses the CPUs. `interface/sdk/lib/process/thread_native.c` maps this to what is below. It gives each thread a stack of 64 KiB with a page below it that is never there. With only an MPU a stack has 8 KiB, and up to eight of them share one block of memory and one protection region, so that nothing notices if a stack grows into the next.

System programs use `core/lib/include/thread_user.h`, which has these functions:

- `bh_thread_run()` starts a function on a stack that the program supplies, and chooses the CPUs and the priority.
- `bh_thread_exit()` ends the calling thread. Returning from the function does the same.
- `bh_process_exit()` ends the program with all its threads. Returning from `main()` does the same.
- `bh_thread_join()` waits until a thread is gone, and `bh_thread_has_ended()` only asks. Only then may its stack be used again.
- `bh_thread_wait()` sleeps while a word in memory has a certain value, until another thread calls `bh_thread_wake()` or a time has passed.
- `bh_thread_lock()` and `bh_thread_unlock()` are a lock made from these two. The kernel is needed only if a thread has to wait.
- A variable marked `_Thread_local` exists once for each thread, see [Data of its own](#data-of-its-own).

They use the operations from `BH_PROCESS_OP_START_THREAD` to `BH_PROCESS_OP_SET_THREAD_POINTER` on the program's own process capability, which must have `RESOURCE_ALLOC`. A program can start threads only in itself, and only on the CPUs and with the priority that its launcher allows.

## Where the work is done

All threads of a program have the same home CPU, the one that owns its address space and CSpace. They compute on any CPU. The kernel starts each one where the fewest threads are, unless the program chooses the CPUs, and moves threads that wait to CPUs with less to do ([Runqueue Design](../scheduler/runqueue.md#1-what-the-kernel-does-itself)). What they ask of the kernel is done at home, apart from the calls listed in ADR-016, among them sending and receiving messages.

- **Threads that compute gain from more CPUs**, also if they wait for each other. Threads that mostly make other system calls do not, because they take turns at home.
- **Between two points where a call can wait, no other thread of the program acts in the kernel at home.** The kernel is not preempted. At each of those points any of them may close a capability, unmap memory or end the program.
- **New memory reaches every CPU.** After a mapping, the CPUs that run the program drop what they remembered about the address. On an MPU build they load the new regions.
- **Removed memory** is not used again before every such CPU has confirmed, as in the [invalidation contract](../../memory/tlb-shootdown-contract.md).

## Waiting and waking

A thread waits and wakes on the CPU it is on (`core/kernel/src/sched/sched_wait.c`). The threads that wait are in 64 lists, chosen by the program and the address, each with a lock of its own. So a wake-up looks only at threads that wait for this word, and at few others. How many threads the program or the system has does not matter.

- **The lock protects a list and nothing else.** It is held for a few steps, as that of an endpoint, and never while something waits or while the kernel reads the program's memory.
- **No wake-up is lost.** The thread that wakes changes the word first. The one that waits joins the list first and then reads the word. Both take the same lock in between, so it either sees the new value or is found.
- **The CPU that has the thread wakes it.** Another CPU sends it a request. Each wait has a number, and the request names it. A request that comes late, when the thread has woken by itself and may wait for something else, does nothing.
- **Who was woken says so.** If a thread is chosen while it still reads the word, or as its time runs out, its wait succeeds, because the other side counts on it.
- **One request wakes no more threads than waited when it began.** Threads that come back at once cannot keep a CPU busy.
- **The capability is checked for every call**, against a [working copy](../capabilities/distributed-capability-consistency.md#working-copies) if the CPU is not the home of the program.

A thread that ends while it waits is taken off its list before its place is used again. Linux `futex` and the waits of the Windows layer use the same functions. Waiting for the end of a thread is still done at home, because the home CPU ends it.

This works between the threads of one program. Programs that share memory name the word by their capability to it, see [Waiting for each other](../../memory/shared-memory.md#waiting-for-each-other). They use the same lists.

## Data of its own

Each thread has its own variables marked `_Thread_local`, which start with their initial values. They need no library and no call, and an access costs one or two instructions.

- **They are at the top of the stack of the thread.** So they need no memory of their own, no limit applies to them besides the size of the stack, and nothing has to be freed. `bh_thread_run()` refuses a stack that is too small for them.
- **The thread that starts another one fills them**, before the new thread runs. `crt0` does it for the first thread, before `main()`.
- **The initial values come from the program's image**, from its `PT_TLS` program header (`core/lib/include/thread_storage.h`). A program without such variables pays nothing but the look at its headers.
- A program without `crt0` calls `bh_thread_storage_run()` in its own `_start` before it uses such a variable (`core/services/core/rt_task/rt_task.c`).

The pointer to them is in the register that compilers expect.

| CPU | Register | Set by |
| --- | --- | --- |
| x86_64 | FS base | The kernel, on the CPU where the thread is. It refuses an address that the CPU would fault on |
| ARM64 | `TPIDR_EL0` | The kernel, or the program itself |
| ARM32 | `TPIDRURO` | The kernel |
| RISC-V | `tp` | The program |

The kernel saves and loads it at each switch, so no other program sees it.

## How a program ends

A program ends, with all its threads, when:

- any of its threads calls `bh_process_exit()`, or `main()` returns,
- its last thread ends,
- any of its threads faults, or
- somebody with the right to do so terminates it.

The first thread is a thread like the others. If it calls `bh_thread_exit()`, the others go on, and so do the program's capabilities and memory. Its place in the thread table and its kernel stack are free again. Until December 2026 a program ended with its first thread.

The launcher finds out how a program ended with `BH_PROCESS_OP_QUERY_EXIT` on its process capability. It has to ask before it reaps the program:

| Reason | Status |
| --- | --- |
| `BH_PROCESS_RUNS` | None yet. It stays like this until the last thread is gone |
| `BH_PROCESS_EXITED` | What the program gave to `bh_process_exit()` or returned from `main()`. If it ended with its last thread, what its first thread gave to `bh_thread_exit()` |
| `BH_PROCESS_FAULTED` | The kind of the fault |
| `BH_PROCESS_TERMINATED` | 0 |

The first reason counts. The process manager passes both numbers on as `exit_reason` and `exit_code`.

To end itself a program needs only its own process capability, and no right in it. Nobody can end another program with `BH_PROCESS_OP_EXIT`.

An ended thread gives back its place and its kernel stack once its CPU has left that stack. The CPU interrupts itself for this, and the home CPU gets a command if the thread ran elsewhere. Nobody waits for a timer tick, so `bh_thread_join()` returns soon.

A thread on another CPU is stopped there. A thread that waits for a message, a word or another thread stops waiting. One that is moving ends where it arrives. The memory and the capabilities are released after the last thread is gone. If a CPU does not answer they stay in use, because a thread may still run there.

`BH_PROCESS_OP_PLACE` from the launcher places all threads. From the program itself it places only the thread that calls.

## Limits

A program has a [limit for threads](../../memory/memory-limits.md#endpoints-programs-and-threads) and pays for each kernel stack. The program supplies the user stacks, so it has already paid for them.

## Rules for kernel code

- Do not assume that a process has one thread. Go through them with `process_next_thread()`, and end them with `process_end_threads()`.
- `process.main_thread` is NULL once the first thread is gone. Compare with `first_thread_id` to find out whether a thread is the first one, and look at `threads` to find out whether any is left.
- After anything that can wait (`sched_sleep()`, `sched_visit_cpu()`, waiting for a message), look up again what you hold: another thread may have changed it.
- Set `process.launching` while a program is being created. Nobody may manage it before that is done.

## Not done

- `errno` for each thread in the C library of native programs.
- Locks that lend the holder the priority of the thread that waits.
- Ending one other thread. A thread ends itself, or the whole program ends.
- `BH_SYS_THREAD_CREATE`. It still answers that it is unsupported, because its request has no stack.
- Threads from `bharat/thread.h` that outlive `main()`. The program ends when `main()` returns.
- `fork` for Linux programs, and Linux programs on RISC-V 32. See [Running Linux Programs](../../personalities/linux/running-linux-programs.md#threads).

## Evidence

`core/lib/include/thread_check.h` holds both sides of the boot check. `init` (`USER_INIT: THREADS_OK`) and `rt-supervisor` (`RT_PROGRAMS: THREADS`) start a program on each CPU in turn. Its threads use the kernel together, wait for messages, count under a lock, keep data of their own, write to memory that is mapped while they run, and start others until the program is refused. It then ends in five ways while they wait and compute: its first thread leaves and the others go on, a thread faults, a thread ends the program, `main()` returns, or its launcher ends it. The launcher compares the reason and the status, and the program must leave nothing behind.

`interface/sdk/examples/threads/main.c` gets no headers but the public ones of the SDK. The program of the check for the C library runs it on each CPU (`USER_INIT: LIBC_OK` and `RT_PROGRAMS: LIBC`), on 32 and 64 bits, with an MMU, MMU-Lite and an MPU. The same file and `interface/sdk/tests/thread_test.c` run on Linux in the tests of the SDK.

Threads of Linux programs are checked with the GNU C library in `x86_64_desktop_headless_linux`, `arm64_desktop_headless_linux`, `arm32_edge_headless_linux` and `riscv64_desktop_headless_linux`, and in `host_test_linux_threads`.

Host tests: `host_test_sched_migration` (ending all threads wherever they are, a program that outlives its first thread, a CPU that does not answer, an end without a tick, the limit, waiting and waking, the pointers), `host_test_prot_domain_truth` (a new region reaches another CPU).
