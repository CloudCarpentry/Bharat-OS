---
title: Offline Fault Diagnostics and Crash Evidence Guide
status: Active
owner: Observability Working Group
last_updated: "2026-12-31"
tags:
  - dev
  - observability
  - diagnostics
see_also:
  - docs/architecture/observability/boot_evidence_contract.md
  - docs/dev/headless-boot-log-contract.md
---

# Offline fault diagnostics and crash evidence guide

`tools/testing/fault_diagnostics.py` is a read-only, offline tool. It reads
retained serial logs and writes a report. It needs Python only; PyYAML is
needed only when you pass `--contract`. It does not run QEMU, Renode, a
compiler, hardware or network services.

## Commands

Single log:

```bash
python3 tools/testing/fault_diagnostics.py \
  --log build/logs/serial.log \
  --target arm64_rtos_mmu_lite_smp_headless \
  --arch aarch64 \
  --profile rtos-mmu-lite \
  --commit "$(git rev-parse --short HEAD)" \
  --ci-run "$GITHUB_RUN_ID" \
  --output build/fault-diagnostics
```

Multiple logs:

```bash
python3 tools/testing/fault_diagnostics.py \
  --log build/logs/arm64.log \
  --log build/logs/riscv64.log \
  --target x86_64_desktop_headless \
  --output build/fault-diagnostics
```

Optional boot contract check:

```bash
python3 tools/testing/fault_diagnostics.py \
  --log build/logs/serial.log \
  --target x86_64_desktop_headless \
  --contract quality/contracts/boot/headless_boot_contract.yaml \
  --output build/fault-diagnostics
```

## Outputs

The `--output` directory contains:

- `fault_report.json`: machine-readable report, including per-log state,
  boot outcome, runtime outcome, evidence quality, panic fields, failure
  events, timeline, crash fingerprints and groups.
- `fault_report.md`: human-readable report. Missing fields are shown as
  `unknown`. Investigation hints are labelled as hypotheses.
- `fault_summary.csv`: one row per retained log for comparison across commits,
  targets, architectures, profiles and CI runs.

## States and exit codes

| State | Meaning | Exit code |
|---|---|---:|
| `NO_FAILURE_OBSERVED` | Evidence shows a complete boot and no unexpected failure. | 0 |
| `FAILURE_OBSERVED` | Positive evidence shows an unexpected boot or runtime failure. | 1 |
| `INCOMPLETE_EVIDENCE` | Evidence is truncated, missing, or lacks required boot completion. | 2 |
| `MALFORMED_EVIDENCE` | Markers or text are malformed, contradictory, or out of order. | 3 |
| `UNSUPPORTED_FORMAT` | Input is binary or not a supported serial text log. | 4 |

For multiple logs, the aggregate state uses the worst state in this order:
`UNSUPPORTED_FORMAT`, `MALFORMED_EVIDENCE`, `FAILURE_OBSERVED`,
`INCOMPLETE_EVIDENCE`, `NO_FAILURE_OBSERVED`.

## What the report separates

- **Boot outcome** and **runtime outcome**. A panic after `BOOT_COMPLETE` is a
  runtime failure; the boot itself still completed.
- **Actual failures** and **expected negative-test or fault-injection
  evidence**. Markers from existing contracts (for example `SMP_STOP:`,
  watchdog test markers, and `USER_EXCEPTION` with `RT_PROGRAMS: ISOLATED`)
  are recorded as expected, not as kernel faults.
- **Observed fields** and **unknown fields**. Panic fields are parsed only when
  a matching line exists in the log. Invalid hexadecimal values stay unknown
  and produce a warning. No register value is invented.
- **Exact** and **heuristic** crash groups. Exact fingerprints use crash
  semantics and architecture. They exclude raw instruction, stack and fault
  addresses. Heuristic fingerprints ignore architecture and numeric details and
  are reported separately.

## Failure categories

`KERNEL_PANIC`, `MEMORY_PROTECTION_FAILURE`, `ILLEGAL_INSTRUCTION`,
`MEMORY_ALLOCATION_FAILURE`, `SMP_STARTUP_FAILURE`, `SCHEDULER_OR_TIMEOUT`,
`IPC_OR_SERVICE_INIT_FAILURE`, `WATCHDOG_OR_RESET`, `RT_DEADLINE_OR_BUDGET`,
`MISSING_BOOT_ARTIFACT`, `EMULATOR_OR_INFRASTRUCTURE`, `UNKNOWN_FAILURE`, and
`INSUFFICIENT_EVIDENCE`.

A missing boot marker never produces a specific kernel fault diagnosis. When
there is no positive failure evidence and the boot is not complete, the
category is `INSUFFICIENT_EVIDENCE`.

## Multiple boots in one log

The tool separates boot sessions only when it finds reliable boot-start
evidence, such as a repeated structured `BOOT_KERNEL_ENTRY`, `BOOT_META`, or
the kernel boot banner. A crash from an earlier session is not correlated with
a later boot. If a crash appears after a reset/reboot line but before a
reliable new boot start, the session is marked `boot_boundary_ambiguous`.

## Limits and safety

Default bounds are 5,000,000 bytes, 100,000 lines, and 4,096 characters per
line. `--max-bytes`, `--max-lines` and `--max-line` can lower these limits.
Oversized input is truncated and marked incomplete. Raw register dumps and
unrestricted log content are not copied into reports; only short bounded
snippets appear.

This tool is an offline evidence analysis tool. It does not qualify runtime or
hardware behavior. Synthetic fixtures verify parser behavior only.
