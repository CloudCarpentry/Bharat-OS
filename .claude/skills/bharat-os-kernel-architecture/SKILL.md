---
name: bharat-os-kernel-architecture
description: Apply when designing or modifying Bharat-OS kernel, HAL, architecture, driver, service, capability, scheduler, memory, IPC, or ownership behavior.
---

# Bharat-OS Kernel Architecture Skill

## Goal

Preserve a minimal, verification-friendly capability microkernel while moving implementation systematically toward per-core and distributed ownership.

## Placement & Layering Rules

Bharat-OS enforces strict boundary separation:

- **`core/kernel/`**: Deterministic mechanisms only (scheduling primitives, memory mapping mechanisms, capability translation, trap/syscall entry, IPC/uRPC delivery, minimal synchronization). **No policy, no drivers, no orchestration.**
- **`core/services/`**: System policy, resource management, process lifecycle, virtual memory authority, driver orchestration, devmgr, networking routing, supervisor health monitoring.
- **`core/drivers/`**: Hardware control and driver mechanisms. No services and no kernel policy.
- **`core/stacks/`**: Composed protocol/domain stacks (network, storage, USB).
- **`core/lib/`**: Reusable standalone algorithms/utilities without kernel policy.
- **`core/arch/`**: ISA-specific instructions, CPU registers, trap vectors, context save/restore.
- **`core/hal/`**: Architecture-neutral contracts, timer/interrupt interfaces, MMU/MPU contract glue.
- **`platform/`**: Machine/SoC topology, device tree discovery, board wiring.

## Architectural Invariants

1. **Mechanism vs. Policy**: The kernel enforces *how* a resource is mediated; userland services decide *which* process gets the resource and *when*.
2. **Capability-Mediated**: Every resource access without exception must be guarded by an unforgeable capability token. Deny by default, fail closed.
3. **Core-Local Ownership**: Mutable state belongs to a single core. Never use global shared mutable variables as a shortcut to avoid ownership design.
4. **Backend Neutrality**: Code must not assume a full MMU exists unless gated by `MMU_FULL`. Support MMU-Lite and MPU/PMP or return explicit `BH_STATUS_ERR_UNSUPPORTED`.
5. **No Direct Remote Mutation**: Cross-core coordination occurs solely via message protocols, never by reaching into another core's private runqueue or memory structures.
6. **Hardware Discovery**: Dynamic hardware facts (memory size, core count, peripherals) are discovered via HAL/platform/device-tree, never hardcoded in compile-time configuration.

## Freestanding C, String/Memory and Cross-Architecture Build Safety

Bharat-OS production code is independent of the host C runtime. A host GCC test can pass while ARM32, ARM64, or RISC-V builds fail. Follow section 5 of `AGENTS.md`.

### Authoritative string and memory interfaces

Before using `memcpy`, `memset`, `memmove`, `memcmp`, `strlen`, `strcmp`, `strncpy`, `strnlen`, or related functions, identify the owning layer and use its existing implementation:

- **Kernel-private API**: `core/kernel/include/lib/base/string.h` with `core/kernel/src/lib/base/string.c`. Authorized only for layers whose build explicitly includes and links the kernel target. Do not expose it to portable libraries, SDKs, or user-space applications.
- **Portable runtime / user-space services**: `core/lib/runtime/include/bharat/runtime/freestanding_string.h` with `core/lib/runtime/src/freestanding_string.c`.
- **Native C library**: `bharatlibc` (`BharatLibC::C`, `core/lib/bharatlibc/`) provides Bharat-OS's own `<string.h>` under `include/standard/`. Only use it where the target deliberately selects that include directory.
- **Hardware-accelerated or early-boot memory operations**: use the HAL memory contract (`hal/hal_memops.h` family) where the execution context requires it.

Drivers must use the interface approved for their execution context and linkage model. Do not assume that all architectures or link targets provide the same libc functions.

### Prohibitions

- Do not add host libc `<string.h>` includes to freestanding production code.
- Do not create another generic `string.c` or `string.h`.
- Do not add local replacements, manual `extern` declarations, or weak fallback definitions to suppress linker errors.
- Do not copy kernel memory routines into drivers or user-space services.
- Do not compile existing string implementation files directly into unrelated targets or create duplicate global symbols.
- Do not modify shared string implementations just to make one module compile.

If a primitive is genuinely missing, identify the correct owning layer and propose a minimal reusable addition there.

### Header and build boundaries

- Verify the real source file of every included string or memory header.
- Keep public and private CMake include directories separate; never add broad include directories or reorder global paths to hide a compilation failure.
- Do not expose kernel-private include directories to portable libraries or user-space applications.
- Validate with the repository's freestanding flags (`-ffreestanding`, `-fno-builtin` where approved, `-Wall`, `-Wextra`, `-Werror=implicit-function-declaration`) and an independent freestanding link check with `-nostdlib` where applicable.
- Check for compiler-generated memory calls and runtime helpers such as structure-copy `memcpy`, zero-initialization `memset`, and 64-bit division on 32-bit targets. Object compilation alone does not prove that a native target links.

### Cross-architecture portability

Keep production code compatible with x86_64, ARM64, ARM32, RISC-V64, RISC-V32, and Full MMU, MMU-Lite, and MPU configurations. Do not assume pointer width, alignment, byte order, integer size, or architecture-specific instructions. Do not put floating-point, SIMD, or architecture-specific memory routines in common code without a sanctioned backend.

## Required Design Record

Before implementing an architectural change, document:
- Object ownership and lifecycle states (`ACTIVE`, `MIGRATING`, `DYING`, `DEAD`).
- Synchronization model, lock ordering, and bounded lock hold times.
- Cross-domain message structures (fixed-width, no raw pointers).
- Capability type, rights, scope, and generation checks.
- Backend implications (MMU_FULL, MMU_LITE, MPU/PMP).
- Safe rollback or object quarantine in the event of partial failure.
