# BH-QA-020R / 021 / 022 — Qualification Reporting

## Scope and trigger policy

Gate 4 remains manually triggered with `workflow_dispatch` only. Do not add a schedule, push trigger, pull-request trigger, or other automatic qualification trigger. The workflow gathers evidence and generates reports only after a maintainer starts a run.

The report aggregation job runs even if qualification jobs fail or are skipped. A failed mandatory qualification remains a failed workflow conclusion after reporting; a report-generation failure is separately visible in the Actions summary and job logs.

## Reports and evidence

The aggregation job produces:

- `qualification-report.json`: normalized evidence, coverage, provenance, check results, limitations, and historical comparisons.
- `qualification-summary.json`: concise machine-readable status and failed/blocked targets.
- `qualification-report.md`: detailed Actions-friendly report.
- `qualification-report.html`: standalone report with embedded styling and no network or frontend dependencies.
- `site/`: static Pages dashboard with the latest report and a historical index when prior reports are available.
- `evidence/`: selected raw job evidence and logs, not build directories.

QEMU target artifacts retain canonical boot evidence and logs, footprint reports, run manifests, and product-resource reports. Other job artifacts retain structured test results, benchmark output, reproducibility hashes, and selected logs. Missing, malformed, duplicate, stale, or incompatible evidence is reported as a limitation or a blocked check; it is never promoted to a pass.

The artifact names include the Actions run ID and commit SHA. Evidence and reports are retained for 90 days. The retention period can be changed through the `retention-days` values in the workflow.

## Status meanings

| Status | Meaning |
|---|---|
| `PASS` | The required check ran and its available evidence passed. |
| `FAIL` | A mandatory check or measured target failed. |
| `BLOCKED` | The check could not be verified because evidence was missing, malformed, stale, or otherwise insufficient. |
| `NOT_RUN` | The check was not executed in this qualification run. |
| `UNSUPPORTED` | The configured target or feature is not supported by the tested configuration. |
| `REPORT_ONLY` | An informational measurement, such as a benchmark or footprint without a verified memory budget, has no qualification threshold. |

Skipped mandatory steps and host suites with skipped tests become `BLOCKED`. A host suite with no executed tests cannot pass. A single-CPU target reports SMP failed-mask qualification as `NOT_RUN`; multi-CPU targets require observed CPU-count and failed-mask evidence.

## Historical comparison

The workflow attempts to download the newest retained report artifacts from earlier completed Gate 4 runs. If none exist, the report labels the run an initial baseline. If earlier runs exist but their report artifacts cannot be retrieved, history is marked `BLOCKED`, not baseline.

Footprint comparisons reuse `tools/build/elf_measurement.py` and require matching target, architecture, board, memory/personality profile, CPU count, compiler/toolchain, build options, and QEMU version. Boot-image headroom changes are reported where both measurements are available. Incompatible values are explained rather than compared.

SMP benchmark comparisons reuse `tools/bench/run_bench_diff.py` and require matching benchmark commit provenance, host, timing mode, workload scope, target, CPU count, boot count, and emulator version. Results are informational; this workflow does not define or invent performance thresholds. QEMU timings do not establish hardware performance.

## GitHub Actions summary and optional Pages

The report job appends a concise overview to `GITHUB_STEP_SUMMARY`, including overall status, commit, architecture counts, mandatory gate results, failed/blocked targets, and available resource deltas. It then links the retained report artifact.

Pages publishing is off by default. A maintainer must select the `publish_pages` option when manually starting Gate 4. The repository must already have GitHub Pages configured with GitHub Actions as its deployment source. If Pages configuration cannot be confirmed, the Pages job records a warning and skips deployment; Actions summaries and artifacts remain available. No repository Pages settings are changed by this workflow.

The Pages job is separately scoped to `pages: write` and `id-token: write`; qualification jobs have read-only repository permissions. Only the generated static report and history are deployed. Raw logs and build evidence are not published to Pages.

## Commands

Run the complete qualification and reporting flow manually from **Actions → Gate 4 / Nightly Qualification → Run workflow**. For local report-generation tests:

```bash
python3 -m pytest -q quality/tests/tools/test_qualification_report.py
python3 tools/qualification/report.py --help
```

The workflow's report-generation commands can also be run against downloaded evidence:

```bash
python3 tools/qualification/report.py download-history \
  --output build/qualification-history \
  --current-run-id "$GITHUB_RUN_ID" \
  --repository "$GITHUB_REPOSITORY" \
  --limit 10
python3 tools/qualification/report.py generate \
  --repo-root . \
  --artifacts build/qualification-artifacts \
  --history-dir build/qualification-history \
  --output build/qualification-report \
  --run-id "$GITHUB_RUN_ID" \
  --run-attempt "$GITHUB_RUN_ATTEMPT" \
  --branch "$GITHUB_REF_NAME" \
  --revision "$GITHUB_SHA" \
  --started-at "$(gh api "repos/$GITHUB_REPOSITORY/actions/runs/$GITHUB_RUN_ID" --jq .run_started_at)" \
  --workflow-result "prepare-matrix=$PREPARE_RESULT" \
  --workflow-result "qualification-qemu=$QEMU_RESULT" \
  --workflow-result "reproducibility-check=$REPRODUCIBILITY_RESULT" \
  --workflow-result "performance-gate=$PERFORMANCE_RESULT" \
  --workflow-result "host-sanitizers-and-valgrind=$HOST_TEST_RESULT" \
  --summary-path "$GITHUB_STEP_SUMMARY"
```

Install the repository's normal Python tooling dependencies first; the GitHub-hosted workflow installs `python3-yaml` for matrix and report processing. The CLI writes GitHub step outputs only when `GITHUB_OUTPUT` is available.

## Current limitations

- Reports describe only checks actually configured in the Gate 4 workflow and evidence those jobs emit. This workflow does not add new ABI, isolation, or negative-test qualification suites.
- Per-CPU storage and some RAM/flash capacities may remain unknown when canonical build evidence does not provide them.
- Historical comparisons are limited to retained report artifacts; the workflow does not create GitHub Releases or publish installation images.
- Pages deployment requires repository configuration and explicit opt-in for each run. No live dashboard is claimed until a deployment succeeds.
- Test fixtures are synthetic host-test data and are not represented as a real qualification result.

## BH-QA-023A — Unified Production Qualification Evidence Integration

Gate 4 target rows now retain offline fault-diagnostics evidence from the same retained `boot.log` used for QEMU and SMP evidence. The report adds separate fields for boot outcome, runtime outcome, evidence quality, first observed failure, failure category, panic count, crash fingerprint, last successful stage, and expected fault-injection status.

A retained unexpected panic overrides a successful QEMU classification. A boot that succeeds followed by a runtime failure is reported as a target failure while preserving the successful boot status. Missing CPU-count evidence, malformed QEMU evidence, stale or mismatched target/commit identity, duplicate evidence, and failed mandatory checks are reconciled to `BLOCKED` or `FAIL`; they are not promoted to `PASS`. Multiple SMP failed-mask observations are evaluated together, so a later nonzero mask is not hidden by an earlier zero mask.

Expected fault-injection markers are retained separately and do not become unexpected production crashes. Synthetic host fixtures remain clearly distinguished from real qualification evidence. Raw panic dumps and unrestricted logs are not published in dashboard outputs.

Performance regression evidence continues to use the offline regression checker where the retained benchmark format is supported. Unsupported legacy SMP reports remain reported as unavailable or incomparable evidence rather than being forced through an incompatible schema. WP4 performance-threshold policy integration remains documented as a follow-up where an approved policy is not supplied.
