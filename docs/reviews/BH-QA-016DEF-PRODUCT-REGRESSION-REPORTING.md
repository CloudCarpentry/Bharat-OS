# BH-QA-016D/E/F — Automated Build Regression and Product Resource Reporting

## Summary

This work connects revision-isolated builds, the existing footprint comparator,
boot-image freshness validation, and canonical run evidence into one optional
qualification workflow. It also adds a standalone product resource report and
a manually dispatched GitHub Actions workflow. No kernel behavior or approved
production budgets were changed, and no mandatory PR build was added.

## Architecture and evidence flow

1. `tools/build/compare_build_revisions.py` resolves two Git revisions and creates a
   detached worktree for each. Each revision builds and packages the same
   selected target in its own build directory. Optional `--smoke` runs the
   target's existing QEMU smoke contract.
2. The helper requires each canonical
   `build/<preset>/manifests/footprint-report.json` and the run manifest.
   It checks report revision and target provenance, actual ELF size and
   SHA-256, configuration compatibility, and (when smoke is requested) the
   run evidence revision, target, required markers, final classification, and
   log artifact.
3. It invokes `tools.build.footprint_comparison`, which delegates to the
   existing `compare_footprint_measurements()` implementation. Git revision
   remains provenance, not a compatibility key.
4. `tools/build/resource_reporting.py` reads the same canonical footprint report,
   run-manifest boot evidence, and revision-specific target YAML. It reports
   measured section/ELF data, configured resources, artifact identity,
   optional capacities, and validated boot-slot occupancy.
5. Deterministic JSON and Markdown summaries, report/run-manifest digests,
   artifact identities, and build logs are written to the caller's new or
   empty output directory. Temporary worktrees are removed after the report is
   generated.

For already-existing evidence, use the existing report comparison CLI and the
new resource-report CLI directly; no rebuild is required.

## Existing mechanisms reused

- Canonical ELF measurement and configuration metadata from packaging.
- `compare_footprint_measurements()` through
  `tools.build.footprint_comparison`.
- Package report Git provenance, separated from compatibility configuration.
- `validate_run_manifest_boot_image()` and the existing boot artifact size,
  alignment, and SHA-256 checks.
- Existing target run-memory capacity, footprint region validation, target
  YAML, run manifest, QEMU runner, required boot markers, and QEMU evidence.
- Existing PR-fast and nightly target workflows; neither matrix was expanded.

## WP1 — Genuine baseline/candidate comparison

Developer command:

```bash
python3 -m tools.build.compare_build_revisions \
  --baseline-revision <BASE_COMMIT> \
  --candidate-revision <CANDIDATE_COMMIT> \
  --target riscv32_rtos_mpu_small_headless \
  --output-dir build/product-regression-report \
  --smoke
```

The initial target allowlist is `riscv32_rtos_mpu_small_headless` and
`x86_64_desktop_gui`. Omitting `--smoke` builds and packages both revisions but
reports smoke as `NOT_RUN`. The command does not overwrite a non-empty output
directory or build in the active checkout.

An authentic pair was built and booted:

| Evidence | Baseline | Candidate |
|---|---|---|
| Revision | `6c8e86813e3836c770b37a3b4137296cb3034271` | `aef883e6829863af487f4dfe89c5b1169a661402` |
| Target | `riscv32_rtos_mpu_small_headless` | `riscv32_rtos_mpu_small_headless` |
| Configuration compatibility | `PASS` | `PASS` |
| ELF file | 639,580 bytes; SHA-256 `50cac0f38f168175624c1a9510ca1e5d17b43e8c3ec239c6ae9bec8bf8ece1e6` | Same size and SHA-256 |
| QEMU smoke | `PASS`, 21/21 required markers | `PASS`, 21/21 required markers |
| Boot image file | 125,692 bytes; identity SHA-256 verified | 125,692 bytes; identity SHA-256 verified |
| Boot-slot evidence | `NOT_CONFIGURED` in the older target definition | `PASS`: 126,976 aligned of 131,072 bytes; 4,096 bytes headroom |

Toolchain evidence was Clang 18.1.3 for C/ASM, GNU C++ 13.3.0, LLD 18.1.3,
`riscv32-elf.cmake` SHA-256
`fc8df28281455178b01f6651c1f15ce36595fe6cf758a7a4c7613fb251307ec3`, and
QEMU 8.2.2 (`Debian 1:8.2.2+ds-0ubuntu1.20`). Both builds used Release
optimization (`-O3 -DNDEBUG`), matching `-ffreestanding`, non-PIE compiler
settings, `-nostdlib` linker settings, and matching resolved product options.
The comparison confirmed matching product configuration.

Measured ELF and RAM deltas were zero: executable code 477,172 bytes, read-only
data 37,304 bytes, initialized data 724 bytes, BSS 346,232 bytes, static
lower-bound RAM 870,876 bytes, physically occupied RAM 870,876 bytes, and
Flash storage requirement 515,204 bytes. Per-CPU storage was unavailable.
Both target configurations specify 3,932,160 bytes of run RAM. No Flash
capacity was present in the evidence.

No growth thresholds were supplied, so the comparator's internal compatibility
result was `PASS`, while the overall comparison correctly remained
`REPORT_ONLY`. The revisions differ, but these commits contain tooling and
qualification changes rather than a kernel-size change; the zero delta is an
actual measurement, not a claimed optimization.

The baseline actually produced the same init-module file size and hash, but
its older target definition did not declare the compact boot slot. Its aligned
occupancy and headroom are therefore unknown, not zero. The candidate's
package-time and pre-launch checks validated its size, alignment, capacity,
and hash.

Example excerpt from the actual machine-readable result:

