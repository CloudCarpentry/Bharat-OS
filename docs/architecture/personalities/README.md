---
title: Personalities Documentation Index
status: active
owner: Architecture Team
last_updated: 2026-04-22
tags:
  - docs
  - architecture
  - personalities
see_also:
  - ../README.md
version: 1.1
---
# Personalities Documentation (Consolidated)

This folder is the canonical architecture location for personality design and planning.

## Core documents

- [Syscall support architecture](../syscall/personality-syscall-support.md), [current registration catalogue](../syscall/personality-syscall-catalogue.md) and [delivery roadmap](../../roadmap/PERSONALITY-SYSCALL-ROADMAP.md): Native, Linux, Android, Windows and POSIX, with per-ABI source evidence and target semantics.

- `personality-layer.md`: architecture model and layering rules.
- `personality-performance-contract.md`: mandatory performance and KPI constraints.
- `roadmap.md`: phased delivery roadmap.
- `zero-translation-roadmap.md`: implementation roadmap for near-zero translation overhead using modern native primitives.
- `multi-arch-personality-roadmap.md`: cross-ISA execution roadmap for Linux and Android personalities on x86_64, arm64, and riscv64.
- `production-grade-personality-plan.md`: executable implementation backlog for production-grade Linux + Android personalities with no-translation-tax gates.
- `../kernel/buec-unified-execution-core.md`: Bharat-OS Unified Execution Core (BUEC) architecture for unified native, Linux, Android, and Windows execution.

## Personality-specific docs

- `linux/` and `linux-*.md`. What works today: [Running Linux Programs](linux/running-linux-programs.md)
- `android/` and `android-*.md`
- `windows-compat-personality.md`: Windows/NT personality architecture (`BH-PT-014`), capability-backed handles, retained lifetimes, and NT syscall matrix.
- `native-personality.md`

## Consolidation policy

- New personality architecture and roadmap docs should be created under this folder.
- Legacy references outside this folder can remain for historical ADR context, but active implementation guidance should link back here.
