---
title: Bharat-OS Syscall & Multi-Personality Architecture
status: Active
owner: Kernel & Personalities Working Group
last_updated: 2026-12-28
tags:
  - architecture
  - syscall
  - abi
  - capabilities
  - personalities
  - hmem
see_also:
  - syscall-abi-contract.md
  - syscall-abi-boundary.md
  - syscall-capability-enforcement.md
  - arch-register-abi.md
  - arch-syscall-abi-matrix.md
  - ../kernel/buec-unified-execution-core.md
  - ../kernel/multi-arch-linux-comparison.md
  - ../personalities/README.md
---

# Bharat-OS Syscall & Multi-Personality Architecture

For the exact registered syscall IDs across Native, Linux, Android, Windows and the POSIX API subset, see the [personality syscall catalogue](personality-syscall-catalogue.md). The [support architecture](personality-syscall-support.md) defines target families, mappings and exclusions, and the [delivery roadmap](../../roadmap/PERSONALITY-SYSCALL-ROADMAP.md) tracks proposed work packages.

This document is the canonical overview of how **Native, Linux, Android, and Windows** userland programs enter the Bharat-OS kernel, how capability validation and multicore execution work across all five supported architectures (`x86_64`, `ARM64`, `ARM32`, `RISC-V 64`, `RISC-V 32`), what is implemented today versus partial/mock/experimental, and the prioritized `BH-SYS-*` hardening roadmap.

> **Evidence Honesty Notice**: Status notes below reflect direct inspection of `interface/contracts/abi/native_syscalls.json`, `core/personalities/`, and `core/kernel/`. "Implemented" means handler code exists for the mechanism; it does not imply complete production or physical-hardware qualification. Authoritative subsystem maturity remains governed by [`interface/contracts/implementation_maturity.json`](../../../interface/contracts/implementation_maturity.json).

---

## 1. How Bharat-OS Actually Works

Linux, Android, and Windows applications do **not** run their own independent schedulers or memory managers. Every personality is a thin ABI translation layer over the **Bharat Unified Execution Core**. Improving scheduling, synchronization, interrupt latency, or memory management in the core kernel benefits all four personalities simultaneously.

![Bharat-OS Unified Syscall and Execution Core Architecture](../../assets/architecture/syscall/syscall-unified-architecture.svg)

### End-to-End Syscall Execution Sequence

```mermaid
sequenceDiagram
  autonumber
  participant App as Userland Program (Native / Linux / Android / Windows)
  participant Entry as CPU Trap Entry (SYSCALL / SVC / ECALL)
  participant Gate as Common Syscall Gate
  participant ABI as Personality Dispatcher
  participant Core as Bharat Unified Execution Core

  App->>Entry: Invoke syscall (number + register args)
  Entry->>Gate: Save user frame & enter kernel
  Gate->>Gate: Identify personality, validate range & profile policy
  Gate->>Gate: Enforce manifest capability & usercopy preconditions
  alt Invalid number, profile denied, or missing rights
    Gate-->>App: Fail closed (Native / Linux / NT error)
  else Authorized
    Gate->>ABI: Dispatch to personality handler
    alt Path B/C (CPU-local or cached capability)
      ABI->>Core: Execute on current CPU (no home-CPU hop)
    else Path D (Owner-controlled state mutation)
      ABI->>Core: Route via owner-core uRPC or return to home CPU
    end
    Core-->>ABI: Deterministic result
    ABI->>Gate: Fault-safe usercopy out (rollback on fault)
    Gate-->>App: Restore user frame & return status
  end
```

**Canonical Sources**:
- [Bharat Unified Execution Core Architecture](../kernel/buec-unified-execution-core.md)
- [Native Syscall ABI Manifest](../../../interface/contracts/abi/native_syscalls.json)
- [Syscall ABI Contract](syscall-abi-contract.md) & [Syscall Capability Enforcement](syscall-capability-enforcement.md)

---

## 2. Syscall Surface Summary

