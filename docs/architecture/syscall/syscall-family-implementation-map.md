---
title: Syscall family implementation map
status: Proposed
owner: Kernel & Personalities Working Group
last_updated: 2026-12-31
tags:
  - architecture
  - syscall
  - personalities
---

# Syscall family implementation map

Use this page as the implementation companion to the [support architecture](personality-syscall-support.md), [registered-entry catalogue](personality-syscall-catalogue.md) and [delivery roadmap](../../roadmap/PERSONALITY-SYSCALL-ROADMAP.md). It answers which existing Bharat mechanisms to reuse for each Linux, Android, Windows and POSIX API family, what is missing, and what proof is needed. Source snapshot: `8543f6a4b9ca891d0839b2d22931e54319fbf2f5`.

**Read the namespaces correctly.** A native syscall number indexes the [native manifest](../../../interface/contracts/abi/native_syscalls.json). An invoke operation is a selector within syscall 6, `BH_SYS_CAPABILITY_INVOKE`, interpreted against a particular capability type and validated rights. A service opcode is an IPC protocol selector, not a syscall. A POSIX or SDK function may execute entirely in user space. The mapping below identifies reusable semantics; kernel-linked foreign handlers do not issue another userspace trap merely to reuse them. Numeric values below are existing declared interfaces, not newly allocated IDs or evidence that every target implements them.

## 1. Cross-personality family overview

| Subsystem | Linux API examples | Android target | Windows NT target (by name) | POSIX source API | Bharat Native foundation |
|---|---|---|---|---|---|
| Process | fork, clone3, execve, wait4, waitid | Bionic process launch, zygote prerequisites | NtCreateUserProcess, NtTerminateProcess, NtQueryInformationProcess | posix_spawn, waitpid, _exit, optional fork | Launch/image/process capabilities |
| Thread | clone, gettid, set_tid_address, exit | Bionic pthread and TLS | NtCreateThreadEx, NtTerminateThread, NtQueryInformationThread | pthread_create, pthread_join, pthread_exit | Native user threads, TLS, waits |
| Memory | mmap, mprotect, munmap, mremap, brk | ELF linker, JIT policy, private mappings | NtAllocateVirtualMemory, NtProtectVirtualMemory, NtFreeVirtualMemory, NtQueryVirtualMemory | mmap, munmap, mprotect, malloc/free | VM region and page operations |
| Shared memory | memfd_create, ftruncate, shared mmap | memfd/ashmem adapter, graphics buffers | NtCreateSection, NtMapViewOfSection, NtUnmapViewOfSection | shm_open, shm_unlink, shared mmap | Shared memory capability, HMEM when appropriate |
| Scheduling | sched_getaffinity, sched_setaffinity, sched_setscheduler, sched_getattr | Bionic scheduling, app policy | NtSetInformationThread, NtQueryInformationThread | pthread_setschedparam, sched_setscheduler, sched_yield; nonportable affinity extensions separate | Per-core GP/RT/MIX scheduler, authorized affinity and time budgets |
| Synchronization | futex, futex_waitv, set_robust_list | Bionic mutex/condition/robust locks | NtCreateEvent, NtWaitForSingleObject, NtWaitForMultipleObjects, NtCreateSemaphore, NtCreateMutant | pthread_mutex, pthread_cond, sem_wait, sem_post families | Atomic fast path, wait sources, PI lock operations |
| Time | clock_gettime, clock_getres, nanosleep, timerfd, timer_create | Bionic clocks, alarm service integration | NtQueryPerformanceCounter, NtQuerySystemTime, NtDelayExecution, NtCreateTimer | clock_gettime, clock_nanosleep, timer_settime | Monotonic clock, deadline waits, future wall-clock service |
| Signals / cancellation | rt_sigaction, rt_sigprocmask, tgkill, signalfd4 | ART/Bionic signal frames | NT alerts, APC and exceptions (distinct semantics) | sigaction, pthread_sigmask, sigwait, kill | Generic thread notice and process control; personality-specific state |
| File I/O | openat, read, write, close, lseek, dup3 | Bionic files and descriptor passing | NtCreateFile, NtReadFile, NtWriteFile, NtClose | open, read, write, close, lseek, dup | Authenticated filesystem/stream service |
| Filesystem / metadata | statx, mkdirat, getdents64, renameat2, fsync | Package files, per-app namespace | NtQueryDirectoryFile, NtQueryInformationFile, NtSetInformationFile | stat, mkdir, readdir, rename, fsync | VFS, RAMFS and storage service |
| Networking | socket, bind, connect, listen, accept4, sendmsg | Bionic sockets, permission/netd adapter | Winsock runtime; required NT device adapter | socket, bind, connect, accept, sendmsg; getaddrinfo via library/service | Network data-plane service, control plane, NIC driver |
| Async I/O | epoll, eventfd2, poll, io_uring (later) | Looper, event delivery | NtCreateIoCompletion, NtRemoveIoCompletion, NtCancelIoFileEx | poll, select, aio subset | Wait sources and bounded completion queues |
| Security | seccomp, prctl, capget/capset, getrandom | UID sandbox, permissions, policy adapter | NtOpenProcessToken, NtQueryInformationToken, NtAccessCheck | uid/gid, limits, access checks | Capabilities, limits, entropy and fault domains |
| Device I/O / IPC | ioctl, mmap, sendmsg/recvmsg | Binder, device HAL, display/audio/sensor protocols | NtDeviceIoControlFile, NtCreatePort/NtAlpc* (later) | ioctl (where provided), shared memory, message queues | Device service, DMA/IOMMU, HMEM buffers and endpoint IPC |

