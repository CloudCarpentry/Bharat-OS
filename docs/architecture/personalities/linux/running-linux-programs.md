---
title: Running Linux Programs
status: Partial
owner: Architecture Team
last_updated: 2026-12-26
tags:
  - docs
  - architecture
  - personalities
see_also:
  - ../linux-syscall-compat-matrix.md
  - ../linux-personality-contract.md
  - ../../kernel/tasks-threads/program-threads.md
---
# Running Linux Programs

An unmodified, statically linked Linux program starts, computes in several threads, prints and ends on x86_64. The same file runs on Linux. This page says what works and what does not.

This has run in QEMU only. No real hardware has been used, and no speed has been measured.

## What was tested

`core/services/core/linux_hello/main.c` is an ordinary C program. The build machine's own `gcc` links it with the GNU C library, without any header or flag of Bharat-OS. It sorts numbers on the heap, uses 4 MiB of memory and 1 MiB of stack, keeps values in AVX registers while another program runs, prints a floating-point number and starts threads with `pthread_create()` (`threads.c`).

`init` runs two of them at once on each CPU in turn, in the target `x86_64_desktop_headless_linux`. The boot contract of that target requires the output of all eight. The same source linked with musl has passed too. CI runs the version with the GNU C library.

## Starting one

The launcher adds `BH_BOOTSTRAP_LINUX_PROGRAM` to the opcode `BH_BOOTSTRAP_OP_CREATE_IMAGE`. It then starts and reaps the program like any other. The name in the request becomes `argv[0]`.

- The mark belongs to the program for good. All its system calls are then Linux system calls, so it cannot use a native one, and its capabilities are out of its reach.
- The kernel must be built with `BHARAT_ENABLE_COMPAT_LINUX`. Without it the request fails, and nothing runs the image as a native program instead.
- The launcher does not learn the exit status yet.

## Which programs

| Program | Result |
|---|---|
| Static and position-independent (`gcc -static-pie`), up to 1 MiB | Runs |
| Static at a fixed address below 1 GiB (`gcc -static`) | Refused: the kernel uses these addresses on x86_64 |
| Dynamically linked | Refused: it needs a loader and files |
| Several threads | Run, see [Threads](#threads) |
| `fork`, `execve` | The call fails with `ENOSYS` |
| Reads or writes files | Only `/dev/null`, `/dev/zero`, the console and parts of `/proc` exist |
| Uses signals | A handler can be set, but no signal is delivered |

Linux programs have been tried on x86_64 only.

## Threads

`pthread_create()`, `pthread_join()`, `pthread_exit()`, mutexes, condition variables, barriers, detached threads and `_Thread_local` variables work with the GNU C library. They use these system calls:

| Call | What it does here |
|---|---|
| `clone` | Starts a thread that shares everything with the others, which is what C libraries ask for. Any other request fails with `ENOSYS`. If no more threads fit it fails with `EAGAIN` |
| `clone3`, `rseq`, `set_robust_list` | Fail with `ENOSYS`. The C library then does without them |
| `futex` | Wait, wake, both with a bit set, and requeue |
| `exit` | Ends the calling thread, and wakes the one that joins it. If the first thread calls it, the program goes on until all others have ended |
| `exit_group` | Ends the whole program. `exit()` and the return from `main()` use it |
| `sched_yield`, `nanosleep`, `clock_nanosleep` | As on Linux. The length of a sleep is rounded up to the next tick |
| `sched_getaffinity` | Shows the CPUs that are on, for the calling thread and the program only |

A Linux thread is a [native thread](../../kernel/tasks-threads/program-threads.md) that begins in the middle of a system call: `arch_user_entry_copy()` gives it the registers of its parent. The scheduler places it on any CPU.

Not done:

- Signals between threads. `pthread_kill()` and `pthread_cancel()` do not work.
- Timeouts at a time of day. The kernel does not know the date, so `futex` refuses `CLOCK_REALTIME` with a timeout, which `pthread_mutex_timedlock()` and `sem_timedwait()` use. `pthread_cond_timedwait()` works on `CLOCK_MONOTONIC`.
- Locks that survive the end of their owner, locks that lend a priority, and locks in memory that two programs share.
- System calls of one program take turns on its home CPU. Computing is parallel, but a program whose threads mostly make system calls gains little. This has not been compared with Linux.
- Rounding modes and other settings of the floating-point unit are those of a new program, not those of the parent thread.

## AVX

The C library decides which CPU a program needs. Ubuntu's `amd64v3` packages, which the CI machines use, need a CPU with AVX2 (x86-64-v3). On an older CPU such a program stops with an invalid instruction, as it does on Linux. The target therefore uses QEMU's `max` CPU.

- Each CPU that has AVX turns it on when it starts. A thread switch then saves these registers with `XSAVE`, and with `FXSAVE` on a CPU without AVX.
- What is turned on and what is saved must be the same. `ext_state.c` therefore reads it from the CPU.
- AVX-512 stays off, because the save area of a thread has no room for it.
- `arch_cpu_has_system_all()` still answers no for every feature of one architecture, AVX included, because `ARCH_CPU_FEAT_TARGET__COUNT` has the wrong value. Correcting it also switches on PCID in the TLB code, which has never run, so that needs its own change and tests.

## What the program finds at its start

- `argc`, `argv`, an empty environment and the auxiliary vector, as Linux writes them (`linux_start.c`).
- All registers are zero except the stack pointer and RDI, which holds the address of a page that a Linux program does not know about.
- A stack of 8 MiB, which takes memory as it is used, and the end of the heap right after the image.

System calls keep every register but RAX, RCX and R11, which programs count on.

## Random numbers

`getrandom()` and `/dev/urandom` use the random number instruction of the CPU. If the CPU has none, they fail. They never return numbers that can be guessed, because programs make keys from them. The processor that QEMU emulates by default has none.

The C library makes its stack guard from 16 bytes that the kernel must supply. On a CPU without that instruction they only differ from one start to the next, so an attacker may guess them.

## Rules for kernel code

- What Linux programs expect belongs in `core/personalities/compat/linux/`. The kernel calls it through `personality_ops_t`: `prepare_start` before the first thread runs, `normalize_syscall_return` for every result, and `process_ended` when the program is released.
- A call that does nothing must fail. A program builds on a success.
- What a thread has for itself, such as its signal mask, is in `personality_data` of the thread.
- An architecture needs `arch_user_entry_copy()` for `clone`. Until it has one, `clone` fails with `ENOSYS`.
- State of a program is reached from its home CPU only, so it needs no lock. The tables of pipes, eventfds, timerfds and epoll instances are still shared by all programs without one. Fix that before programs on different CPUs use them at the same time.