| Syscall Table | Registered Entries | Notes |
|---|---:|---|
| **Native ABI** (`native_syscalls.json`) | **33** | 26 stable ABI entries (`0–25`) + 7 experimental HMEM entries (`70–76`) |
| **Linux `x86_64`** | **79** | Registered compatibility entries (not all fully qualified) |
| **Linux `ARM64` / `RISC-V` generic** | **63** | Architecture-dependent applicability |
| **Linux `ARM32`** | **87** | Includes legacy and `time64` variants |
| **Android** | Reuses Linux | Shares Linux syscall table (`personality_android_get_table()`) + Binder extensions |
| **Windows (NT subset)** | **18** | 18 named NT operation entries + unsupported-operation fallback |

---

## 3. Complete Native Syscall Inventory

### 3.1 Core Native System Calls (`0–25`)

> **Important**: `native_syscalls.json` marks 26 entries as ABI-stable (interface stability), which does **not** mean every backend is fully implemented or production-qualified.

| # | Syscall | Purpose | Current Observation |
|---:|---|---|---|
| `0` | `NOP` | Minimal kernel entry | Implemented |
| `1` | `THREAD_CREATE` | Thread creation | Legacy handler returns unsupported (use `CAPABILITY_INVOKE` `START_THREAD`) |
| `2` | `THREAD_DESTROY` | Thread destruction | Handler implemented |
| `3` | `SCHED_YIELD` | Voluntary CPU surrender | Implemented |
| `4` | `VMM_MAP_PAGE` | Capability-authorized memory mapping | Handler present; needs focused audit |
| `5` | `VMM_UNMAP_PAGE` | Authorized memory unmapping | Handler present |
| `6` | `CAPABILITY_INVOKE` | Invoke operation on a capability object | Major working facility |
| `7` | `ENDPOINT_CREATE` | Create an IPC endpoint | Implemented |
| `8` | `ENDPOINT_SEND` | Send an IPC message | Implemented |
| `9` | `ENDPOINT_RECEIVE` | Receive an IPC message | Implemented (authenticated envelope) |
| `10` | `CAP_DELEGATE` | Derive/attenuate capability rights | Implemented |
| `11` | `SCHED_SLEEP` | Sleep without busy waiting | Implemented |
| `12` | `SCHED_SET_PRIORITY` | Set thread priority | Handler implemented |
| `13` | `SCHED_SET_AFFINITY` | Restrict thread CPU placement | Handler implemented |
| `14` | `INTENT_SET` | Declare execution requirements | Backend returns unsupported |
| `15` | `INTENT_GET` | Query execution requirements | Backend returns unsupported |
| `16` | `MEM_ALLOC_CLASS` | Allocate specialized memory | Simulated backend (returns mock handle) |
| `17` | `FAULT_DOMAIN_CREATE` | Create fault domain | Mock implementation |
| `18` | `FAULT_DOMAIN_DESTROY` | Destroy fault domain | Incomplete |
| `19` | `FAULT_DOMAIN_ATTACH` | Associate thread with fault domain | Incomplete |
| `20` | `READ` | Read operation | Returns unsupported |
| `21` | `WRITE` | Write operation | Console output only |
| `22` | `GET_SUBSYSTEM_CAPS` | Discover subsystem capabilities | Returns unsupported |
| `23` | `THREAD_EXIT` | End current thread | Implemented |
| `24` | `TIME_GET` | Monotonic clock | Implemented |
| `25` | `ENDPOINT_CALL` | Combined request/reply IPC | Implemented (bounded payload copy) |

### 3.2 Experimental HMEM System Calls (`70–76`)

| # | Syscall | Purpose |
|---:|---|---|
| `70` | `HMEM_CREATE` | Create heterogeneous memory object |
| `71` | `HMEM_DESTROY` | Destroy memory object |
| `72` | `HMEM_QUERY` | Inspect memory properties |
| `73` | `HMEM_MAP_CPU` | Map memory for CPU access |
| `74` | `HMEM_UNMAP_CPU` | Remove CPU mapping |
| `75` | `HMEM_SYNC_FOR_CPU` | Synchronize memory before CPU access |
| `76` | `HMEM_SYNC_FOR_DEVICE` | Synchronize memory before device access |

These have substantive non-MPU implementation paths (`core/kernel/src/mm/hmem.c`) and remain experimental; MPU-only configurations fail closed.

---

## 4. `CAPABILITY_INVOKE` (Syscall #6)

