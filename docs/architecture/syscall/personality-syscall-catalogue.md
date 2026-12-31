---
title: Personality syscall catalogue
status: Active
owner: Kernel & Personalities Working Group
last_updated: 2026-12-31
tags:
  - architecture
  - syscall
  - personalities
---

# Personality syscall catalogue

Snapshot of checked-in dispatch registrations at `8543f6a4b9ca891d0839b2d22931e54319fbf2f5` (developer). This is an inventory of **entry points, not a list of fully supported semantics**. The [support architecture](personality-syscall-support.md) defines coverage and the [implementation roadmap](../../roadmap/PERSONALITY-SYSCALL-ROADMAP.md) defines future work. The [maturity registry](../../../interface/contracts/implementation_maturity.json) remains authoritative for subsystem evidence.

## Inventory totals

| Interface | Registered entries | Evidence boundary |
|---|---:|---|
| Native | 33 (26 stable, 7 experimental) | Manifest ABI status, not maturity |
| Linux x86_64 | 86 | Static Linux guest subset |
| Linux ARM64 | 69 | Generic table excluding RISC-V-only cache call |
| Linux RISC-V 64 | 70 | Generic table including cache call; scalar toolchain required |
| Linux ARM32 EABI | 96 | Includes two ARM private calls and time64 entries |
| Linux RISC-V 32 | No qualified guest ABI | Generic code selection does not establish RV32 compatibility |
| Android | Shares Linux table; no additional raw syscall registrations | Bionic/ART/Binder integration incomplete |
| Windows | 19 indices, including 1 explicit unsupported entry | 18 non-fallback handlers; host-tested subset, no PE guest loader |
| POSIX | 12 APIs marked implemented in subset contract, 31 items in scope | Source APIs, not raw syscalls; backend-dependent |

Counts exclude table holes and unregistered number constants. Aliases with distinct numbers count separately. Counts must not be summed across architectures to claim coverage.

## Native ABI (all manifest entries)

Source: [native manifest](../../../interface/contracts/abi/native_syscalls.json), [ABI lock](../../../interface/contracts/abi/native_syscalls.lock.json). A dash means no explicit capability requirement in the manifest; implicit current-thread/process checks still apply. For invoke, the listed metadata is not the full operation-specific authority check. IDs 26–69 are absent from this manifest snapshot; do not allocate them informally.

