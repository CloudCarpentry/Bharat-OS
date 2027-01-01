---
title: Running Linux Programs
status: Partial
owner: Architecture Team
last_updated: 2026-12-28
tags:
  - docs
  - architecture
  - personalities
see_also:
  - ../linux-syscall-compat-matrix.md
  - ../linux-personality-contract.md
  - ../../kernel/tasks-threads/program-threads.md
  - ../../../adr/ADR-051-copies-of-programs.md
  - ../../../adr/ADR-052-executable-images.md
  - ../../../adr/ADR-053-notices-and-signals.md
---
# Running Linux Programs

An unmodified, statically linked Linux program starts, prints and ends on x86_64, ARM64, ARM32 and RISC-V 64. It can also have several threads. The same file runs on Linux. This page says what works and what does not.

This has run in QEMU only. No real hardware has been used, and no speed has been measured.

## What was tested

`core/services/core/linux_hello/main.c` is an ordinary C program. The Linux `gcc` for that CPU links it with the GNU C library, without any header or flag of Bharat-OS. It sorts numbers on the heap, uses 4 MiB of memory and 1 MiB of stack, keeps values in AVX, SIMD or floating point registers while another program runs, sleeps with `poll()` and `nanosleep()`, prints a floating-point number and returns from `main()`. It also starts threads with `pthread_create()` (`threads.c`), and lets them wait for pipes, events and timers with `read()`, `poll()` and `epoll_wait()` (`files.c`). It starts other programs with `fork()` and waits for them (`programs.c`), and chooses how it is copied (`copies.c`), and replaces itself with `execve()` (`exec.c`), also as three programs that pipes join. It handles signals and ends other programs with them (`signals.c`).

`init` runs two of them at once on each CPU in turn, in the targets `x86_64_desktop_headless_linux`, `arm64_desktop_headless_linux`, `arm32_edge_headless_linux` and `riscv64_desktop_headless_linux`. The boot contract of each requires the output of all eight. The x86_64 program linked with musl has passed too, outside CI.

The ARM and RISC-V compilers come from `tools/environment/setup.sh --profile linux` (Ubuntu: `gcc-aarch64-linux-gnu`, `gcc-arm-linux-gnueabihf`, `gcc-riscv64-linux-gnu`).

## Starting one

The launcher makes an executable image with `BH_BOOTSTRAP_OP_CREATE_EXECUTABLE` and the kind `BH_EXECUTABLE_LINUX`, and a program from it with `BH_BOOTSTRAP_OP_START_EXECUTABLE`. It then starts and reaps the program like any other. The name in the request becomes `argv[0]`. The older way still works: `BH_BOOTSTRAP_LINUX_PROGRAM` added to the opcode `BH_BOOTSTRAP_OP_CREATE_IMAGE`.

