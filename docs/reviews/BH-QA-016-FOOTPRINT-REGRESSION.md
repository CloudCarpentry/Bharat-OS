# BH-QA-016 — Kernel Memory Footprint Regression Verification

## Investigation

`compare_footprint_measurements()` in `tools/build/elf_measurement.py` used
`.get(field, 0)` for required section and top-level metrics. A missing metric
was therefore treated as a measured zero and could produce a false reduction
or pass a configured growth threshold. The helper also did not compare the
reports' ELF architectures or any optional product-configuration metadata.

The caller search found no production call sites: only
`tools/build/tests/test_footprint.py` invokes the comparator. Packaging emits
individual footprint reports, but no current in-repository caller compares a
baseline report against a candidate. The existing helper therefore does not
currently gate PR regressions.

## Implementation

The existing comparator is retained. It now:

- Requires architecture and the measured `.text`, `.rodata`, `.data`, `.bss`,
  packaged-file, Flash, physical-RAM, and static-lower-bound-RAM sizes to be
  present as non-negative integers. Zero is accepted as a measured value;
  booleans, negative values, strings, floats, nulls, and missing values are
  invalid.
- Requires a reservations object. Per-CPU storage can be unavailable when no
  per-CPU limit is configured, but a configured limit with missing or null
  per-CPU measurements returns `BLOCKED`.
- Returns `BLOCKED` with reasons and null deltas for incomplete, malformed,
  or incompatible evidence. Invalid thresholds are also blocked.
- Reports deltas for every supported metric: executable code, read-only data,
  initialized data, BSS, per-CPU storage, Flash storage, physically occupied
  RAM, static lower-bound RAM, and packaged ELF size.
- Requires matching architecture and complete nested `configuration`
  metadata in both reports. It validates board, target, memory profile,
  personality, CPU count, compiler, toolchain, and build options. Missing,
  unavailable, partial, or differing fields block the comparison. Git
  revision is intentionally not compared.

The report schema remains additive; no measurement generation, packaging,
kernel, or ABI code changed. Existing threshold parameters and PASS/FAIL
semantics are preserved for valid measurements.

## Regression test results

Synthetic fixtures cover identical and reduced measurements, growth within and
over thresholds, all reported deltas, missing baseline/candidate fields,
measured zero, malformed and negative sizes, architecture mismatch, board,
memory-profile, personality, CPU-count, compiler, toolchain and build-option
mismatches, partial configuration metadata, different Git revisions with
matching configuration, and unavailable per-CPU storage with a configured
limit. Results: `tools/build/tests/test_footprint.py` passed (31 tests), and
the complete `tools/build/tests` suite passed (84 passed, 1 skipped).
`python3 tools/agents/verify.py --changed-files ... --linters-only` passed all
applicable repository gates. The five-target headless QEMU smoke matrix passed
all five target boot-marker checks.

These are synthetic comparison fixtures, not measurements from a built
kernel. No product memory budget or mandatory build matrix was added.

## Remaining limitations

- The comparator remains without a production/CI caller. A future focused
  change should define how a PR's baseline and candidate measurement reports
  and their configuration metadata are supplied to this helper.
- Current `measure_elf_regions()` output does not itself populate the required
  `configuration` object; callers must supply that metadata before comparison.
- Static measurements still do not estimate dynamic runtime allocations;
  those remain explicitly unknown in the existing measurement schema.
