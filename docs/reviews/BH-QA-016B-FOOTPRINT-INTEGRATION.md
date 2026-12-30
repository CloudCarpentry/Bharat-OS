# BH-QA-016B — Real Build Footprint Comparison Integration

## Summary

The package stage now attaches configuration metadata to the ELF measurement
already generated for `manifests/footprint-report.json`. The developer CLI
compares those reports by calling the existing
`compare_footprint_measurements()` implementation. It does not create budgets
or a mandatory CI gate.

## Report metadata sources

| Field | Source |
|---|---|
| Architecture | Measured ELF architecture |
| Board and target | Resolved target YAML |
| Memory profile | Exactly one resolved `BHARAT_PROFILE_*` CMake option, checked against `generated/include/bharat_config.h` |
| Personality | `BHARAT_PERSONALITY_PROFILE` CMake cache value, required to match the resolved target |
| CPU count | `BHARAT_MAX_CORES`, then `BHARAT_LOGICAL_CPU_COUNT`, then resolved run CPU count |
| Compiler | Generated CMake C/C++/ASM compiler IDs and versions plus their reported version strings |
| Toolchain | Configured `CMAKE_TOOLCHAIN_FILE` basename and SHA-256 content digest |
| Linker settings | Configured `CMAKE_LINKER`, or generated Ninja `-fuse-ld` selection resolved through the configured compiler; linker identity/version and CMake linker flags |
| Build options | Resolved `BHARAT_*` options and CMake build type/compiler/linker flags, compiler targets and linker identity; path-valued output/tool settings are omitted |
| Revision provenance | Git `HEAD` and tracked-worktree dirty state, stored separately from compatibility metadata |

If authoritative configuration evidence is missing or disagrees, the package
report retains the measured ELF and sets `configuration` to unavailable with a
`configuration_error`; the comparator consequently returns `BLOCKED`. Build
and output directory names are not compatibility fields.

## Developer command

```bash
python3 -m tools.build.footprint_comparison \
  --baseline build/baseline/manifests/footprint-report.json \
  --candidate build/candidate/manifests/footprint-report.json \
  --max-text-growth "$APPROVED_TEXT_GROWTH_BYTES" \
  --max-bss-growth "$APPROVED_BSS_GROWTH_BYTES" --format json
```

The `APPROVED_*` values are intentionally supplied by the product owner; this
change does not introduce default or production memory budgets.

Omit all `--max-*-growth` flags for a report-only comparison. Supported
thresholds are text, BSS, per-CPU storage, packaged ELF size, and static
lower-bound RAM. Equality with a threshold passes. Exit codes are `0` for
threshold `PASS` or unbudgeted `REPORT_ONLY`, `1` for `FAIL`, and `2` for
`BLOCKED`/unavailable evidence.

Example human output from synthetic unit-test measurements (not a kernel
measurement):

```text
Status: REPORT_ONLY
Comparison: PASS
Thresholds: none (report-only)
text_bytes: 0
rodata_bytes: 0
data_bytes: 0
bss_bytes: 0
packaged_file_bytes: 0
```

Machine output is stable JSON (`--format json`) and includes the comparator's
status, deltas, exceeded/blocked reasons, explicit thresholds, and baseline /
candidate revision provenance.

## Verification

- `python3 -m pytest -q tools/build/tests/test_footprint.py tools/build/tests/test_footprint_comparison.py` — **PASS**, 38 tests.
- `python3 -m pytest -q tools/build/tests` — **PASS**, 91 passed, 1 pre-existing test skipped.
- `python3 tools/agents/verify.py --changed-files ...` — **PASS**; agent-config, layer-reference, display-tier, UI-asset, and scheduler-ownership checks passed; syscall ABI check skipped because no ABI files changed.
- `python3 tools/run_qemu_matrix.py --headless --smoke --all-arch` — **PASS**; all five canonical targets emitted their required boot markers.
- Packaging each of the five canonical architecture targets produced complete configuration metadata without `configuration_error`.
- An authentic report-only self-comparison of the regenerated x86_64 report returned `REPORT_ONLY` with zero deltas; the same report with `--max-text-growth 0` returned `PASS`.
- Build-directory normalization, generated-profile consistency, report-only revisions, threshold equality/failure, and blocked CLI status are covered by synthetic tests.
- **Real before/after qualification: BLOCKED.** Only one compatible regenerated report is available. The previously existing report lacked configuration metadata, and no trustworthy baseline with the new metadata was available; no revision-to-revision memory change is claimed.

## Limitations

- The workflow is intentionally manual and opt-in; production budgets and PR gating remain future work.
- Toolchain identity includes its configured file content; compiler/linker binaries are identified by their generated CMake identity and version output, not binary hashes.
- Per-CPU measurement can remain unavailable; a configured per-CPU threshold correctly blocks the comparison.
- This integration does not compare changes in non-ELF package artifacts as memory metrics beyond the comparator's existing packaged-file measurement.