Before it starts the program, the launcher can offer it images with `BH_PROCESS_OP_OFFER_EXECUTABLE`, each under an absolute path. These are the programs that `execve()` finds, and no others. See [ADR-052](../../../adr/ADR-052-executable-images.md) and `init_vm_check.c`, which does all of this. It can also decide how `fork()` copies the program, see [Choosing how a program is copied](#choosing-how-a-program-is-copied).

- The mark belongs to the program for good. All its system calls are then Linux system calls, so it cannot use a native one, and its capabilities are out of its reach.
- The kernel must be built with `BHARAT_ENABLE_COMPAT_LINUX`. Without it the request fails, and nothing runs the image as a native program instead.
- The launcher learns the exit status of this program, not of those that it starts with `fork()`.

## Which programs

| Program | Result |
|---|---|
| Static and position-independent (`gcc -static-pie`) | Runs. An image from memory may have 8 MiB with a full MMU and 2 MiB with MMU-Lite. `CREATE_IMAGE` takes 1 MiB |
| Static at a fixed address (`gcc -static`) | Runs on ARM32 and RISC-V 64, where the check uses it. Not tried on ARM64. Refused on x86_64, where the kernel uses the addresses below 1 GiB |
| Dynamically linked | Refused: it needs a loader and files |
| Several threads | Runs, see [Threads](#threads) |
| `fork`, `wait`, `waitpid` | Runs, see [Programs that start programs](#programs-that-start-programs) |
| `execve` | Runs what the launcher offered, see [Replacing a program](#replacing-a-program) |
| `posix_spawn` | Runs. If the program cannot be started, the child ends with status 127, which POSIX allows, while on Linux the call itself fails |
| `system`, `popen` | Need `/bin/sh`, so the launcher has to offer a shell under that path. None has been tried |
| Reads or writes files | Only `/dev/null`, `/dev/zero`, the console and parts of `/proc` exist |
| Uses signals | Runs, see [Signals](#signals) and [Groups of programs](#groups-of-programs). No terminal belongs to a session, so Ctrl-C and Ctrl-Z do nothing |

### 32-bit CPUs

ARM32 runs Linux programs on a kernel with address spaces. The CPU needs ARMv7 with VFPv3, which Ubuntu's `armhf` programs use. Kernels that only protect memory regions (MPU) do not run them.

- ARM32 has a table of its own, with old numbers, `mmap2`, 64-bit file sizes and the private call `set_tls` (0xF0005) for the thread data.
- Everything with a time has two calls, one with 32-bit seconds and one with 64-bit seconds. The C library uses the old one as long as the value fits, so both must work. `linux_time.h` is the only place that knows the difference. In the new calls the upper half of the nanoseconds is not part of the value, and C libraries leave anything there.
- The helper page of Linux at 0xFFFF0FC0 does not exist. Only programs built for CPUs before ARMv7 need it.
- Calls for 16-bit and 32-bit user numbers, such as `getuid32`, are not in the table yet.

RISC-V 32 does not run Linux programs. It needs the same start data with 4-byte words, the generic table with only the calls that have 64-bit times, and a compiler with a C library, which Ubuntu 24.04 does not have.

## Differences between the CPUs

- ARM64 and RISC-V 64 share the numbers and the structures of `asm-generic`. x86_64 has its own `struct stat`, and packs `struct epoll_event`.
- On RISC-V 64, `tp` holds the thread data. It is saved with the other registers. ARM64 uses `TPIDR_EL0`, which the kernel keeps for each thread.
- ARM and RISC-V have no random number source yet, so `getrandom()` always fails there. The auxiliary vector has no `AT_HWCAP`, so the C library uses only the basic instructions of the CPU.
- A program must not find the address of the native startup page in its first argument register: the C library would call it when the program ends.

## Addresses

The kernel uses some low addresses itself, for its image or for devices. `hal_mm_kernel_ranges()` names them for each CPU, and a program gets no memory there: `mmap` with `MAP_FIXED` fails, and without it the kernel chooses another place. Before, a program that asked for such an address could take the interrupt controller or the console away from the kernel. This holds for native programs too.

| CPU | Not for programs |
|---|---|
| x86_64 | 0x80000000 to 4 GiB |
| ARM64 | 0x08000000 to 0x50000000 |
| ARM32 | 0x08000000 to 0x10000000, 0x40000000 to 0x60000000 |
| RISC-V 64 | 0x02000000 to 0x40000000, 0x80000000 to 0xC0000000 |
| RISC-V 32 | 0x02000000 to 0x40000000 |

## Threads

`pthread_create()`, `pthread_join()`, `pthread_exit()`, mutexes, condition variables, barriers, detached threads and `_Thread_local` variables work with the GNU C library on all four CPUs. They use these system calls:

| Call | What it does here |
|---|---|
| `clone` | Starts a thread that shares everything with the others, or a copy of the program that shares nothing. C libraries ask for these two. `posix_spawn()` asks for a child that uses the memory of its parent for a moment, and gets a copy. Any other request fails with `ENOSYS`. If no more threads fit it fails with `EAGAIN` |
| `clone3`, `rseq`, `set_robust_list` | Fail with `ENOSYS`. The C library then does without them |
| `futex` | Wait, wake, both with a bit set, and requeue. Lock, try and unlock for `PTHREAD_PRIO_INHERIT` |
| `exit` | Ends the calling thread, and wakes the one that joins it. If the first thread calls it, it ends like the others, and the program goes on until its last thread has ended |
| `exit_group` | Ends the whole program. `exit()` and the return from `main()` use it |
| `sched_yield`, `nanosleep`, `clock_nanosleep` | As on Linux. A sleep ends at its time, also between two ticks of the kernel, and never before |
| `pipe2`, `eventfd2`, `timerfd_create`, `epoll_*`, `poll`, `ppoll` | A thread that waits sleeps. A pipe holds 8 KiB, and writes of up to 4 KiB are not mixed. An end closes with its last file, also after `dup()`. `poll` takes up to 64 files, and so does an epoll instance. A write to a pipe without a reader sends `SIGPIPE`, and fails with `EPIPE` if the program ignores or handles that |
| `sched_getaffinity` | Shows the CPUs that are on, for the calling thread and the program only |
| `sched_setscheduler`, `sched_setparam` and their questions | See [Priorities of threads](#priorities-of-threads) |

A Linux thread is a [native thread](../../kernel/tasks-threads/program-threads.md) that begins in the middle of a system call: `arch_user_entry_copy()` gives it the registers of its parent. On RISC-V 64 the pointer to its data (`tp`) is one of them, so `arch_user_entry_set_thread_pointer()` sets it there. On the other CPUs the kernel keeps it for the thread. The scheduler places it on any CPU.

In a static program, one thread must not call `exit()` while another is still inside `pthread_exit()`. `exit()` takes away tables that the other one reads, and the C library then ends the program with `abort()`. This is so on Linux too. Wait with `pthread_join()` first, as `threads.c` does. The kernel log shows such an end as `USER_EXCEPTION: program stopped` with the code of a breakpoint.

Not done:

- RISC-V 32, which runs no Linux programs yet.
- Timeouts at a time of day. The kernel does not know the date, so `futex` refuses `CLOCK_REALTIME` with a timeout, which `pthread_mutex_timedlock()` and `sem_timedwait()` use. `pthread_cond_timedwait()` works on `CLOCK_MONOTONIC`.
- Locks that survive the end of their owner, and locks in memory that two programs share.
- A lock with `PTHREAD_PRIO_INHERIT`, see [Locks with priority inheritance](../../kernel/scheduler/realtime.md#locks-with-priority-inheritance), has no time limit, and `FUTEX_LOCK_PI2` and the requeue to such a lock are refused with `ENOSYS`.
- Most system calls of one program take turns on its home CPU. A thread that goes there stays until the scheduler moves it again, so threads that often make such calls also compute one after the other. `linux_runs_on_any_cpu()` lists the calls that run where the thread is: `futex`, `sched_yield`, `nanosleep`, `clock_nanosleep`, `clock_gettime`, `getpid`, `gettid`, `rt_sigprocmask` and `rt_sigreturn`. Calls that do not exist here, such as `set_robust_list`, are refused there too. Files, pipes and the address space need the home CPU. This has not been compared with Linux.
- Rounding modes and other settings of the floating-point unit are those of a new program, not those of the parent thread.

## Priorities of threads

`sched_setscheduler()`, `sched_setparam()`, `sched_getscheduler()`, `sched_getparam()`, `sched_get_priority_max()`, `sched_get_priority_min()` and the functions of the C library that use them, such as `pthread_setschedparam()` and `pthread_attr_setschedparam()`, work for the threads of the same program. The reasons are in [ADR-059](../../../adr/ADR-059-priorities-of-linux-threads.md).

| Policy | Priority | In the kernel | Turns |
|---|---|---|---|
| `SCHED_OTHER` | 0 | 10, or less if the launcher says so | 10 ms, then another thread of the same priority |
| `SCHED_RR` | 1 to 13 | 11 to 23 | As above |
| `SCHED_FIFO` | 1 to 13 | 11 to 23 | Until it waits, or a more urgent one is ready |

- **The launcher has to allow it**, with a `priority` above 10 in its request. `RLIMIT_RTPRIO` shows how far the program may go. A build with [`BHARAT_SCHED_BUDGET_REQUIRED`](../../kernel/scheduler/realtime.md#a-budget-as-a-condition) also wants a time budget, for 10 as well, and gives the child of `fork()` 7. Without it the program gets `EPERM`, also as user 0. The program still starts with `SCHED_OTHER`.
- **A new thread and a child of `fork()` have the policy and priority of the one that created them.** They stay after `execve()`.
- **A program should ask for the range.** Numbers above 13 get `EINVAL`, and Linux has 99.
- **A real-time thread that never waits keeps its CPU from every less urgent thread there**, normal programs included. There is no limit like the 95 % of Linux. The launcher can give the program a [time budget](../../kernel/scheduler/realtime.md).

What differs from Linux: `SCHED_BATCH`, `SCHED_IDLE`, `SCHED_DEADLINE`, `SCHED_RESET_ON_FORK`, `sched_setattr()`, `sched_setaffinity()`, `nice()` and `setpriority()` do not exist. A `SCHED_FIFO` thread that a more urgent one interrupted may go behind others of its priority. The launcher can still set the priority of all threads with `BH_PROCESS_OP_PLACE`, and the questions above do not show that. A program cannot ask about other programs (`ESRCH`).

## Programs that start programs

`fork()`, `wait()`, `waitpid()` and `getppid()` work with the GNU C library, also in a program with several threads.

- The child is a copy with the same addresses, one thread, and the registers of the caller, those for floating point and vectors included. It has the same open files, so a pipe connects the two programs.
- **Both use the same memory until one of them writes** (ADR-054). The first write to a page takes a page fault and copies that page. The limit counts every page for both from the start, so a later write cannot fail for the limit. A build with `BHARAT_ENABLE_COW: OFF` copies all memory at once.
- The home CPU does nothing else during `fork()`, which takes a few milliseconds for each 16 MiB in the emulator.
- The child has the same home CPU as its parent. Its thread may run on any CPU.
- **It gets only the right to execute the images that were offered to its parent**, each with a capability of its own that it cannot pass on. What the launcher has taken back is left out. `fork()` fails with `ENOSYS` if the program has memory that belongs to a capability and does not leave it out.
- **All programs of a family share the limits of the first one**: its memory, 8 programs and its threads. At a limit `fork()` fails with `EAGAIN`, or `ENOMEM` if the machine has no memory, and nothing is left of the child.
- `vfork()` is a `fork()`. The parent goes on at once.
- When a program ends, its files close at once. Its memory is freed when its parent has asked how it ended.
- `wait4` and `waitpid` know `WNOHANG`, `WUNTRACED` and `WCONTINUED`, and the numbers of groups. They fail with `ENOSYS` if the program asks what the child used, and with `EINVAL` for other options.
- A program whose parent has ended goes on, and `getppid()` returns 0. The kernel cleans up when it ends, within about a second.
- The launcher knows only the first program. When it releases that one, all others are ended.
- An MPU build has no `fork()`, because two programs cannot have different memory at one address there. Native programs have none at all: they start others explicitly.

### Choosing how a program is copied

The launcher decides before the start, with `BH_PROCESS_OP_SET_COPY_STRATEGY` ([ADR-055](../../../adr/ADR-055-choosing-how-a-program-is-copied.md)). It also says what the program may choose itself, which is nothing if it does not say. The program reads and writes one word in `/proc/bharat/copy`:

| Word | What `fork()` does | Good for |
|---|---|---|
| `auto` | What the build does best: sharing if it can | Programs that do not care |
| `shared` | Both use the same pages until one writes | Children that write little |
| `at-once` | Copies everything | Writes that must not wait for a copy later |

A write fails with `EPERM` if the launcher did not allow this way, and with `EINVAL` for another word. Children and the programs that `execve()` starts keep the choice.

Single areas need no permission. `madvise()` knows `MADV_DONTFORK`, `MADV_DOFORK`, `MADV_WIPEONFORK` and `MADV_KEEPONFORK`, which work as on Linux. Any other advice fails with `EINVAL`, and the C library goes on without it.

## Signals

Handlers, masks and the signals between programs and threads work with the GNU C library on all four CPUs, also `pthread_kill()`, `pthread_cancel()`, `sigaltstack()` and `siglongjmp()`. The kernel has no signals of its own: it only has a thread look at something before it goes back to its program ([ADR-053](../../../adr/ADR-053-notices-and-signals.md)).

- **A signal arrives wherever the thread is.** If it computes, also on another CPU, an interrupt brings it into the kernel. If it waits, the wait ends.
- A handler gets `siginfo_t` and `ucontext_t` as on Linux, with the vector registers. All registers come back after it, and the program may change them there. What a program must not choose is corrected, or the program ends with `SIGSEGV`.
- A call that a signal interrupts goes on if no handler ran, or if the handler has `SA_RESTART` and Linux continues this call too. Otherwise it gives `EINTR`. A wait with an end does not begin anew.
- **A program can send signals only to its family:** the programs that descend by `fork()` from the same first one. For any other number `kill()` gives `ESRCH`. The launcher controls the first program through its capability, not with signals.
- `SIGCHLD` tells a parent that a child ended. If the parent ignores it, the kernel cleans up the child. `SIGPIPE` comes from a pipe without a reader.
- **`SIGSTOP` stops a program, and `SIGCONT` lets it go on.** `SIGTSTP`, `SIGTTIN` and `SIGTTOU` stop it if it has no handler for them. Each thread first completes what it does in the kernel. The parent hears of it when all have stopped. A call that waited goes on afterwards, as on Linux. `SIGKILL` ends a stopped program at once, and all other signals wait until it goes on.
- A program that ends by a signal has the status that `WTERMSIG()` reads. Its launcher sees the negative number of the signal.
- Faults are told apart: `SIGSEGV`, `SIGBUS`, `SIGILL`, `SIGTRAP`, and `SIGFPE` on x86_64. The other CPUs do not report a division by zero.
- Up to 32 signals of a program can wait with their data. Then `sigqueue()` gives `EAGAIN`, and the others arrive without data. A thread that ends takes the signals that were only for it along.
- A signal for the program that one thread can no longer take, because it blocks it now or ends, goes to another thread that accepts it.
- `races.c`, `frames.c`, `code.c` and `pages.c` of `linux_hello` test what is hard to hit: threads that end, block, wait, move and are replaced while signals arrive, damaged signal frames, code that one thread changes and another runs, and pages that lose their rights or are copied while threads on other CPUs write to them. Each of the eight programs runs one of them. They also pass on Linux.

Not done:

- `alarm()`, `setitimer()`, `timer_create()` and `signalfd()`.
- `SIGINT` and `SIGTSTP` from the console, and `tcsetpgrp()`.
- `MINSIGSTKSZ` of older programs is enough on x86_64 for the registers that the kernel saves (AVX). There is no `AT_MINSIGSTKSZ`.

## Groups of programs

`setpgid()`, `getpgid()`, `getpgrp()`, `setsid()` and `getsid()` work as on Linux, and `kill()` and `waitpid()` take the number of a group. A shell uses this for the programs of a pipeline.

- The first program of a family leads the first group and session. So `setpgid()` and `setsid()` give `EPERM` for it.
- Groups exist only inside a family. The number of any other one gives `ESRCH`.
- In a group that nobody watches, `SIGTSTP`, `SIGTTIN` and `SIGTTOU` stop nothing, because nobody could let it go on. Such a group has no program whose parent is in another group of the same session. The first group is one, since its launcher is no Linux program.
- If the last program that watches a stopped group ends, the group gets `SIGHUP` and `SIGCONT`.

## Replacing a program

`execve()` and the functions of the C library that use it start one of the offered images in the place of the caller.

- A path is taken as seen from the working directory, and `.`, `..` and double slashes are resolved. A path that nobody offered gives `ENOENT`, one that the launcher has taken back `EACCES`.
- The new program gets its arguments and its environment, up to 16 KiB together. More gives `E2BIG`.
- It keeps the number of the program, its parent, its limits, its working directory, its signal mask, the signals that wait and those that it ignores. Handlers are gone. It keeps its files, except those with `O_CLOEXEC`, which close.
- Any thread may call it. All others end first, wherever they run or wait. If two call it at once, one of them wins.
- **If it fails, nothing has changed**, and the call returns an error. For this both programs are in memory for a moment, so both must fit into the limit of the family, or the call gives `ENOMEM`.
- Scripts that begin with `#!` and dynamically linked programs give `ENOEXEC`.
- An MPU build has no `execve()`.

## AVX

The C library decides which CPU a program needs. Ubuntu's `amd64v3` packages, which the CI machines use, need a CPU with AVX2 (x86-64-v3). On an older CPU such a program stops with an invalid instruction, as it does on Linux. The target therefore uses QEMU's `max` CPU.

- Each CPU that has AVX turns it on when it starts. A thread switch then saves these registers with `XSAVE`, and with `FXSAVE` on a CPU without AVX.
- What is turned on and what is saved must be the same. `ext_state.c` therefore reads it from the CPU.
- AVX-512 stays off, because the save area of a thread has no room for it.
- `arch_cpu_has_system_all()` still answers no for every feature of one architecture, AVX included, because `ARCH_CPU_FEAT_TARGET__COUNT` has the wrong value. Correcting it also switches on PCID in the TLB code, which has never run, so that needs its own change and tests.

## RISC-V vectors

The C library of Ubuntu 26.04 for RISC-V needs a CPU with vectors (RVA23). The kernel neither turns them on for programs nor saves them, so such a program would stop with an illegal instruction. The build of `riscv64_desktop_headless_linux` refuses that compiler. The one of Ubuntu 24.04 works. The CI machines use Ubuntu 26.04, so they check both ARM targets but not RISC-V 64.

## What the program finds at its start

- `argc`, `argv`, the environment (empty if the launcher started the program) and the auxiliary vector, as Linux writes them (`linux_start.c`).
- All general registers are zero except the stack pointer.
- A stack of 8 MiB, which takes memory as it is used, and the end of the heap right after the image.

System calls keep every register but RAX, RCX and R11 on x86_64, X0 on ARM64, R0 on ARM32 and A0 on RISC-V, which programs count on.

## Random numbers

`getrandom()` and `/dev/urandom` use the random number instruction of the CPU. If the CPU has none, they fail. They never return numbers that can be guessed, because programs make keys from them. The processor that QEMU emulates by default has none.

The C library makes its stack guard from 16 bytes that the kernel must supply. On a CPU without that instruction they only differ from one start to the next, so an attacker may guess them.

## Rules for kernel code

- What Linux programs expect belongs in `core/personalities/compat/linux/`. The kernel calls it through `personality_ops_t`: `prepare_start` before the first thread runs, `offer_executable` for an image that the launcher offers, `normalize_syscall_return` for every result, `before_user_return` for a thread that got a notice, `threads_ended` when its last thread is gone, and `process_ended` when the program is released.
- A call that does nothing must fail. A program builds on a success.
- A call marked `BH_SYSCALL_F_FAST` cannot copy the memory of the program. `epoll_ctl` and `timerfd_gettime` had the mark and always failed. A host test now refuses it.
- What a thread has for itself, such as its signal mask, is in `personality_data` of the thread. Its size is `BHARAT_THREAD_PERSONALITY_WORDS` in the top `CMakeLists.txt`, and zero in a native build.
- Wait with a `wait_source_t` in the object (`linux_wait.h`, ADR-050), never by yielding in a loop. After the wait, look again, and check the age of the object, because another thread may have closed the file.
- A wait may end because of a signal. Return what `linux_interrupted()` gives if nothing was done yet, and what was done otherwise. Ask `linux_signal_waits()` first: another thread may have taken the signal, and then the wait goes on.
- A thread that changes its mask, stops to wait for a signal or ends has to pass on the signals of the program that it was chosen for (`linux_signals_thread_ends()`, `set_mask()`).
- Send a signal with `linux_signal_send()` on the home CPU of the program that gets it. Do it last, because it may end the calling program.
- List a call in `linux_runs_on_any_cpu()` only if it uses nothing but the calling thread, the clock and the memory of the program.
- `linux_family.c` alone knows who is the parent of whom. The kernel only knows that somebody waits (`exit_source`) or that nobody will (`unattended`).
- State of a program is reached from its home CPU only, so it needs no lock. The tables of pipes, eventfds, timerfds and epoll instances belong to all programs, so a place in one is taken with `linux_object_claim()`. What is in the place belongs to the programs that share the file, which have the same home CPU. Give the objects a lock before programs with different homes share one.
