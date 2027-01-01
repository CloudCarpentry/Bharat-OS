---
title: Architecture Documentation Index
status: Proposed
owner: Documentation Working Group
last_updated: 2026-08-12
tags:
  - docs
  - architecture
see_also:
  - README.md
---
# Architecture Documentation Index

> **Note:** Several directories and READMEs mentioned below (such as `core/README.md`, `core/kernel/ipc/README.md`, `core/kernel/scheduler/README.md`, `core/kernel/tasks-threads/README.md`, `core/kernel/urpc/README.md`) have been removed during restructuring.

This index maps Bharat-OS architecture documentation to the current repository structure.

## Recommended reading order

For application compatibility, start with the [syscall support architecture](syscall/personality-syscall-support.md), [current catalogue](syscall/personality-syscall-catalogue.md) and [delivery roadmap](../roadmap/PERSONALITY-SYSCALL-ROADMAP.md).

Start with the [visual architecture guide](visual-guide.md) for the platform, per-core kernel, personalities, services, and product composition. It distinguishes implementation evidence from the target architecture.

1. [`folder_structure.md`](folder_structure.md) – repository boundaries and structural intent.
2. [`repository-code-map.md`](repository-code-map.md) – architecture docs mapped to live code folders.
3. [`core/README.md`](core/README.md) – core runtime/control-plane architecture.
4. [`boot/BOOT_ARCHITECTURE.md`](boot/BOOT_ARCHITECTURE.md) – boot contracts and bring-up shape.
5. [`kernel-object-model.md`](kernel-object-model.md), then the detailed kernel folders:
   - [`kernel/scheduler/README.md`](kernel/scheduler/README.md)
   - [`kernel/tasks-threads/README.md`](kernel/tasks-threads/README.md)
   - [`kernel/ipc/README.md`](kernel/ipc/README.md)
   - [`kernel/urpc/README.md`](kernel/urpc/README.md)
   - [`kernel/hardware-adaptive/README.md`](kernel/hardware-adaptive/README.md) - Hardware-Adaptive Algorithms Phase
6. [`memory/memory-architecture-comprehensive.md`](memory/memory-architecture-comprehensive.md)
7. [`storage/README.md`](storage/README.md)
8. [`security/crypto/overview.md`](security/crypto/overview.md)
9. [`contracts/`](contracts/) and ADRs in [`../adr/`](../adr/)
10. [`hardware-capability-packs.md`](hardware-capability-packs.md) – composable
    drone/robotics, automotive, TV, POS, and router delivery roadmaps.

## Current architecture areas

- **Boot:** `boot/`
- **Core runtime model:** `core/`
- **Kernel internals:** `core/kernel/`, `interrupt/`
- **Memory:** `memory/`, with [`memory/kernel-memory-allocators.md`](memory/kernel-memory-allocators.md) (SLAB, RT_POOL and the page allocator, with diagrams)
- **Storage:** `storage/`
- **Security & crypto:** `security/`
- **IPC & Capability Verification:** [`ipc-receive-envelope-architecture.md`](ipc-receive-envelope-architecture.md), [`p0-ipc-envelope-proposal.md`](p0-ipc-envelope-proposal.md)
- **Syscall & Multi-Personality Architecture:** [`syscall/README.md`](syscall/README.md) (unified syscall gate, `CAPABILITY_INVOKE`, multicore 4-path model, Native/Linux/Android/Windows comparison)
- **Network:** `network/`
- **Personalities & compat layers:** `core/personalities/`
- **Embedded Board Support & Linkers:** [`embedded-board-support-framework.md`](embedded-board-support-framework.md)
- **Hardware capability packs:** [`hardware-capability-packs.md`](hardware-capability-packs.md)
- **Formal contracts/specs:** `contracts/`

- **Timing:** [Time and timing platform](kernel/timing/README.md), [hardware-adaptive deadline engine](kernel/hardware-adaptive/KTIMER-001-deadline-engine.md), [OS timer comparison](kernel/timing/os-timer-comparison.md) and [clock synchronization service](services/time-synchronization.md).

## Documentation cleanup status

As part of the April 2026 consolidation:

- Archived legacy/backup docs were moved under `docs/archive/`.
- Broken links to removed or renamed files were eliminated from this index.
- A repository/code mapping document was added to reduce architecture-vs-code drift.

## Conflict resolution

If two docs disagree, follow this order:

1. Accepted ADR in `docs/adr/`
2. Contract docs in `docs/architecture/contracts/`
3. Subsystem architecture docs
4. Roadmap/proposal docs