`CAPABILITY_INVOKE` is the central object-oriented mechanism of Bharat-OS. Rather than adding hundreds of ambient top-level syscalls, applications present an unforgeable capability handle plus an operation number and bounded arguments.

![CAPABILITY_INVOKE Object Dispatcher](../../assets/architecture/syscall/syscall-capability-invoke.svg)

### Capability Invocation & Fault-Safe Rollback Sequence

```mermaid
sequenceDiagram
  autonumber
  participant Caller as Userland Caller
  participant Gate as Syscall #6 Dispatcher
  participant CSpace as CSpace / Owner Table
  participant Obj as Object Handler (Process / Exec / Mem / Dev / WDT)

  Caller->>Gate: CAPABILITY_INVOKE(cap_id, op, args)
  Gate->>CSpace: Lookup cap_id (check owner, type, generation, rights)
  alt Stale generation, revoked, or insufficient rights
    CSpace-->>Gate: Deny (fail closed)
    Gate-->>Caller: BH_STATUS_ERR_PERM / INVALID
  else Valid Capability
    CSpace-->>Gate: Verified object reference + rights mask
    Gate->>Obj: Execute bounded operation(op, kernel_copy_args)
    Obj-->>Gate: Result + optional new capability
    Gate->>Caller: Fault-safe usercopy of out-parameters
    alt Usercopy fault
      Gate->>CSpace: Roll back newly minted capability / resources
      Gate-->>Caller: BH_STATUS_ERR_FAULT
    else Copy succeeded
      Gate-->>Caller: BH_STATUS_OK
    end
  end
```

### Key Operations Defined Under `CAPABILITY_INVOKE`
*(Command numbers from [`interface/include/bharat/uapi/bootstrap/service_launch.h`](../../../interface/include/bharat/uapi/bootstrap/service_launch.h), not separate syscall numbers.)*

| Op # | Operation | Domain & Role |
|---:|---|---|
| `3` | `CREATE_IMAGE` | Native program creation |
| `4` | `PROCESS_START` | Activate prepared program |
| `7` | `PROCESS_TERMINATE` | Authorized program termination |
| `9` | `PROCESS_PLACE` | CPU affinity and placement |
| `23` | `SET_MEMORY_LIMIT` | Per-process memory resource isolation |
| `24` | `QUERY_MEMORY` | Resource accounting |
| `26` | `SET_OBJECT_LIMITS` | Thread, process, and endpoint caps |
| `28` | `START_THREAD` | Start native userspace thread |
| `30` | `WAIT_THREAD` | Wait for thread termination |
| `31` | `WAIT_WORD` | Efficient word-based wait synchronization |
| `32` | `WAKE_WORD` | Efficient word-based wake synchronization |
| `33` | `SET_THREAD_POINTER` | Thread-local storage pointer |
| `34` | `TAKE_DISPLAY` | Authorized display access |
| `35` | `TAKE_INPUT_DEVICE` | Authorized input device access |
| `36` | `QUERY_SYSTEM` | System discovery |
| `37` | `QUERY_DEVICE` | Device discovery |
| `39–41` | Watchdog operations | Embedded supervision (arm, kick, query) |
| `42` | `TAKE_GPU` | GPU authority |
| `48` | `NOTIFY_INTERRUPT` | Device interrupt notification |
| `49` | `CREATE_EXECUTABLE` | Create immutable executable image |
| `50` | `OFFER_EXECUTABLE` | Authorize executable for a program |
| `51` | `START_EXECUTABLE` | Launch program from reusable executable |
| `53` | `RESERVE_OBJECTS` | Part of a CPU's reserved kernel objects for one real-time program |
| `54` | `SET_BUDGET` | How long a program may use a CPU in every period |
| `55` | `END_PERIOD` | A program's work of this period is done; its launcher reads missed deadlines, used-up budgets and, with version 2, loans to services that ran out |
| `56` | `LOCK_WORD` | Waits for a lock that says who has it, and gives that thread the priority of the caller |
| `57` | `UNLOCK_WORD` | Passes such a lock on to the waiting thread of the highest priority |
| `58` | `SAME_OBJECT` | Whether a capability that the caller was given names the same endpoint or process as one that it holds (ADR-056) |