The calls above are target examples, including unregistered ones. A Linux handle or NT HANDLE must never be treated as a raw Bharat capability ID. A Windows target by name is not a Windows syscall ordinal. Android shares the Linux number space and adds protocols. POSIX has no separate raw syscall number space.

## 2. Existing Native entry points, missing work and acceptance

Numbers in parentheses below are **raw native syscall IDs**. The notation `invoke: NAME (n)` means **operation selector n carried through raw syscall 6**. Selectors in different object namespaces can overlap. All names and numbers are drawn from the checked-in manifest, [launch/process/device operation header](../../../interface/include/bharat/uapi/bootstrap/service_launch.h) and [VM operation header](../../../interface/include/bharat/uapi/system/vmm.h).

| Family | Existing declared native path | Work needed / ownership | Minimum evidence |
|---|---|---|---|
| Process | invoke: BH_BOOTSTRAP_OP_CREATE_EXECUTABLE (49), BH_PROCESS_OP_OFFER_EXECUTABLE (50), BH_BOOTSTRAP_OP_START_EXECUTABLE (51); BH_PROCESS_OP_START (4), QUERY_EXIT (44), REAP (6), EXIT (43) | Launcher grants sources; personality owns fork/exec/parent semantics. File-backed exec and dynamic loader depend on VFS; no automatic inheritance of native authority. | Eager/COW where available, transactional exec, invalid executable rights, last-thread exit, quotas; native launcher and Linux shell pipeline. |
| Threads | BH_SYS_THREAD_CREATE (1), BH_SYS_THREAD_DESTROY (2), BH_SYS_THREAD_EXIT (23); invoke: BH_PROCESS_OP_START_THREAD (28), HAS_THREAD (29), WAIT_THREAD (30), SET_THREAD_POINTER (33); SDK bh_thread_run/join/exit | Use native user-thread lifecycle; validate foreign stack, TLS, flags, robust lists and thread ID lifetime. | Join, cancellation, TLS and resource exhaustion; no use-after-free after exit/migration. |
| VM | BH_SYS_VMM_MAP_PAGE (4), BH_SYS_VMM_UNMAP_PAGE (5); invoke: BH_VM_OP_CREATE/DESTROY/MAP/UNMAP/PROTECT/QUERY (1–6), BH_VM_OP_PROCESS_MAP/UNMAP/PROTECT/QUERY (17–20), BH_VM_OP_PROCESS_RESERVE (25) | VM core owns protection; personality translates flags and ABI layouts; VFS supplies file-backed mappings. MPU refuses unsupported address-space behavior; no demand-page assumption on RT. | Private/shared mapping, bad permissions, W^X policy, cross-core invalidation, OOM rollback, profile refusal. |
| Shared memory | BH_SYS_MEM_ALLOC_CLASS (16); VM process map/unmap; BH_SYS_HMEM_CREATE/DESTROY/QUERY/MAP_CPU/UNMAP_CPU/SYNC_FOR_CPU/SYNC_FOR_DEVICE (70–76, experimental) | Plain coherent CPU sharing need not use HMEM; use HMEM for heterogeneous domains when supported. Need memfd/section object lifetime, resize/seal policy, DMA fences and revocation where applicable. | Rights reduction, last-reference cleanup, peer exit, noncoherent buffer visibility on hardware, no unauthorized DMA. |
| Scheduling | BH_SYS_SCHED_YIELD (3), BH_SYS_SCHED_SLEEP (11), BH_SYS_SCHED_SET_PRIORITY (12), BH_SYS_SCHED_SET_AFFINITY (13); invoke: BH_PROCESS_OP_SET_BUDGET (54), END_PERIOD (55) | Scheduler owns placement; adapters must translate priority ranges and policies without exceeding admitted budget or affinity. No undocumented support for SCHED_DEADLINE. | Authorized and denied changes, online mask, RT deadline and budget behavior, same-core/cross-core regression tests. |
| Synchronization | invoke: BH_PROCESS_OP_WAIT_WORD (31), WAKE_WORD (32), LOCK_WORD (56), UNLOCK_WORD (57); SDK bh_thread_wait/wake | Common wait engine with separate foreign semantics. Handle futex flags, owner exit, timeouts, PI chain, multiple-object waits and robust recovery. | Uncontended fast path, no lost wake, contention, bounded inversion, owner termination, timeout/migration; ordinary locks unchanged. |
| Time | BH_SYS_TIME_GET (24), BH_SYS_SCHED_SLEEP (11); native time contract defines monotonic and realtime IDs (availability must be checked) | Monotonic timing and hardware-dependent resolution; wall-clock discipline and portable timers need service/adapter work. No RT bound inferred from nanosecond units. | Monotonic across cores, rollover/overflow, absolute/relative waits, clock_getres truth, timer cancellation, wall-clock adjustment independence. |
| Signals / notices | BH_SYS_THREAD_EXIT (23), invoke: BH_PROCESS_OP_TERMINATE (7), NOTIFY_EXIT (47); internal thread_notify mechanism (ADR-053) | Linux signals, Android runtime signal frames, NT alerts/APCs differ. No generic public native signal syscall implied. | Invalid register restore denied; signal masks, timeout/restart, exit cleanup and remote notice stress. |
| File I/O | BH_SYS_READ (20), BH_SYS_WRITE (21); BH_SYS_ENDPOINT_CALL (25); filesystem protocol FS_IPC_OP_OPEN/READ/WRITE/CLOSE/LSEEK (1–5, service-local) | Raw read/write registration does not implement a general file descriptor layer. Complete real VFS authority service, descriptor semantics and SDK/foreign adapters. | File read/write/seek/close through real service, short I/O, invalid/stale handles, copy faults, pipe EOF and rights checks. |
| Filesystem | BH_SYS_ENDPOINT_CREATE/SEND/RECEIVE (7–9), BH_SYS_ENDPOINT_CALL (25), filesystem service protocol above | VFS owns names, per-grant roots and metadata; storage service owns persistence. Add metadata/namespace operations after contract review; no kernel path-policy syscall. | Directory traversal restricted, create/rename/unlink, concurrent lookup, fstat/readdir, crash and persistence tests appropriate to backend. |
| Networking | Endpoint operations (7–9, 25), HMEM only where appropriate | netmgr interface/address/route control is not a sockets data plane. Add capability-backed remote socket endpoint/FD adapter for TCP/UDP and Unix-domain semantics; DNS belongs to library/service. | Real loopback and NIC client/server, bind permission, backlog/flow control, descriptor transfer and cancellation. |
| Async I/O | Endpoint call (25), wait-word operations (31/32 via invoke), common internal wait sources | Build bounded completion objects and lifecycle per service/personality; no dedicated io_uring or public generic completion syscall assumed. | No lost completion, cancel vs complete race, queue full, process teardown, p95/p99 under contention. |
| Security | BH_SYS_CAPABILITY_INVOKE (6), BH_SYS_CAPABILITY_DELEGATE (10), BH_SYS_FAULT_DOMAIN_CREATE/DESTROY/ATTACH (17–19), BH_SYS_GET_SUBSYSTEM_CAPS (22); invoke: BH_PROCESS_OP_SET_MEMORY_LIMIT (23), SET_OBJECT_LIMITS (26), BH_CAP_OP_SAME_OBJECT (58) | Translate foreign identity/token and permission decisions into explicit grants; do not manufacture privileges. Entropy and seccomp policy require specific implementation and tests. | Denied, stale/revoked, forged type, bad address, quota and cross-family isolation; deterministic errno/NTSTATUS. |
| Device I/O / IPC | BH_SYS_ENDPOINT_CREATE/SEND/RECEIVE (7–9), CALL (25); invoke: BH_BOOTSTRAP_OP_QUERY_DEVICE (37), BH_DEVICE_OP_NOTIFY_INTERRUPT (48); VM and HMEM paths | devmgr manages lifecycle; class-specific drivers own typed operations, IRQ and DMA. Binder/NT device adapter maps commands and descriptor rights; generic ioctl cannot forward arbitrary commands or physical addresses. | Authenticated request, wrong command/rights, hot-unplug, IRQ routing, DMA bounds, revoke/reset, actual device backend and hardware isolation. |

