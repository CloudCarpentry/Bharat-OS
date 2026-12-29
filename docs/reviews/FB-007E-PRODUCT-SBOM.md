---
title: FB-007E Product-Specific SBOM and Build Dependency Evidence Review
status: Draft
owner: Tooling & Verification Working Group
last_updated: 2026-12-29
tags:
  - docs
  - reviews
  - sbom
  - supply-chain
  - product-delivery
see_also:
  - README.md
  - ../guides/product-sbom.md
  - ../guides/sbom-generation.md
  - ../guides/vulnerability-assessment.md
  - ../roadmap/PRODUCT-DELIVERY-ROADMAP.md
---

# FB-007E Product-Specific SBOM and Build Dependency Evidence Review

**Review Date:** December 29, 2026  
**Scope:** Implement FB-007E / BH-DEL-011B: deterministic offline
product-specific SPDX 2.3 SBOM generation with evidence-based component
inclusion, component-to-artifact mapping, manifest/build evidence consistency,
FB-007D vulnerability assessment integration and a focused TF-PSA-Crypto 1.2.0
report, with synthetic tests and contrasting product fixtures.  
**Status:** Tooling implemented and synthetic tests pass. **Real
product-specific verification is BLOCKED** because no real product build outputs
exist and the environment has no cmake, ninja, clang, lld or QEMU toolchains.  
**Authority:** [AGENTS.md](../../AGENTS.md), [ROADMAP.md](../../ROADMAP.md),
[PRODUCT-DELIVERY-ROADMAP.md](../roadmap/PRODUCT-DELIVERY-ROADMAP.md)

---

## 1. Summary

Added `tools/verify/generate_product_sbom.py`, a standard-library Python CLI
that reads the existing repository-level SPDX SBOM, a product manifest, and
available build/package evidence. It emits:

- A standards-valid SPDX 2.3 product SBOM with stable identifiers,
  deterministic sorting, product and artifact checksums, and only
  evidence-confirmed (`LINKED` or `PACKAGED`) third-party component packages.
- A companion evidence report with all known components classified as
  `SELECTED_IN_PRODUCT_PLAN`, `COMPILED`, `LINKED`, `PACKAGED`,
  `VERIFIED_EXCLUDED`, `UNKNOWN` or `CONFLICTING_EVIDENCE`; component-to-artifact
  mappings; verification checks, conflicts, warnings and missing evidence; and
  product-specific vulnerability assessment buckets.

The implementation is read-only with respect to the product builder, pack
resolver and third-party sources. It reuses FB-007A SPDX schema validation and
FB-007D advisory matching directly; it does not duplicate dependency discovery
or advisory matching.

No kernel, architecture, scheduler, CPU affinity, allocator, network stack,
MQTT/Modbus, CAN/ISO-TP/UDS/DBC, personality, third-party executable source,
crypto/LVGL build implementation, board, linker script, product builder, pack
resolver, global CMake or CI workflow was modified. No mandatory release gate
was added.

## 2. Changed and Added Files

| File | Change |
|---|---|
| `tools/verify/generate_product_sbom.py` | New deterministic offline product SBOM/evidence generator: manifest/artifact/configuration/revision/path safety checks, compile-command and linker-map/archive-member evidence parsing, packaging and selection evidence support, evidence-based classifications, product SPDX 2.3 generation using bundled schema validation, FB-007D integration and focused TF-PSA-Crypto 1.2.0 report, CLI with strict mode and meaningful exit codes. |
| `tools/verify/tests/test_product_sbom.py` | New offline synthetic-fixture suite: all 18 required scenarios, contrasting x86_64 GUI and ARM32 MPU-only headless profiles, packaged mapping, exclusion/link conflict, manifest schema rejection and product identity mismatch. All fixtures are clearly labelled synthetic. |
| `docs/guides/product-sbom.md` | Usage, inputs, evidence classifications, consistency rules, supplemental evidence format, exit codes, vulnerability assessment policy, limitations and blocked real-product verification. |
| `docs/reviews/FB-007E-PRODUCT-SBOM.md` | This review and verification evidence record. |
| `ROADMAP.md` | FB-007E status updated with implementation, review and limitation evidence. |