> **Maintainability Guardrail**: The capability dispatcher must remain partitioned by object type, operation-specific rights, and bounded execution time so concentrating operations behind Syscall #6 does not erode verifiability.

---

## 5. Multicore Four-Path Syscall Execution Model

To prevent CPU 0 (or any process home CPU) from becoming a bottleneck on multicore systems, Bharat-OS organizes syscall execution into four progressive paths:

![Bharat-OS Four-Path Multicore Syscall Execution Model](../../assets/architecture/syscall/syscall-four-path-multicore.svg)

### CPU-Local Eligible Syscalls Today
- **Native (`core/personalities/native/native_syscall.c`) — 8 entries**: `NOP`, `SCHED_YIELD`, `SCHED_SLEEP`, `TIME_GET`, `ENDPOINT_SEND`, `ENDPOINT_RECEIVE`, `ENDPOINT_CALL`, and `CAPABILITY_INVOKE` (depends on specific operation & capability).
- **Linux Personality (`core/personalities/compat/linux/linux_syscall.c`) — 9 handlers**: `futex`, `sched_yield`, `nanosleep`, `clock_nanosleep`, `clock_gettime`, `getpid`, `gettid`, `rt_sigprocmask`, `rt_sigreturn` (plus unsupported syscall rejection without returning to home CPU).

---

## 6. Personality Comparison & Strengths

| Facility | Native | Linux Personality | Android Personality | Windows Personality |
|---|---|---|---|---|
| **Process creation** | Capability-based spawn | `fork` / `exec` / `clone` | Linux reuse | NT lifecycle subset |
| **Thread creation** | `START_THREAD` op | `pthread` / `clone` | Bionic interface, incomplete runtime | `NtCreateThreadEx` |
| **CPU affinity** | Native control | Query supported; setter missing | Inherits Linux limits | Incomplete |
| **IPC** | Endpoints & capabilities | Pipes, `socketpair` | Binder incomplete | Events & sync subset |
| **Synchronization** | `WAIT_WORD` / `WAKE_WORD` | `futex` | Linux `futex` reuse | `WaitOnAddress`-style |
| **Process signals** | Native lifecycle control | Signals & process groups | Linux semantics | NT termination & alerts |
| **Memory mapping** | Native memory capabilities | `mmap` / `mprotect` | Linux reuse | Incomplete |
| **HMEM** | Experimental native ABI | No direct compat API | No direct compat API | No direct compat API |
| **Fault domains** | Native mock backend | None | None | None |
| **Persistent FS** | Incomplete | Incomplete | Incomplete | Incomplete |
| **Binary execution** | Native apps | Static Linux ELFs | Android framework not ready | PE loading not implemented |
| **Small MPU devices** | Supported | Unsupported | Not suitable currently | Unsupported |

### Process Creation: Linux `fork + exec` vs. Bharat Native Explicit Spawn

![Process Creation: Linux fork+exec vs. Bharat Native Spawn](../../assets/architecture/syscall/syscall-process-spawn-vs-fork.svg)

```mermaid
sequenceDiagram
  autonumber
  participant Launcher as Native Launcher
  participant Kernel as Bharat-OS Kernel
  participant Child as New Isolated Process

  Launcher->>Kernel: CAPABILITY_INVOKE(CREATE_EXECUTABLE / OFFER_EXECUTABLE)
  Kernel-->>Launcher: Immutable executable capability
  Launcher->>Kernel: CAPABILITY_INVOKE(CREATE_IMAGE + SET_MEMORY_LIMIT + SET_OBJECT_LIMITS)
  Kernel-->>Launcher: Fresh process capability (zero inherited ambient state)
  Launcher->>Kernel: CAPABILITY_INVOKE(PROCESS_PLACE, target_cpu)
  Launcher->>Kernel: CAP_DELEGATE(exact endpoints & device rights)
  Launcher->>Kernel: CAPABILITY_INVOKE(PROCESS_START)
  Kernel->>Child: Begin execution on target CPU with explicit authority
```

---

## 7. Measured QEMU Performance Highlights (x86_64, 4 CPUs)

From [`multi-arch-linux-comparison.md`](../kernel/multi-arch-linux-comparison.md) (QEMU TCG emulation; compare within the same architecture, not as physical hardware proof):

