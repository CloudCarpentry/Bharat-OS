---
title: "BH-OBS-007A: Boot Evidence Integrity, Kernel Crash Analysis and Offline Fault Diagnostics"
status: Implemented
owner: Observability Working Group
last_updated: "2026-12-31"
tags:
  - review
  - observability
  - diagnostics
see_also:
  - docs/architecture/observability/boot_evidence_contract.md
  - docs/dev/fault-diagnostics.md
---

# BH-OBS-007A engineering review

Parent issues: #807 and #802. This review does not close the parent epics.

## Scope

Implemented files:

- `tools/testing/check_boot_evidence.py`: hardened boot completion rules and
  separated boot outcome from runtime outcome.
- `tools/testing/check_boot_log.py`: malformed `BOOT_EVT` session/incarnation
  values now fail closed instead of raising an unhandled exception.
- `tools/bench/boot_timing.py`: fatal panic/fault lines and truncated input now
  invalidate timing evidence.
- `tools/testing/fault_diagnostics.py`: new offline diagnostic engine and CLI.
- `quality/tests/test_boot_evidence.py`: regression tests for false-positive
  evidence cases.
- `quality/tests/tools/test_fault_diagnostics.py`: focused offline tests for
  boot evidence, panic parsing, classification, timeline, fingerprints, CSV,
  Markdown and CLI behavior.
- `tools/bench/tests/test_boot_timing.py`: fatal evidence regression test.
- `quality/fixtures/diag/successful_x86_64_boot.log`: updated to account for
  all mandatory ordered stages.
- `docs/architecture/observability/boot_evidence_contract.md`: behavioral
  update for mandatory stages and separated boot/runtime outcome.
- `docs/dev/fault-diagnostics.md`: usage guide.

No kernel C or assembly, scheduler, process/thread management, memory
management, fault runtime, service lifecycle, syscall ABI, driver, GUI or
benchmark regression engine file was modified. No second boot verification
framework was added: the new tool imports and reuses
`check_boot_evidence.py` stage rules and `check_boot_log.py` contract checks.

## Confirmed false-positive evidence defect: before and after

The baseline checker decided success only from `BOOT_COMPLETE` plus the absence
of malformed markers. It ignored a later panic, an earlier failed stage,
missing mandatory stages and a truncated trailing marker. These are synthetic
logs used to demonstrate the checker defect (not runtime qualification data).

Commands used:

```bash
git show HEAD:tools/testing/check_boot_evidence.py > build/fd-demo/old_check.py
python3 build/fd-demo/old_check.py --log build/fd-demo/<case>.log \
  --arch x86_64 --profile desktop_headless
python3 tools/testing/check_boot_evidence.py --log build/fd-demo/<case>.log \
  --arch x86_64 --profile desktop_headless
```

| Synthetic log case | Baseline result and exit code | Current result and exit code |
|---|---|---|
| `BOOT_COMPLETE` then `PANIC: Translation fault after boot` | `succeeded`, exit 0 | `failed`, exit 1; `boot_outcome=succeeded`, `runtime_outcome=failed` |
| `BOOT_SCHEDULER_READY status=FAILED` then `BOOT_COMPLETE` | `succeeded`, exit 0 | `failed`, exit 1; `boot_outcome=failed` |
| `BOOT_COMPLETE` with `BOOT_MEMORY_READY` missing | `succeeded`, exit 0 | `incomplete`, exit 3; `missing_mandatory_stages=[BOOT_MEMORY_READY]` |
| `BOOT_COMPLETE` then truncated `[BH-DIAG] BOOT_STA` | `succeeded`, exit 0 | `malformed`, exit 2; `evidence_quality=malformed` |

`boot_timing.py analyze` also returned exit 0 for the panic-after-completion
case before the change. It now reports `evidence_valid=false` and exit 2
because `anomalies.fatal_evidence` contains the fatal line.

## Implementation summary

### WP1 — Boot evidence integrity

- Completion now requires all mandatory ordered stages (`SUCCEEDED` or
  `SKIPPED`), no failed stage, no fatal panic/fault before completion, and no
  truncated input. `--required-stages` is available only for an explicit
  target-specific stage subset.
- A later panic is reported as a runtime failure while the completed boot
  remains `boot_outcome=succeeded`.
- Truncated structured markers and oversized lines are malformed or truncated
  evidence, never success.
- `check_boot_log.py` records malformed `BOOT_EVT` integer fields as a
  forbidden marker and exits fail instead of crashing.

### WP2 — Structured panic parser

`parse_panics()` reads only fields present in serial output. It covers the
header block emitted by `core/kernel/src/fault_diag.c`, x86_64 trap/CPU state
dumps, ARM64 trap/CPU state dumps, RISC-V 64 and RISC-V 32 dumps, and
breadcrumbs. Missing fields stay `None`/`unknown`. Invalid hexadecimal values
produce a warning and stay unknown. Multiple CPU panic records are kept
separately.