## 3. Implementation Notes

### Evidence-based classification

- `LINKED` requires a verified product artifact whose linker map or
  archive-member evidence maps a component source/object/archive member to it.
- Source presence, compile commands or CMake target enablement alone cannot
  produce `LINKED`.
- A compiled static archive or object file is `COMPILED`, not linked, unless a
  final artifact's evidence includes it.
- `VERIFIED_EXCLUDED` requires either explicit exclusion/configuration evidence
  with no contradictory build evidence, or complete verified build/link
  evidence covering all final code/firmware artifacts where no component source
  was compiled or linked. Incomplete logs never imply absence.
- `UNKNOWN` preserves uncertain dependencies in the evidence report instead of
  silently removing them.
- `CONFLICTING_EVIDENCE` is used for contradictory selection/build evidence,
  unverified artifact evidence, or build-derived claims under product-level
  conflicts.
- Multiple artifacts per product are supported; one component can be linked
  into several verified artifacts and the SPDX document gets one `CONTAINS`
  relationship per verified artifact.

### Product manifest and evidence consistency

The tool verifies manifest `schema_version == 1`, recomputes the product
identity checksum, verifies declared artifact existence/size/SHA-256, checks
source revision against repository `HEAD` when Git is available, explicitly
marks dirty trees as partial with a `DIRTY_TREE` warning, recomputes the build
configuration fingerprint from the build cache file and generated
configuration header, checks target/pack metadata hashes,
cross-checks build/run manifests and pack reports, and rejects path traversal or
paths escaping the repository root. Artifact packages always use the actual
verified file SHA-256; source archive checksums are never assigned to firmware
binaries.

### SPDX output and reproducibility

The product SPDX document uses the bundled SPDX 2.3 schema through
`generate_sbom.validate_spdx_document`, validates relationship integrity before
writing, assigns stable identifiers from repository-relative component/artifact
paths, sorts packages and relationships deterministically, and supports
`--now` or `SOURCE_DATE_EPOCH`. The reference and evidence outputs are
byte-for-byte deterministic for identical inputs and timestamp.

The evidence report distinguishes `EXACT_VERIFIED`, `PARTIAL`, `PLANNED_ONLY`
and `CONFLICTING_EVIDENCE`. A planned-only catalogue is never described as an
exact binary inventory. Strict mode exits 1 on any non-exact/incomplete
evidence or conflict; non-strict mode exits 1 on integrity conflicts and exits
0 for explicitly marked partial/planned-only/dirty-tree reports.

### Vulnerability assessment integration

The tool calls the existing FB-007D `build_report` on the repository SBOM with
local advisories (default `security/osv` when present, or via `--advisories`).
No advisory matcher was duplicated. Results are split into confirmed-present,
uncertain-inclusion, verified-excluded, missing/incomplete-evidence and
conflicting-evidence buckets. The focused TF-PSA-Crypto 1.2.0 report retains
CVE-2026-115493 assessment even when the product is headless/MPU-only or
suggests crypto is disabled; `product_suppression_applied` and per-component
`suppression_applied` are false. Local modifications do not suppress advisory
findings. No LVGL or TF-PSA-Crypto source or dependency update was made.

## 4. Synthetic Fixture Coverage and Results

Command executed from the repository root:

```bash
python3 -m py_compile tools/verify/generate_product_sbom.py tools/verify/tests/test_product_sbom.py
python3 -m unittest discover -s tools/verify/tests -p 'test_product_sbom.py'
```

Result: **23 tests passed** (0 failures, 0 errors). The 18 required scenarios
covered are:

1. GUI product containing LVGL.
2. Headless product with verified LVGL exclusion.
3. Product containing TF-PSA-Crypto.
4. Planned but not compiled dependency.
5. Compiled static archive not linked into the final artifact.
6. Dependency linked into multiple artifacts.
7. Missing linker-map evidence.
8. Missing build manifest.
9. Artifact checksum mismatch.
10. Source revision mismatch.
11. Conflicting build configuration.
12. Dirty-tree handling.
13. Unknown dependency inclusion.
14. Path traversal (manifest artifact and supplemental evidence).
15. Deterministic output (identical bytes with fixed timestamp).
16. SPDX schema and relationship integrity.
17. Product-specific vulnerability assessment and focused TF-PSA-Crypto report.
18. Strict-mode rejection of incomplete evidence and planned-only inventory.

Supporting tests cover packaged component mapping, exclusion contradicting link
evidence, manifest schema rejection with exit code 2, and product identity
mismatch.

### Contrasting synthetic profiles (Step 10)

Both profiles are **clearly labelled synthetic fixtures**. They use synthetic
bytes in place of binaries, fake target/pack metadata, synthetic compile
commands/linker maps and a synthetic repository SBOM. They are not genuine
product build evidence.

| Property | Synthetic x86_64 GUI profile | Synthetic ARM32 headless profile |
|---|---|---|
| Product pack / target | industrial/monitor / x86_64_desktop_gui_synthetic | automotive/gateway / arm32_rtos_mpu_headless_synthetic |
| Architecture / memory model | x86_64 / MMU_FULL | arm32 / MPU_ONLY |
| Execution profile / runtime | desktop / dynamic | rt / static |
| LVGL inclusion | `LINKED` in synthetic GUI application ELF | `VERIFIED_EXCLUDED` from complete evidence (target switch OFF) |
| TF-PSA-Crypto inclusion | `LINKED` in synthetic kernel ELF | `VERIFIED_EXCLUDED` from complete evidence |
| Inventory status | `EXACT_VERIFIED` (synthetic evidence only) | `EXACT_VERIFIED` (synthetic evidence only) |
| Vulnerability assessment | TF-PSA-Crypto confirmed present with CVE-2026-115493 result `POTENTIALLY_AFFECTED` | TF-PSA-Crypto verified excluded, advisory record still retained as `POTENTIALLY_AFFECTED`; suppressed: false |
| Synthetic SPDX SHA-256 | `973b6285b22bf102c82cb6a20a863f25ee07cb58f6119e5008511df89f4d99ce` | `ac7e60d3ee22eb9a777cddcddc9dfac3193828497d0e46c62ce33ad6aa48d083` |
| Synthetic evidence SHA-256 | `f2db95ed7a7c97d642134d9d23ca3e3aadaf18e45738d059a16ce25f8103acc2` | `6127b8866e448ebe2ba9c07bd29d1ddc871cf6c84654f3b36746c3872a696410` |

The hashes above are from the generated synthetic demo outputs under ignored
`build/fb-007e-synthetic-demo` using `--now 2026-12-29T00:00:00Z`. They are
reproducible from the synthetic fixture code; they are not genuine product
hashes.

### Regression tests

Command executed from the repository root:

```bash
python3 -m unittest discover -s tools/verify/tests -p 'test_*.py'
```

Result: **110 tests passed** (0 failures, 0 errors), covering existing
inventory, provenance, SBOM and vulnerability-assessment tests plus the new
product SBOM suite. No existing test was weakened or skipped.

## 5. Real Product-Specific Verification Status

**BLOCKED.** The environment has no `cmake`, `ninja`, `clang`, `lld` or
`qemu-*` toolchains, and the repository has no genuine product manifest or
product build outputs. Real product-specific
inclusion verification was therefore not executed. The tool reports
`real_product_verification` as blocked in this review and does not claim real
product inclusion evidence.