- **Synchronization round trip (median)**: Bharat Native `26.4 µs`, Bharat Linux personality `26.4 µs`, Actual Linux `141.6 µs` (**5.36× faster**).
- **Inter-process round trip (median)**: Bharat Native IPC `109.1 µs`, Bharat Linux pipe `80.8 µs`, Actual Linux pipe `154.1 µs`.
- **Tail latency (`p99`)**: Synchronization `73.4 µs` (Native) vs. `153.7 µs` (Bharat Linux) vs. `305.4 µs` (Linux); inter-process `166.1 µs` vs. `219.1 µs` vs. `282.7 µs`.
- **Where Linux is still much faster**: `fork + exit + wait` on a 16 MiB process (`80.502 ms` on Bharat Linux eager-copy vs. `6.147 ms` on Linux COW — **13.1× slower**) and `clock_gettime` vDSO.

---

## 8. Advanced Interfaces & Implementation Gaps

### 8.1 Intent-Based Scheduling (`14: INTENT_SET`, `15: INTENT_GET`)
- **Status**: `sched_sys_intent_set()` and `sched_sys_intent_get()` currently return `K_ERR_UNSUPPORTED` (`core/kernel/src/sched/sched_thread.c`).
- **Design Rule**: Keep AI/policy decisions out of the kernel; enforce deterministic authorized contracts inside the kernel:

```mermaid
flowchart LR
  A["Application Intent<br/>(bharat_intent_t)"] --> B["Userspace Execution Planner<br/>(Policy & Admission)"]
  B --> C["Authorized Resource Contract<br/>(Capability-Checked Budgets)"]
  C --> D["Kernel Scheduler, Memory &<br/>Accelerator Mechanisms"]
```

### 8.2 Memory-Class Allocation (`16: MEM_ALLOC_CLASS`)
- **Current Problem**: `core/kernel/src/mm/mem_class.c` returns a simulated handle (`0xDEADBEEF0000 | mem_class`) without allocating usable memory.
- **Required Fix (`BH-SYS-002` / `BH-SYS-006`)**: Never return success without allocating real memory; integrate memory classes (tensor, read-only model, scratch, pinned, DMA stream, secure model, shared accelerator) as allocation policies over real memory objects and HMEM.

### 8.3 Fault-Domain Management (`17–19: FAULT_DOMAIN_*`)
- **Current Problem**: `core/kernel/src/core/fault_domain.c` is a mock returning incrementing IDs without tracking membership or containment.
- **Required Fix (`BH-SYS-007`)**: Kernel owns domain membership, authority, and fault notification; userspace Fault Manager owns restart and safe-state policy.

### 8.4 HMEM (`70–76`) & Android Binder Gap

![HMEM Heterogeneous Memory and Android Binder Integration Paths](../../assets/architecture/syscall/syscall-hmem-and-binder.svg)

- **HMEM (`core/kernel/src/mm/hmem.c`)**: Substantive per-core registry, capability rights, CPU mapping, and sync paths exist; remaining work covers real device mappings, DMA/IOMMU isolation, fences, revocation lifetime, and physical cache coherency.
- **Android Binder Gap (`BH-SYS-002` / `BH-SYS-012`)**: `core/personalities/compat/linux/linux_syscall.c` currently returns `0` for `ioctl(BINDER_WRITE_READ)` without dispatching into `core/personalities/compat/android/android_binder_dist.c`. Incomplete commands must fail closed with `-ENOSYS` / unsupported until wired through the capability-secured IPC path:

```mermaid
sequenceDiagram
  autonumber
  participant App as Android Application
  participant Ioctl as Linux/Android ioctl Handler
  participant Binder as Binder ABI Decoder (android_binder_dist.c)
  participant IPC as Capability-Secured IPC
  participant Svc as Target Android Service

  App->>Ioctl: ioctl(fd, BINDER_WRITE_READ, &bwr)
  Ioctl->>Binder: Copy-in & decode BC_TRANSACTION
  Binder->>IPC: Validate target handle & delegate capability rights
  IPC->>Svc: Deliver authenticated transaction
  Svc-->>IPC: Reply buffer + status
  IPC-->>Binder: Copy-out BR_REPLY (rollback on fault)
  Binder-->>App: Return 0 only after real transaction completes
```