| Number | Symbol | ABI status | Class | Handler | Manifest capability type |
|---:|---|---|---|---|---|
| 0 | `BH_SYS_NOP` | stable | system | `bh_sys_nop` | — |
| 1 | `BH_SYS_THREAD_CREATE` | stable | process | `bh_sys_thread_create` | `CAP_TYPE_PROCESS` |
| 2 | `BH_SYS_THREAD_DESTROY` | stable | process | `bh_sys_thread_destroy` | `CAP_TYPE_THREAD` |
| 3 | `BH_SYS_SCHED_YIELD` | stable | system | `bh_sys_sched_yield` | — |
| 4 | `BH_SYS_VMM_MAP_PAGE` | stable | memory | `bh_sys_vmm_map_page` | `CAP_TYPE_MEMORY` |
| 5 | `BH_SYS_VMM_UNMAP_PAGE` | stable | memory | `bh_sys_vmm_unmap_page` | `CAP_TYPE_MEMORY` |
| 6 | `BH_SYS_CAPABILITY_INVOKE` | stable | capability | `bh_sys_cap_invoke` | `CAP_TYPE_NONE` |
| 7 | `BH_SYS_ENDPOINT_CREATE` | stable | ipc | `bh_sys_endpoint_create` | `CAP_TYPE_PROCESS` |
| 8 | `BH_SYS_ENDPOINT_SEND` | stable | ipc | `bh_sys_endpoint_send` | `CAP_TYPE_ENDPOINT` |
| 9 | `BH_SYS_ENDPOINT_RECEIVE` | stable | ipc | `bh_sys_endpoint_receive` | `CAP_TYPE_ENDPOINT` |
| 10 | `BH_SYS_CAPABILITY_DELEGATE` | stable | capability | `bh_sys_cap_delegate` | `CAP_TYPE_NONE` |
| 11 | `BH_SYS_SCHED_SLEEP` | stable | system | `bh_sys_sched_sleep` | — |
| 12 | `BH_SYS_SCHED_SET_PRIORITY` | stable | system | `bh_sys_sched_set_priority` | `CAP_TYPE_SCHED` |
| 13 | `BH_SYS_SCHED_SET_AFFINITY` | stable | system | `bh_sys_sched_set_affinity` | `CAP_TYPE_SCHED` |
| 14 | `BH_SYS_INTENT_SET` | stable | system | `bh_sys_intent_set` | `CAP_TYPE_PROCESS` |
| 15 | `BH_SYS_INTENT_GET` | stable | system | `bh_sys_intent_get` | `CAP_TYPE_PROCESS` |
| 16 | `BH_SYS_MEM_ALLOC_CLASS` | stable | memory | `bh_sys_mem_alloc_class` | `CAP_TYPE_MEMORY` |
| 17 | `BH_SYS_FAULT_DOMAIN_CREATE` | stable | system | `bh_sys_fault_domain_create` | `CAP_TYPE_PROCESS` |
| 18 | `BH_SYS_FAULT_DOMAIN_DESTROY` | stable | system | `bh_sys_fault_domain_destroy` | `CAP_TYPE_NONE` |
| 19 | `BH_SYS_FAULT_DOMAIN_ATTACH` | stable | system | `bh_sys_fault_domain_attach` | `CAP_TYPE_NONE` |
| 20 | `BH_SYS_READ` | stable | io | `bh_sys_read` | `CAP_TYPE_NONE` |
| 21 | `BH_SYS_WRITE` | stable | io | `bh_sys_write` | `CAP_TYPE_PROCESS` |
| 22 | `BH_SYS_GET_SUBSYSTEM_CAPS` | stable | system | `bh_sys_get_subsystem_caps` | `CAP_TYPE_NONE` |
| 23 | `BH_SYS_THREAD_EXIT` | stable | process | `bh_sys_thread_exit` | — |
| 24 | `BH_SYS_TIME_GET` | stable | system | `bh_sys_time_get` | — |
| 25 | `BH_SYS_ENDPOINT_CALL` | stable | ipc | `bh_sys_endpoint_call` | `CAP_TYPE_ENDPOINT` |
| 70 | `BH_SYS_HMEM_CREATE` | experimental | memory | `bh_sys_hmem_create` | `CAP_TYPE_PROCESS` |
| 71 | `BH_SYS_HMEM_DESTROY` | experimental | memory | `bh_sys_hmem_destroy` | `CAP_TYPE_HMEM` |
| 72 | `BH_SYS_HMEM_QUERY` | experimental | memory | `bh_sys_hmem_query` | `CAP_TYPE_HMEM` |
| 73 | `BH_SYS_HMEM_MAP_CPU` | experimental | memory | `bh_sys_hmem_map_cpu` | `CAP_TYPE_HMEM` |
| 74 | `BH_SYS_HMEM_UNMAP_CPU` | experimental | memory | `bh_sys_hmem_unmap_cpu` | `CAP_TYPE_HMEM` |
| 75 | `BH_SYS_HMEM_SYNC_FOR_CPU` | experimental | memory | `bh_sys_hmem_sync_for_cpu` | `CAP_TYPE_HMEM` |
| 76 | `BH_SYS_HMEM_SYNC_FOR_DEVICE` | experimental | memory | `bh_sys_hmem_sync_for_device` | `CAP_TYPE_HMEM` |

Capability operations multiplexed through number 6 (launch, management, waits, executable images, resource controls, etc.) are **not** additional raw syscall numbers. Consult the [capability invoke contract](syscall-capability-enforcement.md) and the operation UAPI/ADR for rights, argument layout, profiles and lifetime. Never map a foreign syscall number into the native namespace.

