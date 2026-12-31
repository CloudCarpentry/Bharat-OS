---
title: Native and compatibility syscall support architecture
status: Proposed
owner: Kernel & Personalities Working Group
last_updated: 2026-12-31
tags:
  - architecture
  - syscall
  - personalities
---

# Native and compatibility syscall support architecture

This plan extends the [syscall architecture](README.md), not its ABI. It defines the scope and intended compatibility contract across Native, Linux, Android, Windows and POSIX. See the [exact current registration catalogue](personality-syscall-catalogue.md) and [delivery roadmap](../../roadmap/PERSONALITY-SYSCALL-ROADMAP.md).

![One execution core, five application interfaces](../../assets/architecture/syscall/personality-interfaces.svg)

## 1. Five interfaces, one kernel

| Interface | Compatibility level | Authority | Intended consumers |
|---|---|---|---|
| Bharat Native | Stable Bharat ABI and SDK/service protocols | Explicit capabilities, operation-specific rights | All products, including microcontrollers and deterministic RT |
| Linux | Same-ISA Linux userspace binary ABI, selected semantics | File descriptors and process IDs resolved to authorized objects | Static CLI, then shells, servers, dynamic userland |
| Android | Linux ABI plus Bionic and Android-specific service/driver protocols | Linux descriptor rules plus Android permission mapping to capabilities | NDK, native services, then ART and selected APKs |
| Windows | Bharat NT translation ABI v1 today; future version-specific adapter | HANDLE rights, access masks, capability-backed objects | NT test programs, then a compatible userspace PE/Win32 runtime |
| POSIX | Source API via BharatLibC/libposix (no separate syscall table) | SDK and service operations, explicit launcher grants | Portable C/C++, embedded/industrial apps, native shells |

A compatibility ABI is not a separate kernel or CPU emulator. Linux/Android use architecture-specific Linux numbers and layouts. Android adds Binder and other device protocols to that ABI, not another Linux kernel number space. A Windows build's raw service identifiers are not the local Bharat NT indices; pin the Windows runtime target and adapt by symbol and version. POSIX defines source-level APIs, including functions which never cross a trap.

## 2. Common execution and security

1. The architecture trap entry sanitizes registers and selects the process's configured personality. User arguments cannot select a more privileged personality.
2. Native generated metadata or the foreign table checks the entry and argument layout. Copy and validate user data, lengths, overflow, flags and pointer width.
3. Resolve FDs, PIDs, handles and device requests to authorized capabilities or documented personality-owned objects. Never accept a number as proof of authority.
4. Use the kernel's scheduling, VM, wait, IPC and time mechanisms. Keep Linux signal state, NT objects, Binder semantics and POSIX policies outside generic mechanisms; existing enabled personality handlers are linked into the kernel, not yet a fully isolated userland implementation.
5. Execute CPU-local calls locally where safe; otherwise route work to the owning CPU with bounded request/reply. No compatibility-layer bypass of owner-core authority, affinity or RT budgets.
6. Translate results, errors, blocking, cancellation and partial progress using the foreign ABI. Validate return frames; cleanup remains correct on thread exit, exec, revocation, timeout and CPU failure.

**Native API design rule:** add a syscall only for a reusable privileged mechanism not expressible via existing operations or efficient IPC. Ordinary file systems, socket protocol logic, Android application policy, package management, Windows registry policy and UI policy belong in services/runtime libraries. ABI changes need a reviewed ADR, generated manifest and lock validation; this proposal allocates no IDs.

## 3. Target scope by protection and use case

| Product family | Protection / execution | Native | POSIX | Linux | Android | Windows |
|---|---|---|---|---|---|---|
| Microcontroller / tiny sensor | MPU/PMP, RT | Primary | Bounded subset, no fork requirement | No | No | No |
| ECU / PLC / drone controller | MPU or MMU-Lite, RT/MIX | Primary | Bounded threads, clocks, I/O | Optional ARM32 MMU-Lite subset, not hard-RT guarantee | No by default | No |
| Edge gateway / robot | MMU-Lite or Full, MIX | Primary control path | Portable apps | Selected static/dynamic userland target | Optional on Full MMU, planned | Optional Full MMU, planned |
| Phone / TV / infotainment | Full MMU, GP/MIX | Services and UI | Portable libraries | Native-code compatibility | Bionic, Binder, ART target | Not required |
| Desktop / network appliance | Full MMU, GP/MIX | Primary | Broad source subset | Shell, network, services target | Optional | NT/PE runtime target |
| AI server / data centre | Full MMU, GP/MIX | Resource and HMEM services | Broad source subset | Dynamic apps, scalable I/O target | Optional | Optional; VM separate from personality |

