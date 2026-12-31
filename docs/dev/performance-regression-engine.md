---
title: Offline Performance Regression Engine
status: Draft
owner: Performance / QA
last_updated: 2026-12-31
tags:
  - performance
  - benchmarking
  - regression
  - offline
see_also:
  - ../../quality/benchmarks/README.md
  - ../../quality/benchmarks/performance-regression-policy.example.json
  - ../reviews/BH-PERF-P1-015A.md
---

# Offline Performance Regression Engine

`tools/bench/regression_check.py` compares two retained benchmark JSON reports.
It validates evidence, checks comparability, applies a JSON acceptance policy and
writes JSON, Markdown and CSV reports.

It is **offline only**. It does not build Bharat-OS, start QEMU, use Renode,
flash hardware, use a compiler or change benchmark code. It consumes reports
made by the existing benchmark runners.

**Synthetic fixtures are not Bharat-OS measurements.** Test fixtures under
`quality/tests/tools/fixtures/performance_regression/` contain invented values
and say so in `_fixture_note`.

## Existing benchmark audit

The implementation reuses existing report schemas and the existing
`run_bench_diff` noise-aware judgement. It does not add a second benchmark
runner.

1. **Missing operations are omitted by the old diff.** `tools/bench/run_bench_diff.py`
   `compare()` only keeps names present in `before[0]` and in every boot of both
   sides. Operations that exist on only one side, or only in some boots, are
   dropped. Existing test `test_compares_only_what_both_measured` shows this.
2. **A zero baseline gives a neutral result.** `run_bench_diff.ratio_of()` returns
   `1.0` when the old median is zero, and `judge()` then returns no verdict.
   Existing test `test_nothing_measured_is_no_loss` shows this.
3. **No offline before/after validation existed.** `run_bench_diff.py` builds and
   boots two trees. `run_arch_comparison.py` writes reports and has strict checks
   for the current run, but no engine consumed two retained reports with
   comparability and policy checks.

`tools/bench/regression_check.py` fixes these gaps for offline evidence:
missing or one-boot operations are reported, a zero denominator is invalid
evidence, and operations present on only one side are listed explicitly.

## Supported report formats

### `arch_comparison.json` (primary, mandatory first format)

Produced by `tools/bench/run_arch_comparison.py`. The engine accepts
`schema_version` 1 or 2 with sections `bharat_native`,
`bharat_linux_personality`, `actual_linux` and `rtos_comparison`.

Extracted fields include:

- Top level: commit, host, QEMU version, format and `schema_version`.
- Per scope: target/config id, phase (Native, Bharat-OS Linux personality,
  actual Linux or RTOS peer), architecture, Bharat memory model, execution
  profile (GP, RT, MIX), requested and observed CPU counts, CPU model, QEMU
  machine and version, guest RAM, OS release, RTOS kind, compiler metadata,
  workload metadata, boot count, stages and status.
- Measurements: native operation medians in ns, Linux/RTOS metrics in us,
  optional tail percentiles and sample counts, `most_memory_kib`, `sizes`,
  optional `kernel_image_bytes`, optional `metric_stats` per-boot samples and
  optional `missed` / `deadline_misses` counts.

The engine does not fill missing fields from a board or config table.

### `response_bench.json` (limited support)

Reports from `tools/bench/run_response_bench.py` with a results list are parsed
for operations, tails and missed periods. These reports do not carry QEMU
version, architecture, memory model, guest RAM, QEMU machine or compiler
provenance. The checker reports those fields as missing and the comparison as
`INCOMPARABLE`; it never turns this into `PASS`.

Other result-list reports without sufficient provenance (for example
`run_smp_bench.py`) are not accepted as complete before/after evidence.

### Units

Canonical units come from the existing report schema. An entry may declare an
optional `units` object (for example `{"throughput.ops_per_second": "ops/s"}`
or `{"syscall.getpid": "ms"}`). The engine does not convert units. Different
units between baseline and candidate produce `INCOMPARABLE`.

