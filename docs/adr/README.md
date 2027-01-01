---
title: ADR Guide and Index
status: Active
owner: Documentation Working Group
last_updated: 2026-04-25
tags:
  - docs
  - adr
  - decision-log
see_also:
  - ../README.md
  - ../architecture/contracts/naming-conventions.md
---
# ADR Guide and Index

`docs/adr/` is the canonical location for Bharat-OS Architecture Decision Records.

## ADR Lifecycle

```mermaid
stateDiagram-v2
  [*] --> Proposed
  Proposed --> Accepted: consensus + merge
  Proposed --> Rejected: decision not adopted
  Accepted --> Superseded: replaced by newer ADR
  Rejected --> [*]
  Superseded --> [*]
```

## ADR Template Contract

Use this minimum structure for all new ADRs:

| Section | Required | Notes |
|---|---|---|
| Frontmatter | Yes | `title`, `status`, `owner`, `last_updated`, `tags`, optional `see_also`. |
| Context | Yes | What problem or force requires a decision? |
| Decision | Yes | The chosen approach, stated clearly. |
| Consequences | Yes | Trade-offs, risks, and follow-up work. |
| References | Recommended | Links to related ADRs / architecture contracts. |

## Naming Rules

- Preferred pattern: `ADR-XXX-short-title.md`.
- Legacy files with alternate numbering are retained for traceability.
- Do not renumber historical ADRs after merge.

## ADR Index

### Numbered ADRs

| ADR | Title | File |
|---|---|---|
| ADR-001 | Microkernel vs Hybrid | [`ADR-001-microkernel-vs-hybrid.md`](ADR-001-microkernel-vs-hybrid.md) |
| ADR-002 | Capability Model | [`ADR-002-capability-model.md`](ADR-002-capability-model.md) |
| ADR-003 | Multikernel Messaging | [`ADR-003-multikernel-messaging.md`](ADR-003-multikernel-messaging.md) |
| ADR-004 | Linux Personality First | [`ADR-004-linux-personality-first.md`](ADR-004-linux-personality-first.md) |
| ADR-005 | ML Stays Out of Ring 0 | [`ADR-005-ml-stays-out-of-ring-0.md`](ADR-005-ml-stays-out-of-ring-0.md) |
| ADR-006 | NUMA Awareness | [`ADR-006-numa-awareness.md`](ADR-006-numa-awareness.md) |
| ADR-007 | Experimental Scope | [`ADR-007-experimental-scope.md`](ADR-007-experimental-scope.md) |
| ADR-008 | Distributed VM Monitor and VM Spaces | [`008-distributed-vm-monitor-and-vm-spaces.md`](008-distributed-vm-monitor-and-vm-spaces.md) |
| ADR-008 | AI Scheduler Plugin Contract | [`ADR-008-ai-scheduler-plugin-contract.md`](ADR-008-ai-scheduler-plugin-contract.md) |
| ADR-009 | SDK Libc Strategy | [`009-sdk-libc-strategy.md`](009-sdk-libc-strategy.md) |
| ADR-009 | Documentation Status and Claims | [`ADR-009-documentation-status-and-claims.md`](ADR-009-documentation-status-and-claims.md) |
| ADR-010 | Distributed Kernel Ownership | [`ADR-010-distributed-kernel-ownership.md`](ADR-010-distributed-kernel-ownership.md) |
| ADR-011 | Structured Kernel Panic and Diagnostics | [`ADR-011-structured-kernel-panic-and-diagnostics.md`](ADR-011-structured-kernel-panic-and-diagnostics.md) |
| ADR-012 | CAN Subsystem Architecture | [`ADR-012-can-subsystem-architecture.md`](ADR-012-can-subsystem-architecture.md) |
| ADR-012 | Interrupt Controller Evolution | [`ADR-012-interrupt-controller-evolution.md`](ADR-012-interrupt-controller-evolution.md) |
| ADR-013 | Multikernel Memory Protection Architecture | [`ADR-013-multikernel-memory-protection-architecture.md`](ADR-013-multikernel-memory-protection-architecture.md) |
| ADR-014 | Library Layering and Data Structures | [`ADR-014-library-layering-and-data-structures.md`](ADR-014-library-layering-and-data-structures.md) |
| ADR-015 | Documentation Information Architecture | [`ADR-015-documentation-information-architecture.md`](ADR-015-documentation-information-architecture.md) |
| ADR-025 | Portable-First Crypto Dispatch and Kernel Boundary | [`ADR-025-portable-crypto-dispatch-boundary.md`](ADR-025-portable-crypto-dispatch-boundary.md) |
| ADR-036 | Real Bootstrap Launch and Readiness | [`ADR-036-bootstrap-service-readiness.md`](ADR-036-bootstrap-service-readiness.md) |
| ADR-037 | Integer Boot UI Progress | [`ADR-037-integer-boot-ui-progress.md`](ADR-037-integer-boot-ui-progress.md) |
| ADR-038 | Boot Payload Reservation and Topology Authority | [`ADR-038-boot-payload-and-topology-authority.md`](ADR-038-boot-payload-and-topology-authority.md) |
| ADR-039 | Hybrid Shared-Memory and Multikernel Concurrency Model with Profile-Aware Boot Handoff | [`ADR-039-hybrid-shared-memory-multikernel-concurrency.md`](ADR-039-hybrid-shared-memory-multikernel-concurrency.md) |
| ADR-040 | Unified Embedded Board Support and Memory-Aware Linker Framework | [`ADR-040-unified-embedded-board-and-linker-framework.md`](ADR-040-unified-embedded-board-and-linker-framework.md) |
| ADR-041 | User-Space Screen Ownership | [`ADR-041-user-space-screen-ownership.md`](ADR-041-user-space-screen-ownership.md) |
| ADR-042 | User-Space Input Devices | [`ADR-042-user-space-input-devices.md`](ADR-042-user-space-input-devices.md) |
| ADR-043 | Windows of Several Programs | [`ADR-043-windows-of-several-programs.md`](ADR-043-windows-of-several-programs.md) |
| ADR-044 | Touch with Several Fingers and Advanced Input | [`ADR-044-touch-and-advanced-input.md`](ADR-044-touch-and-advanced-input.md) |
| ADR-045 | Taskbar, Programs on Request and GUI Levels | [`ADR-045-taskbar-programs-and-gui-levels.md`](ADR-045-taskbar-programs-and-gui-levels.md) |
| ADR-046 | Read-Only System Information for the GUI | [`ADR-046-read-only-system-information.md`](ADR-046-read-only-system-information.md) |
| ADR-047 | Displays of Different Devices | [`ADR-047-displays-of-different-devices.md`](ADR-047-displays-of-different-devices.md) |
| ADR-048 | User-Space Driver for the Virtio GPU | [`ADR-048-user-space-virtio-gpu-driver.md`](ADR-048-user-space-virtio-gpu-driver.md) |
| ADR-049 | Device Interrupts Wake Programs | [`ADR-049-device-interrupts-wake-programs.md`](ADR-049-device-interrupts-wake-programs.md) |
| ADR-050 | Waiting for Kernel Objects | [`ADR-050-waiting-for-kernel-objects.md`](ADR-050-waiting-for-kernel-objects.md) |
| ADR-051 | Copies of Programs | [`ADR-051-copies-of-programs.md`](ADR-051-copies-of-programs.md) |
| ADR-052 | Executable Images | [`ADR-052-executable-images.md`](ADR-052-executable-images.md) |
| ADR-053 | Notices and Signals | [`ADR-053-notices-and-signals.md`](ADR-053-notices-and-signals.md) |
| ADR-054 | Pages That Are Shared Until Written | [`ADR-054-shared-until-written.md`](ADR-054-shared-until-written.md) |
| ADR-055 | Choosing How a Program Is Copied | [`ADR-055-choosing-how-a-program-is-copied.md`](ADR-055-choosing-how-a-program-is-copied.md) |
| ADR-056 | Native Service Identity and Authority | [`ADR-056-native-service-identity-and-authority.md`](ADR-056-native-service-identity-and-authority.md) |
| ADR-057 | Time Budgets for Real-Time Programs | [`ADR-057-time-budgets.md`](ADR-057-time-budgets.md) |
| ADR-058 | Locks with Priority Inheritance | [`ADR-058-priority-inheritance.md`](ADR-058-priority-inheritance.md) |
| ADR-059 | Real-Time Priorities of Linux Programs | [`ADR-059-priorities-of-linux-threads.md`](ADR-059-priorities-of-linux-threads.md) |