```json
{
  "status": "REPORT_ONLY",
  "target": "riscv32_rtos_mpu_small_headless",
  "smoke_status": "PASS",
  "thresholds": {},
  "comparison": {
    "comparison_status": "PASS",
    "deltas": {
      "text_bytes": 0,
      "bss_bytes": 0,
      "packaged_file_bytes": 0,
      "static_lower_bound_ram_bytes": 0
    }
  },
  "candidate_resources": {
    "status": "REPORT_ONLY",
    "metrics": {
      "kernel_elf_file_bytes": 639580,
      "physically_occupied_ram_bytes": 870876,
      "configured_run_ram_bytes": 3932160
    },
    "artifacts": {
      "boot_program": {
        "status": "PASS",
        "artifact_size_bytes": 125692,
        "aligned_artifact_bytes": 126976,
        "slot_capacity_bytes": 131072,
        "remaining_headroom_bytes": 4096
      }
    }
  }
}
```

## WP2 — Product resource reporting

Standalone report command for existing build evidence:

```bash
python3 -m tools.build.product_resource_report \
  --footprint-report build/<preset>/manifests/footprint-report.json \
  --run-manifest build/<preset>/manifests/run-manifest.json \
  --target-yaml delivery/targets/qemu/riscv32_rtos_mpu_small_headless.yaml \
  --format markdown
```

Use `--format json` for machine output. The report includes ELF file size,
text/rodata/data/BSS, CPU count, per-CPU storage when measured, configured
reservations and known subtotal, static lower-bound RAM, physically occupied
RAM, Flash storage requirement, available target/region capacities, utilization
only when capacity is known, boot file size/hash/aligned occupancy/capacity/
headroom, and relevant build configuration/options.

Unknown reservation components keep the reservation total unknown. Unknown
runtime allocations stay `null`/`unknown`; they are not treated as zero.
Missing Flash capacity does not produce utilization or headroom. The measured
3,932,160-byte target run-memory capacity is identified as target/region
evidence, not silently presented as a board-wide RAM limit. The current report
does not infer a Flash capacity from the ELF.

Low-headroom warnings are opt-in only:

```bash
python3 -m tools.build.product_resource_report \
  --footprint-report build/<preset>/manifests/footprint-report.json \
  --run-manifest build/<preset>/manifests/run-manifest.json \
  --target-yaml delivery/targets/qemu/riscv32_rtos_mpu_small_headless.yaml \
  --low-ram-headroom-bytes <APPROVED_WARNING_BYTES> \
  --low-boot-headroom-bytes <APPROVED_WARNING_BYTES>
```

The output includes each explicit warning threshold; a warning is not an
invented production budget or a new mandatory failure gate.

## WP3 — Opt-in CI reporting

`.github/workflows/footprint-regression-report.yml` is triggered only by
`workflow_dispatch`. It accepts a baseline revision, candidate revision,
representative target, optional smoke run, optional approved growth limits,
and optional headroom warning values. It creates read-only GitHub content
access, disables checkout credential persistence, fetches the requested
history, and does not use `pull_request_target` or run automatically on PRs.

One selected target means two isolated builds per dispatch. QEMU smoke is
optional and off by default. The workflow adds the readable result to
`GITHUB_STEP_SUMMARY` and uploads JSON, Markdown, and build logs. `REPORT_ONLY`
is non-failing, configured threshold failure returns non-zero, and unavailable
evidence remains `BLOCKED`. Existing PR Fast and nightly gates are unchanged;
no duplicate mandatory build matrix was introduced.

## Verification

| Check | Result |
|---|---|
| `python -m pytest -q tools/build/tests quality/tests/tools` | **PASS** — 406 passed, 6 skipped |
| Focused comparison/resource/footprint/boot tests | **PASS** — 37 passed |
| `python3 tools/agents/verify.py --changed-files ...` | **PASS** — applicable agent, layer, display, asset, and scheduler checks; ABI check skipped because no ABI files changed |
| `python3 tools/run_qemu_matrix.py --headless --smoke --all-arch` | **PASS** — x86_64, ARM64, ARM32 MMU-Lite, RISC-V 64, and RISC-V 32 MMU-Lite all `BOOT_PASS` |
| Genuine two-revision compact RV32 MPU build and QEMU smoke | **PASS** — 21 required markers for each exact revision; reports are `REPORT_ONLY` because no growth limits were supplied |
| New GitHub Actions YAML | **PASS** — parsed; only manual dispatch, `contents: read`, no persisted checkout credentials |
| `git diff --check` | **PASS** for LF files; `BUILD.md` retains the repository's existing CRLF line endings |
| Repository-wide documentation path check | **FAIL (pre-existing drift)** — 2,337 stale references remain; no findings in the new review document |
| Hosted secret scanning / coordinated CodeQL-review validation | **NOT AVAILABLE** in this session; local common-secret-pattern scan found no matches |

The generated evidence above is from real revision builds and QEMU runs.
Synthetic fixtures are confined to tests and do not appear as product
measurements.

## Remaining limitations

- Only the compact RV32 MPU target was used for the genuine revision pair;
  x86_64 is supported by the workflow but was not qualified in this run.
- The baseline predates compact boot-slot metadata, so its slot capacity,
  aligned occupancy, and headroom cannot be compared historically.
- Per-CPU storage, configured stack/heap/DMA/firmware reservations, dynamic
  runtime allocations, and Flash capacity remain unavailable in the authentic
  evidence and are shown as unknown.
- CI is manual and report-only without approved thresholds. It is not a PR gate
  and does not post a PR comment.
- The workflow requires a reachable pair of Git revisions and the relevant
  cross-toolchain; otherwise it reports `BLOCKED`.