## Linux ABI: complete list of registered names in this snapshot

Source: [dispatch tables](../../../core/personalities/compat/linux/linux_syscall.c) and headers [x86_64](../../../core/personalities/abi/linux/include/linux_syscall_numbers_x86_64.h), [generic](../../../core/personalities/abi/linux/include/linux_syscall_numbers_generic.h), [ARM32](../../../core/personalities/abi/linux/include/linux_syscall_numbers_arm32.h). Dash = no registration for that ABI in the snapshot (not a statement about upstream availability). A registered call can still reject arguments, be a limited approximation, or return an error. The table is alphabetically sorted by dispatch name, not by semantic equivalence; aliases such as mmap2 and mmap are separate. ARM private numbers are the caller-visible values, not internal table slots 450/451.

| Dispatch name | x86_64 | ARM64 | RV64 | ARM32 EABI | Handler(s) |
|---|---:|---:|---:|---:|---|
| `access` | 21 | — | — | 33 | `linux_sys_access` |
| `arch_prctl` | 158 | — | — | — | `linux_sys_arch_prctl` |
| `brk` | 12 | 214 | 214 | 45 | `linux_sys_brk` |
| `cacheflush` | — | — | — | 0xF0002 | `linux_sys_code_is_published` |
| `chdir` | 80 | 49 | 49 | 12 | `linux_sys_chdir` |
| `clock_gettime` | 228 | 113 | 113 | 263 | `linux_sys_clock_gettime` |
| `clock_gettime64` | — | — | — | 403 | `linux_sys_clock_gettime` |
| `clock_nanosleep` | 230 | 115 | 115 | 265 | `linux_sys_clock_nanosleep` |
| `clock_nanosleep_time64` | — | — | — | 407 | `linux_sys_clock_nanosleep` |
| `clone` | 56 | 220 | 220 | 120 | `linux_sys_clone` |
| `close` | 3 | 57 | 57 | 6 | `linux_sys_close` |
| `dup` | 32 | 23 | 23 | 41 | `linux_sys_dup` |
| `dup2` | 33 | — | — | 63 | `linux_sys_dup2` |
| `dup3` | 292 | 24 | 24 | 358 | `linux_sys_dup3` |
| `epoll_create` | 213 | — | — | 250 | `linux_sys_epoll_create` |
| `epoll_create1` | 291 | 20 | 20 | 357 | `linux_sys_epoll_create1` |
| `epoll_ctl` | 233 | 21 | 21 | 251 | `linux_sys_epoll_ctl` |
| `epoll_pwait` | 281 | 22 | 22 | 346 | `linux_sys_epoll_pwait` |
| `epoll_wait` | 232 | — | — | 252 | `linux_sys_epoll_wait` |
| `eventfd` | 284 | — | — | 351 | `linux_sys_eventfd` |
| `eventfd2` | 290 | 19 | 19 | 356 | `linux_sys_eventfd2` |
| `execve` | 59 | 221 | 221 | 11 | `linux_sys_execve` |
| `exit` | 60 | 93 | 93 | 1 | `linux_sys_exit` |
| `exit_group` | 231 | 94 | 94 | 248 | `linux_sys_exit_group` |
| `faccessat` | 269 | 48 | 48 | 334 | `linux_sys_faccessat` |
| `fcntl` | 72 | 25 | 25 | — | `linux_sys_fcntl` |
| `fcntl64` | — | — | — | 221 | `linux_sys_fcntl` |
| `fork` | 57 | — | — | 2 | `linux_sys_fork` |
| `fstat` | 5 | 80 | 80 | — | `linux_sys_fstat` |
| `fstat64` | — | — | — | 197 | `linux_sys_fstat` |
| `fstatat64` | — | — | — | 327 | `linux_sys_newfstatat` |
| `futex` | 202 | 98 | 98 | 240 | `linux_sys_futex` |
| `futex_time64` | — | — | — | 422 | `linux_sys_futex` |
| `getcwd` | 79 | — | — | 183 | `linux_sys_getcwd` |
| `getpgid` | 121 | 155 | 155 | 132 | `linux_sys_getpgid` |
| `getpgrp` | 111 | — | — | 65 | `linux_sys_getpgrp` |
| `getpid` | 39 | 172 | 172 | 20 | `linux_sys_getpid` |
| `getppid` | 110 | 173 | 173 | 64 | `linux_sys_getppid` |
| `getrandom` | 318 | 278 | 278 | 384 | `linux_sys_getrandom` |
| `getsid` | 124 | 156 | 156 | 147 | `linux_sys_getsid` |
| `gettid` | 186 | 178 | 178 | 224 | `linux_sys_gettid` |
| `ioctl` | 16 | 29 | 29 | 54 | `linux_sys_ioctl` |
| `kill` | 62 | 129 | 129 | 37 | `linux_sys_kill` |
| `lstat` | 6 | — | — | — | `linux_sys_lstat` |
| `lstat64` | — | — | — | 196 | `linux_sys_lstat` |
| `madvise` | 28 | 233 | 233 | 220 | `linux_sys_madvise` |
| `mmap` | 9 | 222 | 222 | — | `linux_sys_mmap` |
| `mmap2` | — | — | — | 192 | `linux_sys_mmap` |
| `mprotect` | 10 | 226 | 226 | 125 | `linux_sys_mprotect` |
| `munmap` | 11 | 215 | 215 | 91 | `linux_sys_munmap` |
| `nanosleep` | 35 | 101 | 101 | 162 | `linux_sys_nanosleep` |
| `newfstatat` | 262 | 79 | 79 | — | `linux_sys_newfstatat` |
| `open` | 2 | — | — | 5 | `linux_sys_open` |
| `openat` | 257 | 56 | 56 | 322 | `linux_sys_openat` |
| `pause` | 34 | — | — | 29 | `linux_sys_pause` |
| `pipe` | 22 | — | — | 42 | `linux_sys_pipe` |
| `pipe2` | 293 | 59 | 59 | 359 | `linux_sys_pipe2` |
| `poll` | 7 | — | — | 168 | `linux_sys_poll` |
| `ppoll` | 271 | 73 | 73 | 336 | `linux_sys_ppoll` |
| `ppoll_time64` | — | — | — | 414 | `linux_sys_ppoll` |
| `prlimit64` | 302 | 261 | 261 | 369 | `linux_sys_prlimit64` |
| `read` | 0 | 63 | 63 | 3 | `linux_sys_read` |
| `readlink` | 89 | — | — | 85 | `linux_sys_readlink` |
| `readlinkat` | 267 | 78 | 78 | 332 | `linux_sys_readlinkat` |
| `riscv_flush_icache` | — | — | 259 | — | `linux_sys_code_is_published` |
| `rt_sigaction` | 13 | 134 | 134 | 174 | `linux_sys_rt_sigaction` |
| `rt_sigpending` | 127 | 136 | 136 | 176 | `linux_sys_rt_sigpending` |
| `rt_sigprocmask` | 14 | 135 | 135 | 175 | `linux_sys_rt_sigprocmask` |
| `rt_sigqueueinfo` | 129 | 138 | 138 | 178 | `linux_sys_rt_sigqueueinfo` |
| `rt_sigreturn` | 15 | 139 | 139 | 173 | `linux_sys_rt_sigreturn` |
| `rt_sigsuspend` | 130 | 133 | 133 | 179 | `linux_sys_rt_sigsuspend` |
| `rt_sigtimedwait` | 128 | 137 | 137 | 177 | `linux_sys_rt_sigtimedwait` |
| `rt_sigtimedwait_time64` | — | — | — | 421 | `linux_sys_rt_sigtimedwait` |
| `sched_get_priority_max` | 146 | 125 | 125 | 159 | `linux_sys_sched_get_priority_max` |
| `sched_get_priority_min` | 147 | 126 | 126 | 160 | `linux_sys_sched_get_priority_min` |
| `sched_getaffinity` | 204 | 123 | 123 | 242 | `linux_sys_sched_getaffinity` |
| `sched_getparam` | 143 | 121 | 121 | 155 | `linux_sys_sched_getparam` |
| `sched_getscheduler` | 145 | 120 | 120 | 157 | `linux_sys_sched_getscheduler` |
| `sched_setparam` | 142 | 118 | 118 | 154 | `linux_sys_sched_setparam` |
| `sched_setscheduler` | 144 | 119 | 119 | 156 | `linux_sys_sched_setscheduler` |
| `sched_yield` | 24 | 124 | 124 | 158 | `linux_sys_sched_yield` |
| `set_tid_address` | 218 | 96 | 96 | 256 | `linux_sys_set_tid_address` |
| `set_tls` | — | — | — | 0xF0005 | `linux_sys_set_tls` |
| `setpgid` | 109 | 154 | 154 | 57 | `linux_sys_setpgid` |
| `setsid` | 112 | 157 | 157 | 66 | `linux_sys_setsid` |
| `sigaltstack` | 131 | 132 | 132 | 186 | `linux_sys_sigaltstack` |
| `sigreturn` | — | — | — | 119 | `linux_sys_sigreturn` |
| `socketpair` | 53 | 199 | 199 | 288 | `linux_sys_socketpair` |
| `stat` | 4 | — | — | — | `linux_sys_stat` |
| `stat64` | — | — | — | 195 | `linux_sys_stat` |
| `statx` | 332 | 291 | 291 | 397 | `linux_sys_statx` |
| `tgkill` | 234 | 131 | 131 | 268 | `linux_sys_tgkill` |
| `timerfd_create` | 283 | 85 | 85 | 350 | `linux_sys_timerfd_create` |
| `timerfd_gettime` | 287 | 87 | 87 | 354 | `linux_sys_timerfd_gettime` |
| `timerfd_gettime64` | — | — | — | 410 | `linux_sys_timerfd_gettime` |
| `timerfd_settime` | 286 | 86 | 86 | 353 | `linux_sys_timerfd_settime` |
| `timerfd_settime64` | — | — | — | 411 | `linux_sys_timerfd_settime` |
| `tkill` | 200 | 130 | 130 | 238 | `linux_sys_tkill` |
| `ugetrlimit` | — | — | — | 191 | `linux_sys_ugetrlimit` |
| `uname` | 63 | 160 | 160 | 122 | `linux_sys_uname` |
| `vfork` | 58 | — | — | 190 | `linux_sys_vfork` |
| `wait4` | 61 | 260 | 260 | 114 | `linux_sys_wait4` |
| `write` | 1 | 64 | 64 | 4 | `linux_sys_write` |
| `writev` | 20 | 66 | 66 | 146 | `linux_sys_writev` |