## Comparability and integrity rules

Each `(target, phase)` scope is compared by its report structure.

- **Exact environment match** requires matching available provenance:
  architecture, memory model, execution profile, requested and observed CPU
  counts, guest RAM, CPU model, QEMU machine, QEMU version, host, compiler
  name/version, workload metadata, runtime workload fields and RTOS peer kind.
- **Different commits are allowed.** They are recorded in `inputs` and
  `summary.changed_commits`; they do not by themselves make reports
  incomparable.
- Missing report/scope provenance, or an environment mismatch, gives
  `INCOMPARABLE` for affected metrics. Missing metadata is never manufactured.
- `UNSUPPORTED` in both reports gives `NOT_MEASURED`. Failed, partial, blocked,
  timeout, not-run or unknown runs give `INVALID_EVIDENCE`.
- Invalid JSON, unsupported schema, duplicate JSON keys, non-finite or negative
  values, zero values where zero is invalid, missing pause/percentile data,
  contradictory percentile ordering (`p50 > p95 > p99` or metric stats out of
  order), an operation present in only some boots, and insufficient configured
  samples or boots give `INVALID_EVIDENCE` where applicable.
- A missing operation on one side is listed in `added_metrics` or
  `removed_metrics`, and in `metrics` with `NOT_MEASURED` unless the policy
  requires it, in which case it is `MISSING_EVIDENCE`.
- Deleted or never-present required operations produce `MISSING_EVIDENCE`, so
  they cannot produce `PASS`.

Result categories:

| Category | Meaning |
|---|---|
| `PASS` | Valid comparison stayed inside the policy. |
| `IMPROVED` | Valid comparison moved in the beneficial direction beyond the threshold. |
| `REGRESSION` | Valid comparison exceeded a policy threshold or budget. |
| `INCOMPARABLE` | Available provenance or units cannot establish equivalent conditions. |
| `INVALID_EVIDENCE` | Malformed, failed, incomplete or contradictory evidence. |
| `MISSING_EVIDENCE` | Required operation or measurement is absent. |
| `NOT_MEASURED` | Optional metric is absent on one side, or both sides are unsupported. |

Strict mode blocks on `REGRESSION`, `INVALID_EVIDENCE`, `INCOMPARABLE` and
`MISSING_EVIDENCE`. `PASS`, `IMPROVED` and `NOT_MEASURED` do not block strict
mode.

## Regression policy format

The policy is JSON, `schema_version` 1. All thresholds are engineering
acceptance policies. They are not proof of real-time behavior. Use
`quality/benchmarks/performance-regression-policy.example.json` as an
**example only**; its thresholds are not approved production limits.

Top-level fields:

- `schema_version`: must be `1`.
- `name`, `description`: text.
- `default`: default settings.
- `metrics`: metric name or wildcard pattern to settings.
- `targets`: target/config id or wildcard to `{default, metrics, budgets}`.
- `budgets`: convenience metric patterns for size or memory limits (same
  setting fields as `metrics`; `max` is accepted as an alias for `max_value`).
- `required_operations`: list of strings or objects.
  Object fields: `target`, `phase` (both default `*` and accept globs), `metric`
  (exact name), optional `min_boots`, optional `min_samples`.
- `deadline_misses`: object or list of objects with `required`, `metric` or
  `metrics` patterns (default `missed`, `missed.*`, `deadline_misses`),
  `max_regression_pct`, `max_absolute_change`, `max_value`, `min_boots`,
  `min_samples`. Deadline-miss metrics are lower-is-better and allow zero.

Setting fields:

