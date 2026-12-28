---
title: Android Compatibility Roadmap
status: Proposed
owner: Personalities Working Group
last_updated: 2026-12-28
tags:
  - roadmap
  - android
  - binder
  - personality
see_also:
  - ../MASTER-PLATFORM-ROADMAP.md
  - desktop-mobile.md
  - ../../architecture/personalities/production-grade-personality-plan.md
---

# Android Compatibility Roadmap

**Native Bharat Mobile** and **Android compatibility** remain strictly decoupled. Bharat-OS runs native mobile applications directly without Android, while enabling optional Android application execution through `core/personalities/android/` reusing Linux personality mechanisms (`docs/architecture/personalities/production-grade-personality-plan.md`).

> **Incremental Bring-Up Rule**: Do not attempt to boot a full AOSP smartphone image first. Start with Binder IPC, `ashmem`/`memfd`, and small Bionic userspace binaries, then progressively integrate Android init, graphics, HALs, and ART/Zygote.

---

## 1. Development Work Packages

| Work Package | Development Scope | Acceptance Criteria |
|---|---|---|
| `BH-AND-001` | Linux syscall dependency inventory | Supported & missing ABI matrix |
| `BH-AND-002` | Binder IPC compatibility | Client/server transactions |
| `BH-AND-003` | Binder object ownership, death notifications, thread pools | Concurrent service tests |
| `BH-AND-004` | `ashmem`/`memfd` and shared-memory semantics | Shared buffer tests |
| `BH-AND-005` | Bionic libc and dynamic linker compatibility | Dynamic Android binary runs |
| `BH-AND-006` | Android filesystem and property services | Service startup |
| `BH-AND-007` | Android init and service manager integration | Headless Android userspace |
| `BH-AND-008` | Graphics allocator and Hardware Composer integration | Android-rendered surface |
| `BH-AND-009` | Input, audio, camera, and sensor HAL adaptation | App hardware access |
| `BH-AND-010` | ART, Zygote, and application lifecycle | First Android application |
| `BH-AND-011` | Permission and security policy compatibility | Negative security tests |
| `BH-AND-012` | AOSP-based compatibility image | Install & launch an app |

---

## 2. Architectural Advantage
Android applications execute directly on Bharat-OS's native scheduler, memory management, and capability-secured IPC rather than stacking redundant virtualization layers.
