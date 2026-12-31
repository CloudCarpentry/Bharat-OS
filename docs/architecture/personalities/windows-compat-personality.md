---
title: Windows / NT Compatibility Personality Architecture
status: active
owner: Personality Architecture Team
last_updated: 2026-12-27
tags:
  - docs
  - architecture
  - personalities
  - windows
  - buec
see_also:
  - README.md
  - ../kernel/buec-unified-execution-core.md
  - personality-layer.md
version: 1.0
---

# Bharat-OS Windows / NT Compatibility Personality (`BH-PT-014`)

See the [syscall catalogue](../syscall/personality-syscall-catalogue.md) for the exact local ABI v1 indices (not Microsoft system service numbers) and the [delivery roadmap](../../roadmap/PERSONALITY-SYSCALL-ROADMAP.md) for the unimplemented PE loader and runtime stages.

## Overview

The Bharat-OS Windows/NT compatibility personality provides an NT-compatible execution, handle, thread lifecycle, TEB/PEB, and synchronization boundary layered strictly on top of Bharat-OS's native microkernel mechanisms.

It is part of the [Bharat-OS Unified Execution Core (BUEC)](../kernel/buec-unified-execution-core.md) initiative: Windows programs do **not** run on a separate scheduler or process database. Every NT thread is a native Bharat-OS thread (`process/user_thread.h`), every NT `HANDLE` is capability-mediated and generation-checked, and every wait uses Bharat-OS's native wait primitives and monotonic HAL deadlines (`bh_ktime_now()`).

![Windows / NT Personality Architecture](assets/windows-personality-architecture.svg)

---

## Architectural Boundaries & Security Invariants

1. **Strict Kernel Isolation**:
   - NT ABI headers and status translation live in `core/personalities/abi/windows/`.
   - NT personality implementation lives in `core/personalities/compat/windows/`.
   - Zero Windows headers or NT data structures exist in `core/kernel/`. The kernel only interacts via `personality_ops_t`, `bh_personality_syscall_table_t`, and the optional `#if BHARAT_ENABLE_SUBSYS_WINDOWS` registration in `kernel_boot.c`.
2. **Core-Local Ownership**:
   - All per-process Windows state (`win_process_state_t`) is allocated on demand in `proc->personality_data` on the process's home CPU and freed cleanly by `personality_ops_t.process_ended`.
   - Zero global mutable tables exist.
3. **Capability-Mediated NT Handles (`BH_HANDLE_SPACE_NT_HANDLE`)**:
   - Real handles are 4-byte-aligned (`0x4, 0x8, ...`) and resolve to generation-checked `win_object_header_t` slots carrying explicit `nt_access_mask_t` rights and a Bharat-OS `backing_cap`.
   - `NtDuplicateObject` strictly enforces capability monotonicity (cannot escalate `granted_access` beyond the source handle).
   - Pseudo-handles (`NtCurrentProcess = -1`, `NtCurrentThread = -2`) resolve directly without table allocation.
4. **Retained Post-Exit Object Lifetime**:
   - Process and thread `win_object_header_t` descriptors carry a reference count (`ref_count`) independent of thread execution lifetime.
   - When a thread exits via `NtTerminateThread`, its execution reference drops, `exit_status` is recorded, and `signaled` becomes `1` — any open `HANDLE` remains valid for `NtWaitForSingleObject` and `NtQueryInformationThread` until `NtClose` drops the last reference.
5. **Fault-Safe Usercopy & Rollback**:
   - All user pointers are copied via `bh_copy_from_user()` / `bh_copy_to_user()` before validation (TOCTOU prevention).
   - `NtCreateThreadEx` validates 16-byte stack alignment and explicitly rolls back the allocated handle, output handle pointer, and object reference if `user_thread_release()` fails.
6. **Fail-Closed PE Boundary**:
   - `windows_prepare_start()` returns `K_ERR_UNSUPPORTED` until PE32/PE32+ image loading is implemented.
   - Unimplemented syscalls return `NT_STATUS_NOT_IMPLEMENTED`.

---

## Retained Object Lifetime & Syscall Dispatch Flow

```mermaid
sequenceDiagram
    participant Parent as Parent Thread
    participant Win as Windows Personality
    participant Kernel as Native Kernel (user_thread)

    Parent->>Win: NtCreateThreadEx(args)
    Win->>Win: bh_copy_from_user + stack align check
    Win->>Kernel: user_thread_create(process, entry)
    Kernel-->>Win: bh_thread_t*
    Win->>Win: Alloc WIN_OBJ_THREAD (ref=2: exec + handle)
    Win->>Win: Init userspace TEB (bh_copy_to_user)
    Win->>Kernel: user_thread_release(thread)
    alt Release fails
        Win->>Win: Rollback handle, zero user out_handle, unref obj
        Win-->>Parent: NTSTATUS error
    else Release succeeds
        Win-->>Parent: NT_STATUS_SUCCESS + HANDLE
    end

    Note over Parent,Kernel: Child thread finishes execution
    Win->>Win: NtTerminateThread(exit_status)
    Win->>Win: obj.exit_status = exit_status, signaled = 1, ref-- (still 1)
    Parent->>Win: NtWaitForSingleObject(child_handle)
    Win-->>Parent: NT_STATUS_WAIT_0
    Parent->>Win: NtQueryInformationThread(child_handle)
    Win-->>Parent: Retained exit_status
    Parent->>Win: NtClose(child_handle)
    Win->>Win: ref-- -> 0 (slot freed, generation incremented)
```

