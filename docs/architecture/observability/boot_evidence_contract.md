---
title: Boot_Evidence_Contract
status: Draft
owner: Docs Team
last_updated: "2026-12-31"
tags:
  - docs
see_also: []
---

<!-- SPDX-License-Identifier: MIT -->

# Boot evidence contract v1

The ordered stages are `BOOT_KERNEL_ENTRY`, `BOOT_PLATFORM_READY`, `BOOT_MEMORY_READY`, `BOOT_SCHEDULER_READY`, `BOOT_INIT_MODULE_FOUND`, `BOOT_INIT_ELF_VALIDATED`, `BOOT_INIT_SEGMENTS_MAPPED`, `BOOT_INIT_STACK_READY`, `BOOT_INIT_THREAD_CREATED`, `BOOT_INIT_THREAD_ENQUEUED`, `BOOT_USER_ENTRY_PREPARED`, `BOOT_USER_ENTRY_ATTEMPTED`, `BOOT_USERSPACE_REACHED`, `BOOT_SERVICE_HANDOFF`, and `BOOT_COMPLETE`. Results are `NOT_OBSERVED`, `STARTED`, `SUCCEEDED`, `FAILED`, and `SKIPPED`.

`check_boot_evidence.py` recognizes only exact structured markers and narrow failure expressions. Absence yields `EVIDENCE_INCOMPLETE`, never an inferred root cause. Duplicate, malformed, and out-of-order structured markers are malformed evidence. Raw lines are truncated to 4096 bytes and 128 entries; input processing is capped at one million lines. Memory dumps and secrets are not collected by default.

Completion requires `BOOT_COMPLETE` with `SUCCEEDED`, every mandatory ordered stage accounted for (`SUCCEEDED` or `SKIPPED`), no failed stage, no fatal panic/fault line before completion, and no truncated input. A target that does not support a stage emits `status=SKIPPED` for that stage; it does not omit the stage silently. A caller can pass `--required-stages` only when a target-specific contract explicitly permits a narrower stage set.

Boot completion and runtime outcome are reported separately. A panic or fatal fault after `BOOT_COMPLETE` reports `boot_outcome=succeeded` and `runtime_outcome=failed`, with `result=failed` and exit code 1. An earlier `FAILED` stage followed by `BOOT_COMPLETE` reports `boot_outcome=failed`. A missing mandatory intermediate stage reports `incomplete` with exit code 3. A structured marker cut off by log truncation is malformed evidence.

Usage: `python3 tools/testing/check_boot_evidence.py --log serial.log --arch x86_64 --profile desktop_headless --json-out boot-evidence.json`. Exit codes are 0 satisfied, 1 positively observed failure, 2 malformed evidence, 3 required marker or stage missing/truncated, 4 unsupported configuration, and 5 tool failure.