Proposed timing decisions (not yet accepted):

| ADR | Title | File |
|---|---|---|
| ADR-060 | Hardware-adaptive monotonic time and deadlines | [ADR-060](ADR-060-hardware-adaptive-time-and-deadlines.md) |
| ADR-061 | Separate civil and synchronized time from kernel deadlines | [ADR-061](ADR-061-time-synchronization-policy.md) |
| ADR-062 | Requests to services with the time and priority of the caller | [ADR-062](ADR-062-requests-with-the-callers-time.md) |
| ADR-063 | Device interrupts stay off real-time CPUs (proposed) | [ADR-063](ADR-063-device-interrupts-and-real-time-cpus.md) |

### Functional ADR Extensions

| Topic | File |
|---|---|
| Allocation classes | [`ADR-allocation-classes.md`](ADR-allocation-classes.md) |
| Boot/runtime contract | [`ADR-boot-runtime-contract.md`](ADR-boot-runtime-contract.md) |
| Build presets by memory profile | [`ADR-build-presets-for-memory-profiles.md`](ADR-build-presets-for-memory-profiles.md) |
| Cross-core thread handoff | [`ADR-001-cross-core-thread-handoff.md`](ADR-001-cross-core-thread-handoff.md) |
| Memory core vs advanced VM split | [`ADR-memory-core-vs-advanced-vm-split.md`](ADR-memory-core-vs-advanced-vm-split.md) |
| Memory HAL unification | [`ADR-memory-hal-unification.md`](ADR-memory-hal-unification.md) |
| Memory profile gating | [`ADR-memory-profile-gating.md`](ADR-memory-profile-gating.md) |
