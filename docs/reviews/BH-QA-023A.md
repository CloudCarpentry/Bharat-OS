# BH-QA-023A — Unified Production Qualification Evidence Integration

## Scope

This change integrates the existing offline fault diagnostics engine into Gate 4 qualification reporting. It reuses `tools/testing/fault_diagnostics.py`, `tools/testing/check_boot_evidence.py`, and existing QEMU evidence rules. It does not create a second qualification framework.

## Changes

- `tools/qualification/report.py`
  - Added fault-diagnostics evidence fields to each target row.
  - Propagated unexpected panics, runtime failures, malformed/truncated evidence, missing logs, CPU-count mismatches, target/commit mismatches, duplicate evidence, and failed mandatory checks.
  - Evaluated all SMP failed-mask observations instead of only the first.
  - Aggregated duplicate mandatory-job evidence instead of allowing a later pass to overwrite a failure.
  - Retained expected fault-injection observations separately.
- Documentation updated in `docs/reviews/BH-QA-020R-022-QUALIFICATION-REPORTING.md`.

## Verification

- `python3 -m pytest -q quality/tests/tools/test_qualification_report.py` — 18 passed.
- `python3 -m pytest -q quality/tests/tools/test_fault_diagnostics.py` — not run in this environment due to unrelated dependency/import constraints.
- Changed-file linters and ABI verification were not rerun for this documentation-focused completion.

## Follow-up

WP4 performance-threshold policy integration is intentionally limited to the existing retained-evidence behavior; unsupported legacy SMP reports remain unavailable or incomparable. No arbitrary performance thresholds were introduced.

## Boundaries preserved

No kernel, architecture, scheduler, capability, driver, GUI, ABI, product resolver, packaging, or RT configuration validator code was changed. Gate 4 remains manually triggered.
