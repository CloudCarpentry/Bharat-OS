---
name: bharat-os-review
description: Apply when conducting pull request, code review, or pre-merge architectural hygiene audit on Bharat-OS changes.
---

# Bharat-OS Code & Architecture Review Skill

## Goal

Provide a rigorous, automated-first architectural and security review before any code is merged into Bharat-OS.

## Review Audit Checklist

### 1. Architectural Boundaries & Placement
- [ ] Are kernel mechanisms strictly isolated from userland policies?
- [ ] Is ISA-specific assembly confined to `core/arch/`?
- [ ] Are drivers placed in `core/drivers/` and not embedded in `core/kernel/` or services?
- [ ] Does `python3 tools/lint/check_layer_references.py` pass with zero violations?
- [ ] Does `python3 tools/lint/check_cmake_dependencies.py` pass?

### 2. Distributed Operations & Concurrency
- [ ] Does every mutable object have a documented single owner core?
- [ ] Are wire structures fixed-width (`uint32_t`, `uint64_t`) with `static_assert` for size and alignment?
- [ ] Are any raw pointers, function pointers, or `long`/`size_t` fields crossing IPC/wire boundaries? (Reject if yes!)
- [ ] Do deadlines use monotonic HAL time (`bh_ktime_now()`)?
- [ ] **Are there any unbounded spin loops or spin-counter loops?** (e.g. `for (int i=0; i<timeout_loops; i++) arch_cpu_relax();` is strictly illegal).
- [ ] **After a timeout, can the other CPU still do what was asked?** The change must keep a record until that is confirmed, or make the late result harmless. No memory, slot or identifier may be reused before.
- [ ] Are locks released before waiting for remote ACKs/replies?
- [ ] Is destruction mediated by a terminal lifecycle state (e.g. `DYING`) that rejects new operations?

### 3. Memory & Backend Neutrality
- [ ] Does the change support `MMU_FULL`, `MMU_LITE`, and `MPU/PMP` profiles without assuming page tables exist?
- [ ] Does it fail closed (`BH_STATUS_ERR_UNSUPPORTED`) on unsupported combinations?
- [ ] Are user pointers validated and copied via fault-safe usercopy before dereferencing?
- [ ] Does `python3 tools/lint/check_no_recursive_memops.py` pass?

### 4. Capabilities & Syscall ABI
- [ ] Is every new operation capability-mediated?
- [ ] Are embedded capability handles inside user structs validated ONLY after usercopy into kernel memory?
- [ ] If syscalls were added/modified, does `python3 tools/abi/syscall_abi.py --check` pass?
- [ ] Are there any hardcoded syscall numbers or bypass tables? (Reject if yes!)

### 5. Diff Hygiene
- [ ] Are generated files (e.g. `bharat_config.h`, build directories, temporary logs) excluded from the diff?
- [ ] Are third-party directories (`ext/`, `external/`) untouched unless explicitly requested?
- [ ] Are all TODOs assigned a concrete issue or ticket rather than vague "fix later"?

### 7. Freestanding C, String/Memory & Dependency Safety
- [ ] Does every new `#include` resolve to the intended header and layer? Any host libc `<string.h>` in freestanding production code? (Reject if yes!)
- [ ] Do string and memory calls resolve to the authoritative Bharat-OS implementation for that layer and target library?
- [ ] Is the kernel-private `lib/base/string.h` API kept out of portable libraries, SDKs, and user-space applications?
- [ ] Any duplicate `string.c`/`string.h`, manual `extern` declarations, weak fallbacks, copied kernel memory routines, or duplicate global symbols? (Reject if yes!)
- [ ] Are public and private CMake include directories separated, with no header shadowing or broad include-path workarounds?
- [ ] Was a freestanding compile and independent freestanding link performed, with undefined/duplicate symbol audit using `nm` or linker maps?
- [ ] Were compiler-generated memory calls and 32-bit runtime helpers (for example 64-bit division) checked?
- [ ] Are host-test results clearly separated from cross-architecture build results? Is any blocked check reported as `BLOCKED`/`NOT_RUN`?
- [ ] Does the PR contain the mandatory **Freestanding and Dependency Safety** evidence section?

### 6. Executable Verification Evidence
- [ ] Were focused tests executed and their command outputs verified?
- [ ] Was the full 5-target matrix executed via `python3 tools/run_qemu_matrix.py --headless --smoke --all-arch`?
- [ ] Are all outcomes reported honestly as `PASS`, `FAIL`, or `BLOCKED`?