- **BH-ANDROID-P1-007A hardening status**: `android_binder_dist.c` is a bounded simulated host-side Binder core. It has separate transaction and reply rings with explicit queue-full rejection, generation history across node destroy/recreate, duplicate-registration ownership checks, bounded reference counts, inline payload copy up to `ANDROID_BINDER_INLINE_PAYLOAD_MAX` (larger transfers are rejected), validation of message types, handles, rights, generations and core IDs, pending transaction/reply cancellation on node destruction, bounded observable host-side death-notification records, and diagnostic counters. Remaining gaps: there is no capability-backed cross-core IPC transport, real process death detection, thread-pool/wait-queue integration, or fd/handle transfer; caller-supplied PID/SID values are compatibility metadata and not authenticated production identity; and host tests do not demonstrate Android/AOSP compatibility.
- **BH-ANDROID-P1-007B protocol status**: `android_binder_protocol.c` adds a host-testable Binder IOCTL protocol engine on top of the hardened core. It supports 32-bit/64-bit Binder UAPI layouts (`x86_64`, `ARM64`, `RISC-V 64`, `ARM32`, `RISC-V 32`), `BINDER_VERSION`, `BINDER_WRITE_READ`, `BINDER_SET_MAX_THREADS`, `BINDER_SET_CONTEXT_MGR` and `BINDER_THREAD_EXIT`, plus the serialized `BC_TRANSACTION`, `BC_REPLY`, `BR_TRANSACTION`, `BR_REPLY` and `BR_TRANSACTION_COMPLETE` subset with bounded inline payloads, queue backpressure, copy-failure recovery, context-manager authorization, per-domain isolation and stale-handle rejection. Unsupported commands fail explicitly. The native Linux/Android `ioctl` boundary now fails closed with `-ENOSYS` instead of placeholder success; native wiring still needs trusted Android identity, per-open protocol context/domain lifecycle, real user-copy and process-death integration. Bionic `libbinder`, object tables/offsets, file-descriptor transfer, full AOSP/ART/Zygote and guest/QEMU execution remain out of scope and unverified. See [Binder protocol engine](../personalities/android/binder-protocol.md). **BH-ANDROID-P1-007C status**: the host protocol engine adds generation-checked bounded contexts (32 slots), idempotent close/destroy/process-exit cleanup, thread-specific reply ownership and thread exit (up to 8 threads per context), bounded `BR_DEAD_REPLY`/`BR_FAILED_REPLY` failure reporting, and a host-testable fd adapter for `binder`/`hwbinder`/`vndbinder` with per-open contexts, dup references, final-close cleanup and errno translation. Host synchronization uses a bounded non-blocking try-lock that returns `BUSY`; this is host serialization, not a production SMP safety claim. The native Linux Binder IOCTL boundary remains fail-closed (`-ENOSYS`) pending trusted Android identity, real user-copy, per-open fd-table lifecycle and process-death wiring.

### 8.5 Windows Personality (`core/personalities/compat/windows/windows_syscall.c`)
- Already defines 18 NT object/sync operations (`NtClose`, `NtDuplicateObject`, `NtQueryObject`, `NtCreateEvent`, `NtSetEvent`, `NtResetEvent`, `NtWaitForSingleObject`, `NtCreateThreadEx`, `NtTerminateThread`, `NtTerminateProcess`, `NtYieldExecution`, `NtDelayExecution`, `NtWaitForAlertByThreadId`, `NtAlertThreadByThreadId`, `NtGetCurrentTeb`, etc.) fitting naturally onto Bharat-OS capability handles and the shared wait engine.
- **Known Gaps**: PE32/PE32+ loading and Win32 runtime are not implemented; `NtGetCurrentTeb` metadata (`FAST | USER_WRITE`) must be verified through a full syscall-gate integration test (`BH-SYS-014`).

---

## 9. Mixed-Personality Deployment & New Syscall Policy

Different processes on the same Bharat-OS kernel can run different personalities according to product profile and launcher policy — keeping real-time control and hardware ownership **Native** while running ecosystem workloads under **Linux**, **Android**, or **Windows** personalities.

![Mixed-Personality 8-Core Robot Deployment](../../assets/architecture/syscall/syscall-mixed-personality-robot.svg)