### Known semantic gaps in registered calls

- `openat`, `statx`, `readlinkat` and friends are not a general filesystem. See [running Linux programs](../personalities/linux/running-linux-programs.md).
- `socketpair` currently calls the pipe implementation; do not count it as Unix socket or network support.
- `prlimit64` currently reports a limit when requested, but its body does not apply the new limit or validate the target PID; this is a semantic gap, not full support.
- `ioctl` is descriptor/command-specific; an entry for it does not imply arbitrary device support, Binder correctness or Linux driver compatibility.
- `clone`, `futex`, `mmap`, `madvise`, scheduling and signal calls have option/profile restrictions. Test individual flags, not just entry names.
- Unknown numbers yield the foreign ABI's unsupported-call error. Known numbers with unsupported operations must return the documented appropriate error; never use unconditional success to satisfy libc probes.

## Windows NT personality — local ABI v1

Source: [local indices](../../../core/personalities/abi/windows/include/nt_syscall_numbers.h), [dispatch](../../../core/personalities/compat/windows/windows_syscall.c), [existing NT architecture](../personalities/windows-compat-personality.md). These are Bharat-defined indices, **not Microsoft Windows build-specific system service numbers**. No unmodified Windows EXE compatibility is implied.

| Index | Name | Handler | Boundary |
|---:|---|---|---|
| 0 | `NtUnsupported` | `win_sys_unsupported` | Explicit NOT_IMPLEMENTED |
| 1 | `NtClose` | `win_sys_nt_close` | Registered; partial/host evidence |
| 2 | `NtDuplicateObject` | `win_sys_nt_duplicate_object` | Registered; partial/host evidence |
| 3 | `NtQueryObject` | `win_sys_nt_query_object` | Registered; partial/host evidence |
| 4 | `NtWaitForSingleObject` | `win_sys_nt_wait_for_single_object` | Registered; partial/host evidence |
| 5 | `NtCreateEvent` | `win_sys_nt_create_event` | Registered; partial/host evidence |
| 6 | `NtSetEvent` | `win_sys_nt_set_event` | Registered; partial/host evidence |
| 7 | `NtResetEvent` | `win_sys_nt_reset_event` | Registered; partial/host evidence |
| 8 | `NtClearEvent` | `win_sys_nt_clear_event` | Registered; partial/host evidence |
| 9 | `NtQueryInformationProcess` | `win_sys_nt_query_information_process` | Registered; partial/host evidence |
| 10 | `NtQueryInformationThread` | `win_sys_nt_query_information_thread` | Registered; partial/host evidence |
| 11 | `NtTerminateProcess` | `win_sys_nt_terminate_process` | Registered; partial/host evidence |
| 12 | `NtTerminateThread` | `win_sys_nt_terminate_thread` | Registered; partial/host evidence |
| 13 | `NtCreateThreadEx` | `win_sys_nt_create_thread_ex` | Registered; partial/host evidence |
| 14 | `NtYieldExecution` | `win_sys_nt_yield_execution` | Registered; partial/host evidence |
| 15 | `NtDelayExecution` | `win_sys_nt_delay_execution` | Registered; partial/host evidence |
| 16 | `NtWaitForAlertByThreadId` | `win_sys_nt_wait_for_alert_by_thread_id` | Registered; partial/host evidence |
| 17 | `NtAlertThreadByThreadId` | `win_sys_nt_alert_thread_by_thread_id` | Registered; partial/host evidence |
| 18 | `NtGetCurrentTeb` | `win_sys_nt_get_current_teb` | Registered; partial/host evidence |

