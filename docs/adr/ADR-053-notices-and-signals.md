---
title: Notices and Signals
status: Accepted
owner: Documentation Working Group
last_updated: 2026-12-28
tags:
  - docs
  - adr
see_also:
  - ADR-050-waiting-for-kernel-objects.md
  - ADR-051-copies-of-programs.md
  - ../architecture/personalities/linux/running-linux-programs.md
date: 2026-12-28
---
# Context

Linux programs need signals: a shell ends its commands with them, a parent learns by them that a child ended, and C
libraries cancel threads with them. A signal reaches a thread that computes, that is inside the kernel or that waits,
on any CPU. The kernel itself has no signals, and native programs control others through capabilities.

# Decision

1. **The kernel only passes on a notice.** `thread_notify()` says: this thread has to look at something before it goes
   back to its program. The kernel does not know what. It ends a wait of the thread, or sends an interrupt to the CPU
   where the thread computes.
2. **The personality decides** in the hook `before_user_return` of `personality_ops_t`. The thread itself calls it, on
   the CPU where it is, after a system call, a fault or an interrupt. The hook gets the registers with which the program
   continues, and may change them. A thread without a notice pays for one comparison.
3. **Only waits that a program asked for end early:** for a word in its memory and for kernel objects. They return
   `K_ERR_INTERRUPTED`. Waits inside kernel work are completed first.
4. **Signals belong to the Linux layer:** `linux_signal.c` has the handlers, the masks and what waits, and
   `linux_signal_frame.c` what a handler finds on its stack on each CPU.
5. **The right to send comes from `fork()`.** A Linux program can send signals to the programs that descend from the same
   first one, and to no others, whatever number it gives. This is no native authority: it gives no right over other
   programs, and a native capability to control a process gives no right to send signals.
6. **What a handler returns to is not trusted.** The program can write any registers there. The CPU loads only what a
   program may choose: no kernel address, no other privilege level, interrupts on, and valid settings of the vector
   unit. `arch_trap_accept_registers()` and `arch_ext_state_write_user()` see to that. If it is refused, the program gets
   `SIGSEGV`.
7. **Who sends a signal that ends a program ends it at once,** without waiting for one of its threads to look.
8. **Threads stop themselves, at home.** A signal that stops a program is a notice for all its threads. Each completes its
   kernel work, goes to the home CPU and sleeps there until `SIGCONT`. So a stopped program holds nothing in the kernel,
   the scheduler needs no new state, and the native capability to end a program works on it. All changes happen on one
   CPU, so stopping and going on cannot overtake each other. The parent is told when the last thread has stopped.
9. **Groups and sessions belong to the Linux layer** and exist only inside a family. They give no rights.

# Consequences

- Other personalities can use the same notice for what they need, such as an alert or a request to end.
- A system call that waits has to handle one more result. If no handler runs, the call is made again and the program does
  not notice. A wait with an end keeps that end.
- On x86_64 a system call that ends in another place than it began returns with `IRETQ` instead of `SYSRET`, because all
  registers have to be loaded.
- Only a build with a Linux layer has room in each thread for its signals (`BHARAT_THREAD_PERSONALITY_WORDS`, 96 bytes).
  A native build has none, and the notice itself fits into a gap. The handlers and the queue of a program take 3,360
  bytes, which only a Linux program gets.
- The kernel now tells apart invalid instructions, arithmetic errors, wrong alignment and breakpoints on each CPU
  (`hal_cpu_program_error()`).
- Memory that becomes executable with `mprotect()` is written back from the data cache first, and on RISC-V all CPUs drop
  the instructions that they fetched. Before, a program on ARM or RISC-V could run old instructions there.
- The place in the queue of signals belongs to the program and not to the thread that the signal is for. So it is freed
  when that thread ends, and when `execve()` ends all others.
- A signal for the program goes to one thread. If that thread blocks it before it looked, or ends, another one that
  accepts the signal gets the notice.