These are target compositions, not shipping product claims. Linux guest evidence exists on x86_64, ARM64, RV64 and ARM32 MMU-Lite; RV32 Linux and MPU Linux are excluded. Native remains the size/performance baseline. Compatibility code/state must be removable from images that do not need it. A hard-RT product may reject demand allocation, fork, unbounded I/O or unsupported ISA state. Default-deny is mandatory even when foreign APIs expect ambient privilege.

## 4. Interface families and target mappings

For a more concrete engineering map, see [Syscall family implementation map](syscall-family-implementation-map.md): native raw IDs, capability operation selectors, SDK/service paths, missing work and acceptance tests for each family, including device I/O.

The following lists are **planned scope**, not uniform current support. The [catalogue](personality-syscall-catalogue.md) distinguishes registrations; [maturity registry](../../../interface/contracts/implementation_maturity.json) records runtime evidence. Slash-separated APIs are alternatives or related operations, not necessarily identical.

| Family | Linux syscall targets (selected named surface) | Native mechanism / service | Android additions | Windows NT targets (local adapter by name) | POSIX source targets |
|---|---|---|---|---|---|
| Process / image | clone, clone3, fork, vfork, execve, execveat, exit, exit_group, wait4, waitid, getpid, getppid, gettid, set_tid_address, pidfd_open, pidfd_send_signal | Launcher/image capabilities, thread/process lifecycle, copy/replace for eligible MMU | Bionic TLS, linker, zygote-compatible launch constraints | NtCreateUserProcess, NtCreateThreadEx, NtTerminateProcess, NtTerminateThread, NtOpenProcess, NtOpenThread, NtQueryInformationProcess/Thread | posix_spawn, waitpid, _exit, pthread_create/join, optional fork with defined authority |
| VM / shared buffers | mmap, mmap2, munmap, mprotect, brk, mremap, msync, mincore, madvise, memfd_create, ftruncate | VM authority, regions, shared HMEM, COW where enabled | memfd/ashmem compatibility, JIT W^X, graphics buffers | NtAllocateVirtualMemory, NtFreeVirtualMemory, NtProtectVirtualMemory, NtQueryVirtualMemory, NtCreateSection, NtMapViewOfSection, NtUnmapViewOfSection | mmap, munmap, mprotect, shm_open, shm_unlink, malloc/free |
| Scheduling / sync | sched_yield, sched_getaffinity, sched_setaffinity, sched_setparam, sched_getparam, sched_setscheduler, sched_getscheduler, sched_getattr, sched_setattr, futex, futex_waitv, set_robust_list, get_robust_list, rseq | Per-core scheduler, affinity, budgets, wait sources, PI lock operations | Bionic mutex/condvar/robust-list tests | NtYieldExecution, NtWaitForSingleObject, NtWaitForMultipleObjects, NtCreateEvent, NtCreateSemaphore, NtCreateMutant, NtReleaseSemaphore, NtReleaseMutant | pthread mutex/condition/rwlock, sem_wait/post, sched_yield, scheduling APIs |
| Clocks / timers | clock_gettime, clock_getres, clock_nanosleep, nanosleep, gettimeofday, timer_create/settime/gettime/delete, timerfd_create/settime/gettime, alarm, getitimer, setitimer, clock_gettime64 variants | Monotonic deadline engine, time service for realtime, RTC/NTP/PTP roadmap | Alarm/timer service integration | NtQuerySystemTime, NtQueryPerformanceCounter, NtDelayExecution, NtCreateTimer, NtSetTimer, NtCancelTimer | clock_gettime/getres, nanosleep, clock_nanosleep, timer APIs |
| Signals / lifecycle | rt_sigaction, rt_sigprocmask, rt_sigreturn, rt_sigpending, rt_sigtimedwait, rt_sigsuspend, rt_sigqueueinfo, sigaltstack, kill, tkill, tgkill, signalfd4, setpgid, getsid, setsid | Generic thread notice, wait cancellation, process control | Signal-frame Bionic/ART conformance | NtAlertThread, NtAlertThreadByThreadId, NtTestAlert, APC/exception support (not Linux signals) | sigaction, sigprocmask, pthread_sigmask, sigwait, kill, raise |
| File descriptors / data | read, write, readv, writev, pread64, pwrite64, openat, openat2, close, lseek, dup, dup2, dup3, fcntl, ioctl, pipe2, fsync, fdatasync | File service handles, authenticated IPC, streams | Descriptor passing, device IOCTL allowlists | NtCreateFile, NtOpenFile, NtReadFile, NtWriteFile, NtFlushBuffersFile, NtDeviceIoControlFile, NtClose, NtDuplicateObject | open/read/write/close/lseek, pread/pwrite, dup, pipe, fcntl |
| Filesystem / metadata | fstat, newfstatat, statx, getdents64, mkdirat, unlinkat, renameat2, readlinkat, symlinkat, linkat, faccessat2, statfs, fstatfs, chmod/fchmodat, chdir, getcwd, truncate | VFS/storage service, bounded path resolution, per-grant roots | /proc, /dev and package filesystem views | NtQueryInformationFile, NtSetInformationFile, NtQueryDirectoryFile, NtQueryVolumeInformationFile | stat/fstat, readdir, mkdir, unlink, rename, access, chmod |
| Event / async | poll, ppoll, select, pselect6, epoll_create1, epoll_ctl, epoll_wait, epoll_pwait2, eventfd2, io_uring_setup/enter/register (later) | Wait sources, bounded completion queues, IPC, cancellation | Looper/event integration | NtCreateIoCompletion, NtSetIoCompletion, NtRemoveIoCompletion, NtCancelIoFileEx | poll/select, aio subset after service support |
| Networking | socket, socketpair, bind, listen, accept4, connect, shutdown, sendto, recvfrom, sendmsg, recvmsg, getsockname, getpeername, getsockopt, setsockopt | Network service/socket objects; reject direct NIC authority | Network permissions, netd integration | Winsock runtime over network service; NT device adapter where needed | socket APIs, getaddrinfo (library/service) |
| Identity / security | getuid/geteuid/getgid/getegid, getgroups, setuid/setgid, capget/capset, prctl, seccomp, getrandom, umask, getrlimit/prlimit64 | Explicit capability grants, resource limits, entropy service, sandbox policy | App UID mapping, permissions, SELinux/seccomp compatibility gap | NtOpenProcessToken, NtQueryInformationToken, NtAdjustPrivilegesToken, NtAccessCheck | identity/query APIs, limits, permissions restricted to grants |
| Devices / IPC | ioctl, mmap, sendmsg/recvmsg; SysV shm/msg/sem later if workload requires | Driver services, capabilities, DMA/IOMMU, HMEM, endpoint call | Binder protocol, shared buffers, Android HAL | NtCreatePort/NtAlpc* only after IPC semantic design; device control via services | shared memory, message queues, semaphores by profile |