## 3. Examples of how requests should travel

### A. Linux file read / POSIX read / Windows NtReadFile

1. Resolve the caller's FD or HANDLE in that personality or library, with read authority.
2. Dispatch to the common authorized filesystem/stream service using its protocol and endpoint.
3. Validate lengths, user buffers and cancellation; return actual progress with Linux errno, POSIX errno or NTSTATUS/result appropriate to the contract.

The native SDK should use the same service, not emulate Linux first. **Current gap:** the [BharatLibC native backend](../../../core/lib/bharatlibc/src/backends/bharat/bharat_backend.c) supports console output, but its native read and close functions return ENOSYS. The [filesystem header](../../../core/services/system/filesystem/fs_service.h) declares a bounded protocol; the maturity registry records incomplete runtime integration. It is not yet evidence of generic files for any personality.

### B. Linux futex / POSIX pthread mutex / NT wait object

Use user-space atomic paths for supported uncontended locks, then common waiting and scheduler mechanisms for blocking. Priority inheritance is a policy-aware synchronization feature, not a reason to duplicate the scheduler. Linux FUTEX_PI and NT event/mutant semantics need their own adapter validation; they are not interchangeable. Hard-RT tests must measure contention and budget effects, while preserving GP throughput.

### C. Android Binder / Linux ioctl / NT device control