| Field | Meaning |
|---|---|
| `direction` | `lower_is_better` (default) or `higher_is_better`. |
| `max_regression_pct` | Maximum allowed worsening percentage. Default is `0.0`. A positive change at or above this limit triggers the policy. |
| `max_absolute_change` | Optional absolute worsening limit in the metric unit. A positive change at or above it triggers the policy. |
| `max_value` | Optional upper budget. Candidate greater than it is a regression. |
| `min_value` | Optional lower floor. Candidate below it is a regression. |
| `min_boots` | Optional minimum boot count, checked when boot count is available. |
| `min_samples` | Optional minimum sample count, checked when sample count is available. |
| `allow_zero` | Optional bool. Zero is invalid for latency, memory, size and throughput unless set; count metrics allow zero by default. |

Resolution order: global `default`, matching target `default`, global metric and
budget patterns (wildcards before exact), target metric/budget patterns, then
matching deadline-miss settings. Required rules can also set `min_boots` and
`min_samples`. Tail metrics (`tail.p50.<op>`, `tail.p95.<op>`, `tail.p99.<op>`)
inherit the base operation's settings unless a more specific `tail.*` key is
given.

A zero baseline is invalid for a ratio even if `allow_zero` is set, except for
count metrics where absolute changes are checked.

## Noise and statistical limits

- When both sides have non-empty per-boot samples (`metric_stats.per_boot` for
  Linux/RTOS metrics, or `median_of_boots_ns` for native/response operations),
  the engine calls `tools/bench/run_bench_diff.judge()` with the policy limit.
  Existing judge semantics apply: the ratio must reach the limit and boots must
  separate (`min(after) > max(before)` or the reverse). Records say
  `boot_samples_noise_aware`.
- When only aggregate medians exist, records say `aggregate` and
  `statistical_confidence_claimed: false`. No confidence interval or
  significance claim is made.
- QEMU timing depends on the host, emulator version and load. These outputs are
  not guarantees of worst-case latency, real-time behavior, bootability or
  production readiness.

## Commands

Linux / WSL:

```bash
python3 tools/bench/regression_check.py \
  --baseline baseline.json \
  --candidate candidate.json \
  --policy quality/benchmarks/performance-regression-policy.example.json \
  --output build/performance-regression \
  --strict
```

Windows PowerShell:

```powershell
python tools/bench/regression_check.py `
  --baseline baseline.json `
  --candidate candidate.json `
  --policy quality/benchmarks/performance-regression-policy.example.json `
  --output build/performance-regression `
  --strict
```

Outputs in the output directory:

- `regression_report.json`: deterministic, sorted machine-readable report.
- `regression_report.md`: human-readable report with comparability, metric,
  added/removed and finding tables.
- `regression_report.csv`: one row per metric record.

Output does not contain timestamps, durations or host paths beyond the input
arguments, so identical inputs and policy produce identical files.

Exit codes:

| Code | Meaning |
|---|---|
| `0` | Analysis ran and there are no strict-blocking findings (or `--strict` was not given). |
| `1` | `--strict` was given and at least one strict-blocking finding exists. |
| `2` | Command, policy, unreadable input or output error. Invalid input JSON is recorded as `INVALID_EVIDENCE` and returns `1` with `--strict`, `0` without it. |

## How Claude and CI can supply reports later

1. Run existing benchmark targets with `tools/bench/run_arch_comparison.py` (or
   an existing per-config CI job) and retain `arch_comparison.json` files.
2. Store a baseline report per target/phase and commit or environment.
3. Produce a candidate report from the new commit on the same host and pinned
   images/toolchains.
4. Pass both reports and a reviewed policy to `regression_check.py --strict`.
5. Publish `regression_report.{json,md,csv}` as CI artifacts. This PR adds no
   mandatory CI gate; add one only after the checker is verified on real
   retained reports.

## Remaining work under #1333

- Run and retain real multi-architecture benchmark reports from QEMU and
  supported hardware; this task does not run them.
- Agree and review real per-target thresholds. The example policy is
  illustrative only.
- Add CI gate wiring after independent verification (no gate in this PR).
- Add richer provenance to response and SMP benchmark reports if they should
  support full strict comparisons.
- Extend evidence formats only as new canonical runners appear.