## Android and POSIX

[Android dispatcher](../../../core/personalities/compat/android/android_syscall.c) returns the Linux table. It has no additional raw number list. Android coverage needs separate tests for Bionic, Binder transactions, shared buffers, dynamic linker, permissions, and ART. The shared table's presence alone is not Android runtime evidence.

[POSIX contract](../../../core/lib/bharatlibc/contracts/posix_subset_v1.yaml) marks the following source APIs implemented: `read`, `write`, `close`, `clock_gettime`, `nanosleep`, `getpid`, `isatty`, `malloc`, `free`, `memcpy`, `memset`, `memmove`. Some are library-only. The [Bharat backend](../../../core/lib/bharatlibc/src/backends/bharat/bharat_backend.c) supplies console/time/heap/wait primitives; a host backend test is not guest evidence. Planned contract entries include `open`, `openat`, `lseek`, `fstat`, `readdir`, `mkdir`, `unlink`, `dup`, `pipe`, `mmap`, `munmap`, `mprotect`, `brk`, `_exit`, `pthread_create`, `pthread_join`, mutex/condition APIs and TLS. See [POSIX compatibility matrix](../posix-compat-matrix.md).

## Maintaining this inventory

A future coverage generator should extract manifest records and active registrations under each target's actual preprocessor configuration, resolve public ABI numbers (including private calls), detect duplicates and unresolved macros, then join upstream pinned tables and semantic evidence. Do not derive a support percentage from this snapshot. Until that generator exists, refresh this inventory with dispatch changes and explicitly record the source revision. The roadmap defines the machine-readable coverage schema and CI rules.
