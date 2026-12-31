---
title: Linux Syscall Compatibility Matrix
status: Draft
owner: Documentation Working Group
last_updated: 2026-12-26
tags:
  - docs
  - architecture
  - personalities
see_also:
  - README.md
---
# Linux Syscall Compatibility Matrix

This document describes selected x86_64 semantic examples. For a newer exact list of registered entries on x86_64, ARM64, RV64 and ARM32, see [personality syscall catalogue](../syscall/personality-syscall-catalogue.md). Registration is not full compatibility.

## Status
Partial. A static program starts, prints and ends on x86_64, ARM64, ARM32 and RISC-V 64, see [Running Linux Programs](linux/running-linux-programs.md). The boot test uses only the calls that the C library makes for that. The others have host tests only.

## Scope
Mapping between Linux syscalls and Bharat-OS kernel primitives.

## Supported Syscall Surface (x86_64 ABI)

| Syscall | NR | Class | Subsystem Backend | Semantics & Behaviors |
| :--- | :--- | :--- | :--- | :--- |
| `read` | 0 | `BH_SYS_CLASS_IO` | VFS / Pipe / Eventfd / Timerfd / Procfs | Bounded usercopy buffer read, returns byte count or -EAGAIN |
| `write` / `writev` | 1 / 20 | `BH_SYS_CLASS_IO` | Pipe / Eventfd / Console | Returns the byte count or -EPIPE. The console takes up to 4096 bytes per call |
| `open` / `openat` | 2 / 257 | `BH_SYS_CLASS_IO` | Procfs / DevNodes | Opens `/dev/null`, `/dev/zero`, `/dev/urandom`, `/dev/tty` and parts of `/proc`. There are no files, so anything else is `ENOENT` |
| `close` | 3 | `BH_SYS_CLASS_IO` | Resource Lifecycle | Decrements refcount, tears down pipe/eventfd/timerfd/epoll instances |
| `stat` / `fstat` / `lstat` / `newfstatat` / `statx` | 4 / 5 / 6 / 262 / 332 | `BH_SYS_CLASS_IO` | VFS / Metadata | Synthesizes standard `linux_stat` buffer (mode, dev, ino, size) |
| `poll` / `ppoll` | 7 / 271 | `BH_SYS_CLASS_IO` | I/O Multiplexing | Inspects descriptor readiness (POLLIN/POLLOUT/POLLHUP/POLLERR). Without files it sleeps |
| `mmap` / `munmap` / `mprotect` | 9 / 11 / 10 | `BH_SYS_CLASS_MEMORY` | VMM | Private memory only, no files. Without an address, or if the wished one is taken, the kernel chooses. `MAP_FIXED` does not replace what is there (`EEXIST`) |
| `brk` | 12 | `BH_SYS_CLASS_MEMORY` | VMM | Moves the end of the heap, or returns the old end if it cannot |
| `pipe` / `pipe2` | 22 / 293 | `BH_SYS_CLASS_IPC` | Pipe Ring Buffer | Bounded FIFO (4096B), nonblocking support, EOF/EPIPE detection |
| `dup` / `dup2` / `dup3` | 32 / 33 / 292 | `BH_SYS_CLASS_IO` | FD Table | Clones descriptor map entry, supports `O_CLOEXEC` |
| `getpid` / `gettid` | 39 / 186 | `BH_SYS_CLASS_PROCESS` | Scheduler | The first thread has the number of the program |
| `fork` / `vfork` | 57 / 58 | `BH_SYS_CLASS_PROCESS` | Process Manager | Partial: memory is shared until written, see [Programs that start programs](linux/running-linux-programs.md#programs-that-start-programs) |
| `execve` | 59 | `BH_SYS_CLASS_PROCESS` | Process Manager | Images that the launcher offered (ADR-052). No scripts and no shared libraries |
| `clone` | 56 | `BH_SYS_CLASS_PROCESS` | Process/Thread | Threads, and copies of the program that share nothing. Other requests get `ENOSYS` |
| `exit` / `exit_group` | 60 / 231 | `BH_SYS_CLASS_PROCESS` | Process/Thread | End one thread, or the program with all its threads |
| `sched_yield` / `sched_getaffinity` | 24 / 204 | `BH_SYS_CLASS_PROCESS` | Scheduler | The CPUs that are on, for the calling thread and the program only |
| `sched_setparam` / `getparam` / `setscheduler` / `getscheduler` / `get_priority_max` / `get_priority_min` | 142 to 147 | `BH_SYS_CLASS_PROCESS` | Scheduler | `SCHED_OTHER`, `SCHED_FIFO` and `SCHED_RR` with 1 to 13, as far as the launcher allows (ADR-059) |
| `nanosleep` / `clock_nanosleep` | 35 / 230 | `BH_SYS_CLASS_PROCESS` | Scheduler | A length of time, or a point on `CLOCK_MONOTONIC` |
| `fcntl` | 72 | `BH_SYS_CLASS_IO` | FD Table | Handles `F_DUPFD`, `F_GETFD`, `F_SETFD`, `F_GETFL`, `F_SETFL` |
| `getcwd` / `chdir` | 79 / 80 | `BH_SYS_CLASS_IO` | VFS Path Resolver | Maintains per-process current working directory string |
| `access` / `faccessat` | 21 / 269 | `BH_SYS_CLASS_IO` | VFS / Capabilities | Verifies capability read/write/exec rights on target path |
| `readlink` / `readlinkat` | 89 / 267 | `BH_SYS_CLASS_IO` | none | There are no symbolic links. `/proc/self/exe` is `ENOENT`, because programs do not come from files |
| `getrandom` | 318 | `BH_SYS_CLASS_SYSTEM` | Random number instruction of the CPU | Fails if the CPU has none (`EAGAIN` with `GRND_NONBLOCK`, else `ENOSYS`) |
| `eventfd` / `eventfd2` | 284 / 290 | `BH_SYS_CLASS_IPC` | Eventfd Counter | 64-bit notification counter, semaphore decrement, `EFD_NONBLOCK` |
| `epoll_create` / `epoll_create1` | 213 / 291 | `BH_SYS_CLASS_IO` | Epoll Demuxer | Creates epoll instance with wait list table |
| `epoll_ctl` / `epoll_wait` / `pwait` | 233 / 232 / 281 | `BH_SYS_CLASS_IO` | Epoll Demuxer | Registers descriptors (ADD/MOD/DEL), queries multi-source readiness |
| `timerfd_create` / `settime` / `gettime` | 283 / 286 / 287 | `BH_SYS_CLASS_IO` | HAL Monotonic Timer | Armed periodic/one-shot timer expiration tick accumulator |
| `futex` | 202 | `BH_SYS_CLASS_IPC` | Waits of the scheduler | Wait, wake and requeue between the threads of one program. Locks with priority inheritance (6, 7, 8), without a time limit. No timeout at a time of day |
| `rt_sigaction` / `rt_sigprocmask` / `rt_sigreturn` / `rt_sigpending` / `rt_sigtimedwait` / `rt_sigqueueinfo` / `rt_sigsuspend` / `sigaltstack` | 13 / 14 / 15 / 127 / 128 / 129 / 130 / 131 | `BH_SYS_CLASS_PROCESS` | Notices of the scheduler (ADR-053) | See [Signals](linux/running-linux-programs.md#signals) |
| `kill` / `tkill` / `tgkill` / `pause` | 62 / 200 / 234 / 34 | `BH_SYS_CLASS_PROCESS` | Notices of the scheduler (ADR-053) | Only programs of the same family, or a group of them |
| `setpgid` / `getpgrp` / `setsid` / `getpgid` / `getsid` | 109 / 111 / 112 / 121 / 124 | `BH_SYS_CLASS_PROCESS` | Linux layer only | See [Groups of programs](linux/running-linux-programs.md#groups-of-programs) |

## Contract
- Linux personality uses `normalize_syscall_return` to map `kstatus_t` to `-errno`.
- Unsupported syscalls return `-ENOSYS`.

## Failure Behavior
Negative `kstatus_t` in range [-1, -1000] are translated via `linux_errno_from_bh_status`.
Violations of capability rights or memory boundaries fail closed with `-EACCES` or `-EFAULT`.
