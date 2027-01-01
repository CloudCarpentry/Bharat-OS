---
name: bharat-os-personality
description: Apply when working on Linux, Android, or POSIX compatibility personalities, syscall translation, Binder shims, futex emulation, or VFS adaptation.
---

# Bharat-OS Personality Skill

## Mission

Bharat-OS supports ecosystem personalities (Linux, Android, POSIX) to allow running unmodified applications and libraries on top of its capability microkernel without polluting the trusted kernel computing base.

## Architectural Boundaries

1. **Isolation from Kernel Core**:
   - Compatibility personalities live strictly in `core/personalities/compat/` or in userland compatibility services.
   - **Never place Linux or Android specific data structures, syscall numbers, or emulation hooks inside `core/kernel/`.**
   - The kernel core exposes only clean, native Bharat-OS capabilities and syscalls.
2. **Translation Layer Mechanics**:
   - Personalities act as translation shims that map foreign interfaces to native Bharat-OS primitives:
     - Linux `futex` -> Native kernel waitqueue / fast-lock mechanism.
     - Linux `epoll` / `eventfd` / `timerfd` -> Native async notification channels and HAL timers.
     - Linux `fork` -> `process_copy_current()`; who is the parent of whom is only in `linux_family.c`. Never copy a capability table: give the child each thing it may use, after a check (ADR-051). How the memory is copied is in `linux_copy.c`; a new way needs a refusal where the build cannot do it, never another way in silence (ADR-055).
     - Linux `execve` -> an executable image that the launcher offered, and `process_replace_prepare()` / `process_replace_finish()`. A path is a name in `linux_exec.c` and no authority. Whatever can fail comes before the other threads end (ADR-052).
     - Linux signals -> `thread_notify()` and the hook `before_user_return`. The kernel knows no signals. Send one with `linux_signal_send()`, and only to programs of the same family. Never trust what a handler returns to: pass it through `arch_trap_accept_registers()` and `arch_ext_state_write_user()` (ADR-053). A program is stopped by its own threads, on the home CPU (`linux_stop.c`), so a wait of a system call must also end when `linux_signal_waits()` says so. A thread that ends or blocks a signal passes on what it was chosen for, and its places in the queue are freed.
     - Android `Binder` -> Native microkernel IPC / uRPC capability-delegated endpoints.
     - Linux `procfs` / `sysfs` -> Virtual filesystem service routing.
3. **Security Invariants**:
   - Foreign syscall translation must enforce the same capability mediation as native operations.
   - A compromised or misbehaving personality layer cannot elevate privileges; it is bound by the capabilities granted to its process.
4. **Maturity & Partial Compatibility Reporting**:
   - Any personality feature that is scaffolded or only partially implemented must be explicitly recorded in `interface/contracts/implementation_maturity.json`.
   - Never claim full Linux or Android binary compatibility until proven by end-to-end userland test suites.
   - A host test of a translated call does not show that a program can run. For Linux the proof is a program built by the normal Linux compiler that runs at boot (`core/services/core/linux_hello`, target `x86_64_desktop_headless_linux`). See `docs/architecture/personalities/linux/running-linux-programs.md`.
5. **Rules for Translated Calls**:
   - C libraries try calls and arguments that may not exist, some of them in hot paths: the GNU C library calls `madvise(MADV_DONTNEED)` whenever a thread ends. Adding a call moves its refusals to the home CPU too, unless it is in `linux_runs_on_any_cpu()` and goes home by itself with `sched_begin_kernel_work()`. `madvise` made the end of a thread 5 times slower that way. Run `tools/bench/run_bench_diff.py --suite linux` after adding one.
   - A call that does nothing must fail with the error that Linux programs expect. Never report success for it, and never return random numbers that can be guessed.
   - The kernel reaches a personality only through `personality_ops_t` (`prepare_start`, `normalize_syscall_return`, `before_user_return`, `process_ended`). What is kept for a program is used on its home CPU and freed in `process_ended`.
   - Errors of the system call gate itself also go through `normalize_syscall_return`, so an unknown Linux call is `ENOSYS`.
   - A Linux thread is a native thread. Start and end it with the functions in `process/user_thread.h`, wait with `user_word_wait()` for a word and with a `wait_source_t` for an object, and keep what belongs to one thread in its `personality_data`, whose size is set per build (`BHARAT_THREAD_PERSONALITY_WORDS`), so that native builds pay nothing for it. Never keep a pointer to the stack of a waiting thread.
   - A word that the program changes too, on any CPU, needs `user_word_replace()`. A copy to the program writes byte by byte.
   - A call that waits gets `K_ERR_INTERRUPTED` when a signal comes. Return `linux_interrupted()` then, or what was done so far. Never drop work that is half done.
   - Check a change to threads with an ordinary `pthread` program that also runs on Linux (`linux_hello/threads.c`), because C libraries use calls and options that a test of single calls does not think of.

## Verification Checklist

- [ ] Ensure no personality includes or definitions leak into `core/kernel/` (run `python3 tools/lint/check_layer_references.py`).
- [ ] Run focused personality unit tests (e.g. `quality/tests/core/personality/`, `quality/tests/host/compat/`).
- [ ] Verify that foreign syscall numbers are translated in the personality layer and not registered in `native_syscalls.json`.
- [ ] Test error conversion: ensure foreign errno values (e.g. `EINVAL`, `EFAULT`, `EPERM`) map deterministically to native `BH_STATUS_*` codes and vice-versa.