No genuine application or kernel build artifacts were fabricated or described
as real. Real verification requires available toolchains and genuine product
build/package outputs, including compile commands and linker maps. Existing
product builder and pack resolver manifests do not yet emit per-third-party
component attribution; a separate builder/resolver integration PR is proposed
to emit archive-member/source attribution automatically if needed.

## 6. Scope

- Added-only tooling, tests and documentation:
  `tools/verify/generate_product_sbom.py`,
  `tools/verify/tests/test_product_sbom.py`, `docs/guides/product-sbom.md`,
  `docs/reviews/FB-007E-PRODUCT-SBOM.md`, and the FB-007E row in `ROADMAP.md`.
- No kernel, architecture, scheduler, allocator, network/protocol stack,
  personality, third-party source, crypto/LVGL implementation, board, linker
  script, product builder, pack resolver, global CMake or CI workflow file was
  modified.
- No mandatory release gate was added.

## 7. Architecture

- Preserves layering and ownership: the tool is a read-only verifier/consumer
  in `tools/verify/`; it does not modify product builder planning/building or
  pack resolver resolution.
- Reuses existing SPDX metadata/schema validation and FB-007D advisory matcher
  without duplicate dependency discovery or vulnerability matching.
- Keeps uncertain and excluded component states in the companion evidence report
  while the product SPDX contains only verified evidence-supported
  relationships.

## 8. Security

- Offline operation only; no network access or dependency update.
- Advisory matching is never suppressed by product name, memory model,
  execution profile or personality; local modifications never suppress
  advisories.
- Path safety rejects traversal, outside-root absolute paths and symlink
  escapes for manifest and evidence-declared paths; outside files are never
  read or hashed. Fatal CLI input path errors return exit code 2.
- Artifact checksums are verified against actual bytes; source archive
  checksums are never assigned to firmware/product binaries.
- Conflicts and incomplete evidence are explicit and fail strict mode; no
  capability or trust-boundary code was touched.

## 9. Verification Evidence

| Gate / check | Exact command | Status |
|---|---|---|
| New product SBOM synthetic suite | `python3 -m unittest discover -s tools/verify/tests -p 'test_product_sbom.py'` | PASS (23 tests) |
| Existing inventory/provenance/SBOM/vulnerability regression suite | `python3 -m unittest discover -s tools/verify/tests -p 'test_*.py'` | PASS (110 tests total) |
| Python compile check | `python3 -m py_compile tools/verify/generate_product_sbom.py tools/verify/tests/test_product_sbom.py` | PASS |
| Synthetic contrasting profiles | `ProductFixture` x86_64 GUI and ARM32 MPU-only headless via CLI; statuses `EXACT_VERIFIED` (synthetic labels true) | PASS (synthetic only) |
| Real product-specific build/inclusion verification | N/A: no cmake/ninja/clang/lld/qemu and no real product build outputs | BLOCKED |
| Mandatory five-target QEMU matrix / four-CPU gate | Not applicable: no kernel/arch/scheduler/ABI changes; toolchains absent | BLOCKED (not applicable to tooling-only PR) |
| Docs front-matter/path checks | `python3 tools/docs/check_front_matter.py` and `python3 tools/docs/check_doc_paths.py` filtered for the two new docs | PASS for new docs (no new front-matter or path-drift findings after cleanup) |

## 10. Documentation

- Added [product-sbom.md](../guides/product-sbom.md) with usage, classifications,
  evidence format, consistency checks, exit codes, vulnerability policy and
  limitations.
- Updated [ROADMAP.md](../../ROADMAP.md) FB-007E status with implementation and
  blocked-real-verification evidence.
- Documented the missing product-builder attribution evidence and proposed a
  separate integration task instead of changing builder internals.

## 11. Diff Hygiene

- Only tooling, tests and documentation files are added; `ROADMAP.md` has the
  focused status row update.
- No generated build outputs or generated configuration headers were
  committed. The synthetic demo outputs live under ignored `build/`.
- No third-party files, kernel sources, CMake, CI workflows or unrelated files
  were modified.