### WP3 — Failure classification

The classifier uses explicit expressions from existing kernel print sites,
panic output and boot contracts. It supports all requested categories. It
separates actual unexpected faults from expected negative-test and
fault-injection evidence from existing contracts (`SMP_STOP:`, watchdog test
markers, `USER_EXCEPTION` with `RT_PROGRAMS: ISOLATED`). A missing marker alone
produces `INSUFFICIENT_EVIDENCE`, never a specific kernel fault diagnosis.

### WP4 — Offline timeline

Each session contains line-numbered events for boot stages, service readiness
markers, panics, failures, resets/reboots and relevant preceding evidence.
Sessions split only on reliable boot-start evidence. A crash after a reset but
without a new boot start is marked `boot_boundary_ambiguous`.

### WP5 — Crash signature and grouping

Exact fingerprints use crash semantics and architecture, and exclude raw
instruction, stack and fault addresses. Heuristic fingerprints ignore
architecture and numeric details and are reported separately. Groups collect
commits, targets, profiles, architectures, CI runs and log counts. Duplicate
records are flagged and not double-counted as unique occurrences.

### WP6 — CLI and reports

`tools/testing/fault_diagnostics.py` accepts repeated `--log`, metadata
options, optional `--contract`, bounded input limits and `--output`. It writes
`fault_report.json`, `fault_report.md` and `fault_summary.csv`. States are
`NO_FAILURE_OBSERVED`, `FAILURE_OBSERVED`, `INCOMPLETE_EVIDENCE`,
`MALFORMED_EVIDENCE` and `UNSUPPORTED_FORMAT`. Exit codes are 0, 1, 2, 3 and 4
in that order. Markdown output escapes pipes and control characters. Reports
include short bounded snippets only, not full raw log lines or memory dumps.

### WP7 — Automated verification

`quality/tests/tools/test_fault_diagnostics.py` adds focused tests for:
healthy boots, panic after completed boot, failed stage then completion,
truncated and missing-stage logs, malformed markers, missing/binary/empty logs,
structured panic fields for x86_64/ARM64/RISC-V 64/RISC-V 32, missing and
invalid fields, multiple CPU panic records, duplicate records, expected fault
injection markers, failure categories, timeline sessions and ambiguity,
deterministic fingerprints, address-independent fingerprints, grouping across
commits/targets/profiles/CI runs, separate heuristic grouping, CLI exit codes,
JSON/Markdown/CSV outputs, redaction, deterministic reports and missing
metadata. `quality/tests/test_boot_evidence.py` and
`tools/bench/tests/test_boot_timing.py` add regression coverage for the
original false-positive cases.

## Verification evidence

Environment: local workspace with Python 3.12 and workspace-local pytest and
PyYAML (`build/host-tools/pylib`). Per the task boundaries, QEMU, Clang, LLD
and Renode were not installed or used.

| Gate | Command | Status |
|---|---|---|
| Focused tests | `PYTHONPATH=build/host-tools/pylib:$PWD python3 -m pytest quality/tests/tools/test_fault_diagnostics.py quality/tests/test_boot_evidence.py tools/bench/tests/test_boot_timing.py quality/tests/tools/test_check_boot_log.py -q` | PASS |
| Python syntax | `python3 -m py_compile tools/testing/check_boot_evidence.py tools/testing/check_boot_log.py tools/bench/boot_timing.py tools/testing/fault_diagnostics.py` | PASS |
| Changed-file linters | `python3 tools/agents/verify.py --changed-files ... --linters-only` | PASS (see final report) |
| ABI verification | `python3 tools/abi/syscall_abi.py --check` | PASS (no ABI changes) |
| Diff hygiene | `git diff --check` | PASS |
| Runtime QEMU/compiler verification | not applicable to this offline-only task | NOT_RUN |

## Limitations and honesty notes

- Test fixtures are synthetic except for repository fixtures explicitly named
  in tests. Synthetic fixtures verify parser and reporting behavior only. They
  do not claim runtime, hardware or emulator qualification.
- Existing repository fixture `quality/fixtures/boot/pass_x86_64_headless.txt`
  does not contain every required marker of the current boot contract. The
  new tests do not rely on it as a passing contract example; they use a
  synthetic complete contract log for that check and use `fail_panic.txt` to
  verify positive panic detection.
- The pre-existing shell test `tools/testing/test_check_boot_log.sh` reports
  unrelated baseline failures (`pass_x86_64_headless.txt` missing
  `USER_INIT: EXECUTABLES_OK` and `test_structured_events.py` valid-log case).
  These were observed before this change and were not altered as part of this
  task.
- Panic format support is limited to formats verified in the repository source
  and fixtures. Unknown future formats remain unknown.
- The tool cannot prove a missing log or absent marker means hardware failure;
  it reports incomplete or insufficient evidence.
