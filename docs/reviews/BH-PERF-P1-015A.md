---
title: "BH-PERF-P1-015A: Offline Performance Regression Engine Review"
status: Review
owner: Performance / QA
last_updated: 2026-12-31
tags:
  - performance
  - regression
  - benchmark
  - review
see_also:
  - ../dev/performance-regression-engine.md
  - ../../quality/benchmarks/performance-regression-policy.example.json
---

# BH-PERF-P1-015A: Offline Performance Regression Engine Review

Parent issue: **#1333 — BH-PERF-P1-015**. This work is an engineering
recommendation (P0 quality). It is not merged proof of performance.

## Summary

Added `tools/bench/regression_check.py`, an offline checker that consumes two
retained benchmark JSON reports, validates evidence and comparability, applies
a JSON policy and writes deterministic JSON, Markdown and CSV reports.

No Bharat-OS build, cross-compiler, Clang, LLD, QEMU, Renode or hardware was
used. No kernel, scheduler, IPC, memory, personality, GUI, board, syscall ABI,
pack resolver or product planning file was modified. No existing benchmark
runner was modified. Open PRs were checked before this work; only unrelated
PR #1418 was open, and no shared existing tool or workflow file was changed.

**Synthetic warning:** all numbers in the test fixtures and tests are invented
to test the checker. They are not Bharat-OS measurements. The repository has no
retained `arch_comparison.json` or `response_bench.json` report under version
control, so real-evidence verification was not possible in this task.

## WP1 audit findings (confirmed and reproduced)

| Finding | Evidence | Result |
|---|---|---|
| Operations missing from one or more boots are omitted by the old diff | `run_bench_diff.compare()` selects names only in `before[0]` and all boots. Existing test `test_compares_only_what_both_measured` and new `test_existing_bench_diff_gaps_are_reproduced`. | Confirmed |
| A zero baseline gives a neutral ratio | `run_bench_diff.ratio_of()` returns `1.0` when old is zero; `judge()` returns no verdict. Existing `test_nothing_measured_is_no_loss` and new reproduction test. | Confirmed |
| No offline before/after validation from retained reports alone | `run_bench_diff.py` builds/boots two trees; `run_arch_comparison.py` reports one run or merges a run, but has no two-report comparability and policy checker. | Confirmed |

The new checker handles these cases: one-sided and one-boot operations are
listed or marked invalid, zero denominators are `INVALID_EVIDENCE`, and required
operations are checked even when both reports omit them.

## Implementation

### New files

- `tools/bench/regression_check.py`
  - Report loader with duplicate-key detection, schema checks and SHA-256 input
    provenance.
  - `arch_comparison.json` parser (schema 1/2) for all four sections, evidence
    metadata, native operations, Linux/RTOS metrics, metric stats, tails,
    memory/sizes, optional kernel image size and optional deadline misses.
  - Limited `response_bench.json` result-list support. Missing provenance is
    reported and yields `INCOMPARABLE`.
  - Comparability engine for architecture, memory model, CPU count and observed
    CPU count, CPU model, QEMU version and machine, guest RAM, execution profile,
    workload, runtime workload, host, compiler, RTOS peer and units.
  - Integrity checks for invalid JSON, duplicate keys, unsupported schema,
    non-finite/negative/zero values, contradictory percentiles/stats, operations
    missing from some boots, failed/partial/blocked statuses and insufficient
    samples/boots.
  - Policy engine for metric thresholds, absolute thresholds and budgets,
    direction, required operations, minimum samples/boots, target overrides,
    tail inheritance and deadline-miss checks.
  - Reuses `tools/bench/run_bench_diff.judge()` for per-boot noise-aware checks.
  - Deterministic JSON, Markdown and CSV renderers with strict exit handling.
- `quality/tests/tools/test_regression_check.py`: 53 focused host-only pytest
  cases, using synthetic fixtures plus canonical repository config/operation
  names with synthetic values.
- `quality/tests/tools/fixtures/performance_regression/`: four synthetic fixtures
  labelled `SYNTHETIC FIXTURE` / `SYNTHETIC TEST POLICY`.
- `quality/benchmarks/performance-regression-policy.example.json`: example policy
  labelled `EXAMPLE ONLY`, not approved thresholds.
- `docs/dev/performance-regression-engine.md`: user and policy documentation,
  Linux/WSL and PowerShell commands, exit codes, limitations and future CI use.

### Behaviour summary

- Result categories: `PASS`, `IMPROVED`, `REGRESSION`, `INCOMPARABLE`,
  `INVALID_EVIDENCE`, `MISSING_EVIDENCE`, `NOT_MEASURED`.
- Added and removed metrics appear in `added_metrics` / `removed_metrics` and in
  the main metric list.
- Different commits are recorded and allowed. Environment mismatches and missing
  provenance are `INCOMPARABLE`.
- Strict mode blocks on regressions, invalid evidence, incomparable comparisons
  and missing required evidence.
- Aggregate comparisons are labelled as aggregate with no statistical confidence
  claim. Per-boot comparisons are labelled noise-aware and reuse existing judge
  semantics. Neither claims a real-time guarantee.

## Test coverage map (WP6)