### Explicitly deferred or excluded

- Raw upstream Linux kernel/module/driver ABI, kernel replacement (`kexec_load`), `init_module`, `finit_module`, `delete_module`, raw I/O (`iopl`, `ioperm`) are not required for userspace compatibility. Refuse by design unless a separately approved safe mechanism is defined.
- System-wide mount and namespace administration, `unshare`, `setns`, `bpf`, `perf_event_open`, `ptrace`, `userfaultfd`, privileged reboot and real-time clock setting require explicit threat models, authority and resource budgets. Do not silently emulate success.
- Linux binary compatibility does not equal Linux kernel-driver compatibility. Android APK execution needs a runtime and services beyond syscalls. Windows Win32/DirectX/registry compatibility needs userspace components; arbitrary Windows drivers and direct undocumented syscall numbers are not target guarantees. POSIX certification is not claimed.

## 5. Upstream ABI references and denominator

Pin a reproducible Linux baseline (proposed initial reference v6.17, matching earlier benchmarks) and also retain the version actually used in each comparison run. Generate per-architecture upstream UAPI headers from the pinned source, using its architecture-specific syscall table and generic definitions, not scraped table counts. Filter x32/compat ABIs separately, preserve ARM EABI private calls and 32-bit time64 variants; include reserved/remove/obsolete records as explicit exclusions. RV32 gets its own ABI audit before enabling. Suggested sources:

- [Linux v6.17 source](https://github.com/torvalds/linux/tree/v6.17), [x86 table](https://github.com/torvalds/linux/blob/v6.17/arch/x86/entry/syscalls/syscall_64.tbl), [Linux syscalls(2)](https://man7.org/linux/man-pages/man2/syscalls.2.html).
- [AOSP Bionic source](https://android.googlesource.com/platform/bionic/), [example Bionic syscall stub specification (Android 11 tag)](https://android.googlesource.com/platform/bionic/+/android-11.0.0_r1/libc/SYSCALLS.TXT), [Binder overview](https://source.android.com/docs/core/architecture/ipc/binder-overview). Select and pin an actual Android API/NDK revision before claiming coverage.
- [Microsoft native system service documentation](https://learn.microsoft.com/en-us/windows-hardware/drivers/kernel/libraries-and-headers): use documented semantic requirements and a pinned runtime ABI; never assume a universal NT numeric table.
- [POSIX.1-2024 / Issue 8](https://pubs.opengroup.org/onlinepubs/9799919799/): choose a feature subset and report optional/unsupported functions separately; no certification claim.

The coverage denominator must be the declared target set, not every number in a table. Record both raw registration and semantic conformance against that set; don't count multiple syscall aliases as multiple completed features. See the roadmap for the reporting schema.