### Policy on Adding New Native Syscalls
**Do not add hundreds of new top-level syscalls.** Reserve direct native syscall numbers only for operations requiring minimal trap latency or that cannot be safely expressed via capability objects:
- **Use Capability Object Operations (`CAPABILITY_INVOKE`)**: CPU reservations, deadline/period config, accelerator jobs, device interrupt subscription, DMA/IOMMU domain control, VM capability objects, fault-domain notifications.
- **Use Userspace Service IPC**: Secure storage, networking, filesystem, policy orchestration.
- **Use Shared Primitives**: Generic notification/wait-set object for multi-object waits; read-only fast info/time pages (`BH-SYS-011`) for vDSO-class zero-trap reads.

---

## 10. Hardening Roadmap (`BH-SYS-001`–`BH-SYS-018`) & Security Audit Checklist

| Work Package | Scope | Priority |
|---|---|---|
| `BH-SYS-001` | Audit and classify every syscall as implemented, partial, unsupported, or experimental | P0 |
| `BH-SYS-002` | Eliminate false-success responses in incomplete handlers (`MEM_ALLOC_CLASS`, `BINDER_WRITE_READ`, `FAULT_DOMAIN_*`) | P0 |
| `BH-SYS-003` | End-to-end entry → gate → handler → return integration tests for all personalities | P0 |
| `BH-SYS-004` | Audit native `VMM_MAP_PAGE` / `VMM_UNMAP_PAGE` targets and usercopy rollback | P0 |
| `BH-SYS-005` | Audit manifest capability requirements against handler-level rights checks | P0 |
| `BH-SYS-006` | Genuine memory-class allocation backed by HMEM / memory objects | P1 |
| `BH-SYS-007` | Production fault-domain kernel objects & notification delivery | P1 |
| `BH-SYS-008` | Native intent → userspace planner → deterministic kernel contract integration | P1 |
| `BH-SYS-009` | Generic notification and multiple-object wait-set mechanism | P1 |
| `BH-SYS-010` | Reduce syscall gate overhead without weakening security checks | P1 |
| `BH-SYS-011` | Native / Linux read-only fast information and time pages | P1 |
| `BH-SYS-012` | Complete Android Binder syscall integration | P1 |
| `BH-SYS-013` | Linux CPU affinity and scheduling policy compatibility | P1 |
| `BH-SYS-014` | Windows syscall metadata (`NtGetCurrentTeb`) & runtime-entry verification | P1 |
| `BH-SYS-015` | Auto-generate personality support & architecture matrices | P1 |
| `BH-SYS-016` | Unified 5-category syscall benchmark suite (raw overhead, process/thread, memory, sync/IPC, cap/HMEM) | P1 |
| `BH-SYS-017` | Accelerators, DMA buffers, fences, and asynchronous job contracts | P2 |
| `BH-SYS-018` | Virtualization capability objects and vCPU execution interface | P2 |

### Targeted Security Audit Items
1. Verify why legacy native `VMM_MAP_PAGE` / `VMM_UNMAP_PAGE` handlers reference `kernel_space`.
2. Verify newly minted capabilities are reliably rolled back if usercopy-out faults.
3. Verify every `native_syscalls.json` capability requirement matches actual handler rights checks.
4. Verify unsupported operations return exact Native, Linux, or NT error codes.
5. Verify locally cached capability lookups remain safe under concurrent cross-core revocation.
6. Verify personality cleanup callbacks have bounded execution when interrupts are disabled.

---

## 11. Six Reusable Foundations

All future syscall and personality work converges on six reusable core engines:
1. **Capability Object Engine** — Secure, generation-checked object invocation across CPUs.
2. **Unified Execution Engine** — Processes, threads, RT/GP/MIX scheduling, and CPU reservations.
3. **Unified Memory Engine** — Full MMU, MMU-Lite, MPU/PMP, HMEM, and memory classes.
4. **Unified Event Engine** — IPC, futex, word wait/wake, notifications, Binder, and NT sync.
5. **Fault & Resource Engine** — Budgets, isolation, fault domains, and supervised recovery.
6. **Accelerator Execution Platform** — CPU, GPU, NPU, DSP, FPGA, and DMA/IOMMU integration.