| Required scenario | Covering test(s) |
|---|---|
| Successful comparison | `test_successful_comparison_and_different_commits_allowed` |
| Regression | `test_detected_performance_regression` |
| Improvement | `test_performance_improvement` |
| Boundary thresholds | `test_boundary_threshold_values` |
| Missing operations | `test_deleted_required_operation_prevents_false_pass`, `test_missing_baseline_measurement_for_required_candidate_operation` |
| New operations | `test_new_operation_only_in_candidate_is_reported` |
| Zero denominator | `test_zero_denominator_is_invalid` |
| Negative latency | `test_negative_latency_is_invalid` |
| NaN and infinity | `test_nan_and_infinity_are_invalid` (2 cases) |
| Invalid JSON | `test_invalid_json_report_and_strict_exit` |
| Duplicate operation ids | `test_duplicate_operation_identifiers_are_invalid` |
| Different units | `test_different_measurement_units_are_incomparable` |
| Architecture mismatch | `test_incompatible_architecture_is_incomparable` |
| CPU count mismatch | `test_different_cpu_count_is_incomparable` |
| QEMU model/version mismatch | `test_different_qemu_cpu_model_is_incomparable`, `test_different_qemu_version_is_incomparable` |
| Memory profile mismatch | `test_different_memory_profiles_are_incomparable` (2 cases) |
| Missing environment metadata | `test_missing_environment_metadata_is_incomparable` (2 cases) |
| Partial and failed runs | `test_partial_and_failed_benchmark_runs_are_invalid` (6 cases) |
| Insufficient samples/boots | `test_insufficient_samples_are_invalid`, `test_insufficient_boots_are_invalid` |
| Invalid percentile ordering | `test_invalid_percentile_ordering_is_invalid`, `test_contradictory_metric_stats_ordering_is_invalid` |
| Kernel size regression | `test_kernel_image_size_regression` |
| Memory consumption regression | `test_memory_consumption_regression`, `test_budget_max_value_exceeded` |
| Higher-is-better throughput | `test_higher_is_better_throughput_regression_and_improvement` |
| Deterministic output | `test_deterministic_output_for_identical_inputs` |
| Strict-mode exit status | `test_strict_mode_exit_status_and_output_files`, `test_invalid_json_report_and_strict_exit` |
| Required deletion prevents false PASS | `test_deleted_required_operation_prevents_false_pass` |
| Workload mismatch | `test_incompatible_workload_configuration_is_incomparable` (2 cases) |
| One-boot missing operation | `test_operation_missing_from_one_boot_is_not_omitted` |
| Response report support | `test_response_bench_report_is_ingested_but_missing_provenance_is_reported` |
| Target overrides / absolute thresholds / deadline misses | `test_target_specific_threshold_override`, `test_absolute_threshold_triggers_below_percentage_threshold`, `test_deadline_miss_checks` |
| Policy and fixture hygiene | `test_policy_validation_rejects_bad_values`, `test_example_policy_is_labelled_as_example_and_loads`, `test_synthetic_fixtures_are_labelled_as_synthetic`, `test_canonical_repository_config_and_metric_names_are_accepted`, `test_existing_bench_diff_gaps_are_reproduced` |

## Verification evidence

| Check | Command | Status |
|---|---|---|
| New focused tests | `python3 -m pytest -q quality/tests/tools/test_regression_check.py` | PASS (53 passed) |
| Existing benchmark tooling tests | `python3 -m pytest -q quality/tests/tools/test_bench_comparison.py quality/tests/tools/test_response_bench.py quality/tests/tools/test_smp_bench.py quality/tests/benchmark/test_hmem_bench_runner.py` | PASS (48 passed, 17 subtests passed) |
| Syscall ABI check | `python3 tools/abi/syscall_abi.py --check` | PASS |
| Changed-file linters | `python3 tools/agents/verify.py --changed-files <task files> --linters-only` | PASS |
| Example policy smoke | `python3 tools/bench/regression_check.py ... --policy quality/benchmarks/performance-regression-policy.example.json --strict` on synthetic baseline/candidate | PASS (exit 0) |
| Real retained benchmark report validation | No retained `arch_comparison.json` / `response_bench.json` evidence in repository; execution out of scope | BLOCKED |
| Multi-architecture build/QEMU benchmark execution | Not permitted for this offline task | NOT_RUN |
| Mandatory CI gate | Intentionally not added in this PR | NOT_RUN |

No failures were observed. No fallback or skip was used to make a failing check
pass.

## Boundaries and diff hygiene

- Only new files for this task are staged: checker, tests, synthetic fixtures,
  example policy and two docs. The existing uncommitted BH-BENCH-024 work in the
  shared worktree is not part of this change.
- No kernel C/assembly, CPU startup, scheduler, IPC, memory/HMEM, personality,
  GUI, board, syscall ABI, pack resolver or product planning files were changed.
- No QEMU, cross-compiler, Clang or other native toolchain was installed or
  repaired.
- No runtime, hardware-qualified, production-ready or speed/size claim is made
  from the synthetic fixtures or offline checker.

## Remaining work under #1333

1. Run multi-architecture benchmarks and retain real reports as baselines.
2. Review real target-specific thresholds and replace the illustrative example
   policy with approved values.
3. Add a CI gate only after independent verification on real reports.
4. Add required provenance to response/SMP reports if they must support strict
   comparisons.
