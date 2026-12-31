---
title: Bharat-OS Architecture and Interface Contract Index
status: Draft
owner: Architecture Team
reviewers: Core Maintainers
last_updated: "2026-08-08"
tags:
  - docs
see_also: []
---

# Bharat-OS Architecture and Interface Contract Index

This file is the human-readable lookup map for authoritative machine-readable contracts and architecture invariants. It does not replace the underlying contract files.

## Contract precedence

1. Machine-readable authority under `interface/contracts/`.
2. Accepted ADRs under `docs/adr/`.
3. Architecture documents under `docs/architecture/`.
4. Implementation and tests.

When implementation differs from an authority, treat it as a defect or an explicit migration—not as permission to invent a second contract.

## Contract registry

| Area                               | Authority                                                                                                                           | Generated outputs / consumers                                                                                      | Required validation                                                                                                         | Owner                                 |
| ---------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------ | --------------------------------------------------------------------------------------------------------------------------- | ------------------------------------- |
| Shell diagnostic control plane     | `interface/include/bharat/uapi/shell/diagnostic.h` and ADR-023                                                                      | Native shell and capability-backed diagnostic providers                                                            | Shell diagnostic control-plane host test plus target smoke builds                                                           | System services maintainers           |
| Processor trap-entry ABI           | `docs/adr/ADR-020-mechanically-verified-trap-entry-abi.md` and `core/kernel/include/trap.h`                                         | Build-generated `trap_offsets.inc`; five architecture entry stubs; normalized trap decoder                         | `python3 tools/abi/test_trap_frame_abi.py <generated>/trap_offsets.inc <five assembly files>` plus target smoke builds      | Kernel architecture maintainers       |
| Native syscall ABI                 | `interface/contracts/abi/native_syscalls.json` and ADR-018                                                                          | Build-generated syscall numbers/table metadata; native `write` bootstrap authority is implicit current process; Syscall 9 `endpoint_receive` carries selector (`BH_IPC_RECEIVE_SELECTOR_LEGACY` vs `BH_IPC_RECEIVE_SELECTOR_V1`) | `python3 tools/abi/syscall_abi.py --check` regenerates twice in temporary directories and verifies the locked output hashes | Kernel ABI maintainers                |
| Monotonic time UAPI                | `interface/contracts/abi/native_syscalls.json`, `interface/include/bharat/uapi/time/time.h`, and ADR-026                            | `BH_SYS_TIME_GET` exposes only the canonical monotonic nanosecond clock; unsupported clocks fail closed            | ABI checker, BharatLibC backend tests, personality tests, and target smoke tests                                            | Kernel ABI and runtime maintainers    |
| Syscall compatibility lock         | `interface/contracts/abi/native_syscalls.lock.json`                                                                                 | Locked syscall count, numbers, metadata, and generated-output SHA-256 values                                       | ABI check and the intentional procedure in `docs/dev/native-syscall-abi-change.md`                                          | Kernel ABI maintainers                |
| Kernel configuration               | `core/kernel/include/bharat_config.h.in` plus authoritative CMake/profile definitions                                               | `build/<target>/generated/include/bharat_config.h`                                                                 | Required target builds                                                                                                      | Build + kernel maintainers            |
| Root userspace runtime model       | `interface/include/bharat/uapi/bootstrap/runtime_model.h`, `interface/include/bharat/uapi/bootstrap/root_launch.h`, and ADR-021     | Target resolver, boot-module packager, generic root loader, root userspace components                              | Runtime-model schema/resolver/packager tests plus five-target builds and smoke runs                                         | Userspace architecture maintainers    |
| Developer SDK v0.1 source boundary | `interface/sdk/include/bharat/`, `interface/sdk/README.md`, and ADR-009                                                             | Hosted SDK libraries and future native UAPI/service bindings                                                       | Standalone header check, SDK host test, examples, and SDK install/consumer check                                            | SDK and userspace runtime maintainers |
| Target and machine contracts       | `delivery/targets/` and target matrix                                                                                               | Build/run manifests and emulator commands                                                                          | Target build + smoke run                                                                                                    | Platform maintainers                  |
| GUI input stream v2                | `interface/include/bharat/uapi/input/input_service.h`, ADR-034, ADR-042, ADR-043 and ADR-044                                                                   | `inputmgr`, LVGL adapter, GUI clients, and QMP visual smoke harness                                                | Wire layout assertions, GUI smoke host tests, x86_64 showcase build, and five-target smoke matrix                           | UI and device-service maintainers     |
| Display broker windows v2 | `interface/idl/services/display_broker_v2.bidl`, `interface/include/bharat/uapi/display/bharat_display_broker_v2_types.h`, ADR-041, ADR-043, ADR-044 and ADR-045 | `display_broker`, `bharat_ui_display_client`, LVGL adapter, programs with a window | Wire layout assertions, ABI manifests, `test_display_windows`, `test_display_broker`, and `qemu_gui_smoke.py --input` on the desktop targets | UI and device-service maintainers |
| System information v1 | `interface/idl/services/system_info_v1.bidl`, `interface/include/bharat/uapi/system_info/system_info_v1.h` and ADR-046 | `process_manager` (builds with a GUI), `bharat_libsysteminfo`, shell, monitor and terminal | Wire layout assertions, ABI manifests, `host_test_system_info`, `host_test_system_query`, and `qemu_gui_smoke.py --input` on the desktop targets | UI and service maintainers |
| Runtime implementation maturity    | `interface/contracts/implementation_maturity.json` and ADR-022                                                                      | Build-time production maturity gate                                                                                | `python3 tools/check_implementation_maturity.py --profile RELEASE` plus focused checker tests                               | Build + subsystem maintainers         |
| Capability model                   | `core/kernel/include/capability.h`, `core/kernel/src/cap/cap_policy.c`, and ADR-002                                                 | Process-owned CSpaces, kernel and service IPC entry points                                                         | Positive/negative capability, attenuation, revocation, and ownership tests                                                  | Security maintainers                  |
| IPC/uRPC wire contracts            | `interface/include/bharat/uapi/ipc/contract.h`, `interface/include/bharat/uapi/ipc/envelope.h`, and `docs/architecture/ipc-receive-envelope-architecture.md` | Fixed-width wire headers (56B message header, 96B receive envelope); kernel, libipc, monitor, services | Layout assertions, `test_uapi_abi`, `test_ipc_transfer_lifetime`, `test_endpoint_usercopy`, and 5-target QEMU matrix | Kernel IPC maintainers                |
| Authenticated IPC receive envelope | `interface/include/bharat/uapi/ipc/envelope.h`, `interface/include/bharat/uapi/syscall_args.h`, `interface/contracts/abi/native_syscalls.json` | `core/lib/ipc/`, native syscall dispatch (`native_syscall_handlers.c`), userland services (`vm_manager`, `servicemgr`, and CAN manager) | `quality/tests/host/test_uapi_abi.c`, `test_endpoint_usercopy.c`, `test_endpoint_call.c`, `quality/tests/host/test_can_service_runtime.c`, `ktest_ipc_envelope`, and 5-target QEMU matrix smoke runs | Kernel IPC & Security maintainers |
| Kernel heap and NUMA fault policy  | `docs/adr/ADR-023-kernel-heap-and-numa-fault-policy.md`, `docs/architecture/memory/kernel-memory-allocators.md`, `core/kernel/include/bharat_config.h.in`, and `core/kernel/include/numa.h` | PMM, scheduler, VM object faults, MMU/MMU-Lite/MPU profiles                                                        | Configuration rejection, focused NUMA/VM tests, five-target builds and smoke runs                                           | Memory maintainers                    |
| Scheduler/per-core ownership       | Add exact architecture/ADR references                                                                                               | Scheduler and cross-core commands                                                                                  | SMP ownership/migration tests                                                                                               | Scheduler maintainers                 |
| Service lifecycle                  | Add exact service contract/ADR references                                                                                           | Service manager and services                                                                                       | Event-loop/restart/watchdog tests                                                                                           | Service runtime maintainers           |
| Diagnostic event and evidence ABI  | `interface/uapi/diag/` and `contracts/evidence/`                                                                                    | Per-core rings, diagnostic collector, host evidence tooling                                                        | Host ABI/ring/parser/schema tests                                                                                           | Observability maintainers             |
| Userspace CPU feature descriptor   | `interface/uapi/runtime/cpu_features.h`                                                                                             | CRT publication and library-local ISA resolvers; system intersection unless affinity constrains execution          | Header layout assertions and BharatLibC resolver tests                                                                      | Runtime and architecture maintainers  |