The adapter resolves an authorized device/IPC object, validates the specific command and buffer layout and routes to the relevant driver/service. A data buffer can use shared memory or HMEM with explicit rights and synchronization, rather than copying a payload per operation when the hardware permits. A request must not bypass IOMMU or ownership restrictions. The [devmgr protocol](../../../interface/include/bharat/uapi/devmgr/contract.h) covers device lifecycle; it is not a universal hardware ioctl or proof that real accelerators execute.

## 4. Engineering rules for code agents

- First locate the manifest, existing invoke/service operation, SDK wrapper and actual production backend; do not design a new syscall from a foreign name.
- Label each row of a future coverage report as declared/registered, semantic subset, host evidence, guest evidence or hardware evidence using the [roadmap evidence model](../../roadmap/PERSONALITY-SYSCALL-ROADMAP.md). Record exclusions and unsupported flags separately.
- Test positive semantics, negative rights, malformed arguments, teardown and concurrent use. For cross-core changes run the required SMP gate. On MPU/MMU-Lite, turn unsupported memory or compatibility features into explicit errors rather than bypassing protection.
- Use [native process/thread SDK](../../../core/lib/include/thread_user.h) and common mechanisms; coordinate shared kernel changes with the kernel owner. Native-only builds must remain small. Prefer native fast paths for RT/GP/MIX.
- For every proposed new public ABI number or service contract, seek design review and an ADR first; this page does not authorize additions or assign IDs.
- Compare equivalent user-visible operations with actual Linux, Bionic or a pinned NT runtime when they are runnable; retain architecture, runtime, profile, observed CPU counts, median/tail latency and proof of execution. No support claim based on a host mock or a successful syscall-table registration.

For additional source evidence see the [implementation maturity registry](../../../interface/contracts/implementation_maturity.json), [time UAPI](../../../interface/include/bharat/uapi/time/time.h), [network manager IPC operations](../../../core/services/netmgr/include/ipc_ops.h) and existing [syscall contracts](README.md).