---

## NT Syscall Compatibility Matrix (ABI v1)

| Index | Syscall | Path | Status | Backing Mechanism |
|---|---|---|---|---|
| 1 | `NtClose` | Home | Implemented (Host-tested) | Per-process handle table & refcount |
| 2 | `NtDuplicateObject` | Home | Implemented (Host-tested, intra-process) | Capability-monotonic handle duplication |
| 3 | `NtQueryObject` | Home | Implemented (Host-tested) | `OBJECT_BASIC_INFORMATION` |
| 4 | `NtWaitForSingleObject` | Home | Implemented (Host-tested) | Event/Thread/Process wait + monotonic deadline |
| 5 | `NtCreateEvent` | Home | Implemented (Host-tested) | Notification & Synchronization events |
| 6–8 | `NtSetEvent` / `NtResetEvent` / `NtClearEvent` | Home | Implemented (Host-tested) | `thread_wake()` + `NT_EVENT_MODIFY_STATE` |
| 9 | `NtQueryInformationProcess` | Home | Implemented (Host-tested) | `PROCESS_BASIC_INFORMATION` |
| 10 | `NtQueryInformationThread` | Home | Implemented (Host-tested) | `THREAD_BASIC_INFORMATION` + retained exit status |
| 11 | `NtTerminateProcess` | Home | Implemented (Host-tested) | `process_end_threads()` + `bh_sys_thread_exit()` |
| 12 | `NtTerminateThread` | Home | Implemented (Host-tested) | Retained status + `bh_sys_thread_exit()` |
| 13 | `NtCreateThreadEx` | Home | Implemented (Host-tested) | `user_thread_create/release` + TEB + rollback |
| 14 | `NtYieldExecution` | **Path B (Any CPU)** | Implemented (Host-tested) | `bh_thread_yield()` |
| 15 | `NtDelayExecution` | Home | Implemented (Host-tested) | Monotonic `bh_ktime_now()` / `sched_sleep()` |
| 16 | `NtWaitForAlertByThreadId` | Home | Implemented (Host-tested) | `user_word_wait()` (backs Win32 `WaitOnAddress`) |
| 17 | `NtAlertThreadByThreadId` | Home | Implemented (Host-tested) | `thread_wake()` (backs `WakeByAddress*`) |
| 18 | `NtGetCurrentTeb` | **Path B (Any CPU)** | Implemented (Host-tested) | `thread->personality_data[WIN_THREAD_DATA_TEB_VA]` |
| — | PE32/PE32+ Loader (`prepare_start`) | — | Deferred (`K_ERR_UNSUPPORTED`) | Next milestone |
| — | Cross-process `NtDuplicateObject` / `NtCreateUserProcess` | — | Deferred (`NT_STATUS_NOT_IMPLEMENTED`) | Depends on `BH-PT-005` transactional spawn |

---

## Integration Seams with Core BUEC Work Packages

- **`BH-PT-001` (Independent Process/Thread Lifetime)**: `win_sys_nt_terminate_thread()` currently includes a clearly marked `/* BH-PT-001 seam */` that keeps the primary thread alive until sibling threads finish. Once `BH-PT-001` merges, that loop is removed cleanly without changing any NT handle or status semantics.
- **`BH-PT-008` (Universal Synchronization Engine)**: `win_sys_nt_wait_for_single_object()` marks a `/* BH-PT-008 seam */` where timed event waits will switch directly to the unified keyed kernel wait queue.

---

## Building & Running Windows Personality Targets (GUI)

Three QEMU GUI target profiles are provided under `delivery/targets/qemu/`:

| Architecture | Target YAML | Nirmaan Alias |
|---|---|---|
| **x86_64** | `delivery/targets/qemu/x86_64_desktop_gui_windows.yaml` | `desktop-x86_64-windows` |
| **ARM64** | `delivery/targets/qemu/arm64_desktop_gui_windows.yaml` | `desktop-arm64-windows` |
| **RISC-V 64** | `delivery/targets/qemu/riscv64_desktop_gui_windows.yaml` | `desktop-riscv64-windows` |

```bash
# Build & run with GUI via Nirmaan
./nirmaan build desktop-x86_64-windows --interactive
./nirmaan build desktop-arm64-windows --interactive
./nirmaan build desktop-riscv64-windows --interactive

# Or run headless smoke verification against any Windows GUI YAML
python3 tools/build.py all --target-yaml delivery/targets/qemu/x86_64_desktop_gui_windows.yaml --smoke
python3 tools/build.py all --target-yaml delivery/targets/qemu/arm64_desktop_gui_windows.yaml --smoke
python3 tools/build.py all --target-yaml delivery/targets/qemu/riscv64_desktop_gui_windows.yaml --smoke
```