## Required entry contents

The CORE bootstrap object/event contract is
`interface/include/bharat/uapi/bootstrap/service_launch.h`, with the capability,
ownership, container-format and failure rules in
`docs/adr/ADR-036-bootstrap-service-readiness.md`. Producers are the existing
CAPABILITY_INVOKE backend and launched services; init consumes child-specific
BOUND/READY events. Kernel ABI and service runtime maintainers own this boundary.
Validate with `bash tools/testing/test_bootstrap_recovery.sh`, the native ABI
checker, and the five-target QEMU matrix. This qualifies the explicit P0 graph.

Every contract entry should identify:

- authority path,
- version and compatibility policy,
- owner/reviewer,
- producers and consumers,
- generated outputs,
- security/capability requirements,
- ownership/lifecycle rules,
- failure semantics,
- validation commands and evidence path,
- related ADRs.

## Update rule

Any PR changing an external interface, wire layout, public kernel API, ownership protocol, capability requirement, memory backend behavior, target definition, or required validation gate must update this index and the underlying authority/ADR in the same change.

## BHCF heterogeneous memory and tensor contracts

- Native HMEM ABI authority: `interface/uapi/bharat/memory/hmem.h`.
- Kernel/HAL lifecycle and coherency contract: `docs/architecture/compute/BHCF-001-heterogeneous-memory.md`.
- Tensor SDK semantic contract: `docs/architecture/compute/BHCF-002-tensor-sdk.md`.
- Boundary decision: `docs/adr/ADR-024-hmem-tensor-boundary.md`.
- Domain values 0-4 remain ABI-compatible; new targets must fail closed for any
  domain they do not advertise through runtime discovery.
- HMEM capabilities are process-CSpace authorities. Owner-core registries do
  not equate CPUs with CSpaces.

## Personality Syscall ABI and Trap Extraction Contracts

- Multi-ISA trap register authority: `docs/architecture/syscall/arch-register-abi.md`.
- Linux and Android ISA mapping architecture: `docs/architecture/personalities/linux-android-syscall-arch.md`.
- Linux personality contract: `docs/architecture/personalities/linux-personality-contract.md`.
- Android personality contract: `docs/architecture/personalities/android-compat-personality.md`.
- Architecture trap extractors: `core/arch/<arch>/syscall_extract.c`.
- Normalization context: `bh_syscall_regs_t` and `bh_syscall_ctx_t`.
- Syscall dispatch gate: `bh_syscall_gate`.
- Validation: 5-target QEMU matrix (`tools/run_qemu_matrix.py --headless --smoke --all-arch`) and `quality/tests/core/personality/test_linux_personality_core.c`.
