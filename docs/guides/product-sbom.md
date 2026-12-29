---
title: Product-Specific SPDX 2.3 SBOM and Build Dependency Evidence
status: Draft
owner: Tooling & Verification Working Group
last_updated: 2026-12-29
tags:
  - docs
  - guides
  - sbom
  - supply-chain
  - product-delivery
see_also:
  - ../reviews/FB-007E-PRODUCT-SBOM.md
  - ../guides/sbom-generation.md
  - ../guides/vulnerability-assessment.md
  - ../guides/vendor-provenance.md
  - ../roadmap/PRODUCT-DELIVERY-ROADMAP.md
---

# Product-Specific SPDX 2.3 SBOM and Build Dependency Evidence

`tools/verify/generate_product_sbom.py` builds a deterministic, offline,
product-specific SPDX 2.3 SBOM and a companion evidence report from verified
Bharat-OS product build and packaging evidence. It implements FB-007E /
BH-DEL-011B.

> **Scope statement:** The companion evidence report is the authoritative
> inclusion assessment. The product SPDX document lists only components
> confirmed present in verified product artifacts (`LINKED` or `PACKAGED`).
> Planned, compiled-only, excluded, unknown and conflicting components are
> preserved in the evidence report, not silently dropped. This tool is not a
> legal compliance certificate and does not prove the absence of vulnerabilities.

## Overview

The generator is a read-only consumer of existing tooling:

- [generate_sbom.py](../../tools/verify/generate_sbom.py) (FB-007A) supplies
  SPDX schema validation, stable identifier assignment and deterministic
  serialization.
- [vulnerability_report.py](../../tools/verify/vulnerability_report.py)
  (FB-007D) supplies the existing offline OSV matcher. No duplicate advisory
  matcher exists in the product tool.
- The repository-level SPDX SBOM supplies known third-party component metadata.
- The product manifest supplies product identity, source provenance, target and
  pack hashes, configuration fingerprint, artifact checksums and qualification
  metadata.
- Build manifests, run manifests, pack reports, footprint reports, compile
  commands, linker maps and archive-member evidence provide inclusion evidence.
- Optional supplemental JSON evidence supplies planning selections, archive
  member attribution or independent packaging attribution where existing build
  infrastructure does not yet emit it.

No kernel, architecture, scheduler, allocator, network stack, protocol stack,
personality, third-party source, crypto/LVGL build implementation, board,
linker script, product builder, pack resolver, global CMake or CI workflow is
modified. The tool is not wired into mandatory release gates.

## Usage

Run from the repository root:

```bash
python tools/verify/generate_product_sbom.py \
    --manifest build/product-manifest.json \
    --repository-sbom build/sbom/bharat-os.spdx.json \
    --output build/sbom/product.spdx.json \
    --evidence-output build/sbom/product-evidence.json
```

On Windows, use `python` instead of `python3` and the same script path with
Windows separators. Linux, WSL and Windows use the same Python code. The tool
does not access the network.

Useful options:

- `--repo-root PATH` overrides the repository root.
- `--evidence-file PATH` supplies optional supplemental evidence JSON.
- `--compile-commands PATH`, `--build-manifest PATH`, `--run-manifest PATH`,
  `--pack-report PATH`, `--footprint-report PATH` override discovered inputs.
- `--linker-map MAP` or `--linker-map ARTIFACT=MAP` adds linker map evidence.
  The option may be repeated.
- `--advisories PATH` selects a local OSV file or directory inside the
  repository root. When omitted, `security/osv` is used if it exists.
- `--max-advisory-age-days N` applies FB-007D advisory database freshness.
- `--now RFC3339` sets a deterministic timestamp. `SOURCE_DATE_EPOCH` is also
  honored when `--now` is omitted.
- `--strict` exits 1 unless the inventory is `EXACT_VERIFIED` and all evidence
  is complete and consistent.
- `--quiet` suppresses the human-readable summary on standard error.

Standard outputs are the product SPDX JSON and the companion evidence JSON. A
deterministic human-readable summary is printed to standard error unless
`--quiet` is given.

### Exit codes

| Exit code | Meaning |
|---|---|
| `0` | No evidence integrity conflict. In non-strict mode, partial, planned-only, unknown or dirty-tree evidence is explicitly reported and does not fail. In strict mode, only complete `EXACT_VERIFIED` evidence passes. |
| `1` | Evidence integrity conflict (manifest/artifact/configuration/revision/selection conflict, path traversal or SPDX-unverified claim) or any strict-mode violation. Reports are still written with explicit conflict markers. |
| `2` | Fatal input, manifest schema, repository SBOM schema or generated SPDX validation error. |

Vulnerability findings do not by themselves set this generator's exit code.
They are reported with the FB-007D result taxonomy and summary. Evidence
integrity and strict mode set the exit code. The FB-007D report summary retains
its own exit-code recommendation.

## Component inclusion classifications

Every known third-party component from the repository SBOM receives one
classification in the companion evidence report:

| Classification | Meaning |
|---|---|
| `SELECTED_IN_PRODUCT_PLAN` | Explicit product plan/configuration selection exists, but no compiled or linked evidence was found. This is planned-only, not binary proof. |
| `COMPILED` | Compile evidence or archive-member evidence exists, but no linker map or packaging evidence places the component in a final product artifact. A compiled static archive is not proof of linking. |
| `LINKED` | A verified artifact's linker map or archive-member evidence attributes a component object to that final product artifact. |
| `PACKAGED` | Packaging evidence maps the component to a verified product artifact (for example, independently packaged third-party files). |
| `VERIFIED_EXCLUDED` | Explicit selection/configuration evidence excludes the component with no contradictory compile/link/pack evidence, or complete verified build/link evidence for all final artifacts contains no compiled or linked source for it. |
| `UNKNOWN` | Evidence is absent or insufficient to decide inclusion or exclusion. Uncertain dependencies are preserved. |
| `CONFLICTING_EVIDENCE` | Evidence is contradictory or depends on an unverified artifact or conflicted product identity. |

Rules enforced:

- Source-file presence or CMake target enablement alone never produces
  `LINKED`.
- A compiled static archive or object file is classified `COMPILED` unless a
  final artifact's linker map or archive-member evidence includes it.
- Absence is never inferred from incomplete build logs. Without explicit
  exclusion evidence, `VERIFIED_EXCLUDED` requires complete verified build
  evidence: compile commands, linker maps for every final code/firmware
  artifact, verified artifact checksums, verified configuration fingerprint,
  verified target/pack metadata and no evidence conflicts.
- Multiple artifacts per product are supported. A component can be linked into
  more than one artifact; the report records every artifact path and the SPDX
  document emits one `CONTAINS` relationship per verified artifact.
- Only `LINKED` and `PACKAGED` components with verified artifacts are included
  as component packages in the product SPDX document.

## Inputs and discovery

Required inputs:

- `--manifest`: product manifest with schema version 1, compatible with the
  existing product builder schema (`product`, `provenance`, `artifacts`,
  `included_components`, `excluded_components`, `product_identity_sha256`,
  `execution`).
- `--repository-sbom`: repository-level SPDX 2.3 JSON SBOM from FB-007A.

Discovered or optional evidence:

- The build manifest, run manifest and pack report beside the product manifest,
  plus an optional footprint report, unless overridden.
- A compile commands database in the declared build directory or beside the
  manifest, unless overridden.
- Linker map files declared as manifest artifacts, declared by the build
  manifest, named in supplemental evidence, passed with `--linker-map`, or
  discovered in the declared build directory (the conventional kernel map and
  other map files).
- Supplemental evidence JSON with fields such as `linker_maps`,
  `archive_members`, `compiled_sources`, `packaged_files`,
  `component_selection`, `compile_commands`, standard manifest overrides and
  `configuration_sha256`.

### Supplemental evidence format

The optional evidence file is versioned by a top-level `schema_version` (1 is
accepted when present). Synthetic fixtures must set `synthetic_fixture: true`
and a truthful `note`.

Example fields:

```json
{
  "schema_version": 1,
  "synthetic_fixture": false,
  "component_selection": [
    {
      "component": "third_party/lvgl",
      "status": "EXCLUDED",
      "switch": "BHARAT_UI_LVGL",
      "value": "OFF",
      "evidence": "target configuration and product plan exclude LVGL"
    }
  ],
  "linker_maps": [
    {
      "path": "build/product/kernel/kernel.map",
      "artifact": "build/product/kernel/kernel.elf"
    }
  ],
  "archive_members": [
    {
      "archive": "libfoo.a",
      "artifact": "build/product/kernel/kernel.elf",
      "members": [
        {
          "member": "foo.o",
          "component": "third_party/foo",
          "sources": ["third_party/foo/src/foo.c"]
        }
      ]
    }
  ],
  "compiled_sources": [
    {
      "component": "third_party/lvgl",
      "artifact": "build/product/lib/libgui_lvgl.a",
      "sources": ["third_party/lvgl/upstream/src/lv_init.c"]
    }
  ],
  "packaged_files": [
    {
      "component": "third_party/lvgl",
      "artifact": "build/product/packaged/init_module.bin",
      "files": ["share/lvgl/assets.bin"]
    }
  ]
}
```

Selecting `COMPILED` through `compiled_sources` or `archive_members` never
creates a final-image claim. `packaged_files` maps an independently packaged
component to a verified artifact. `component_selection` is plan/configuration
evidence; it conflicts with compile/link/pack evidence if it claims exclusion
while build evidence proves presence.

## Verification and consistency checks

The tool verifies and records explicit pass/fail/conflict results for:

- Product manifest schema compatibility (`schema_version == 1`).
- Product identity checksum recomputed from the manifest identity payload.
- Artifact existence, size and actual SHA-256 against manifest values.
- Source revision consistency against the current repository `HEAD` when a
  Git repository is present.
- Dirty-tree status; a dirty tree is explicitly marked and cannot produce
  `EXACT_VERIFIED`.
- Build configuration fingerprint recomputed from the build cache file and
  the generated configuration header with the existing product manifest
  formula.
- Target YAML and pack metadata hashes where available.
- Build manifest, run manifest and pack report target/arch/board/pack/artifact
  consistency and pack problems.
- Repository-relative path safety. Path traversal, absolute paths outside the
  repository and symlink escapes are rejected with `UNSAFE_PATH`; files outside
  the repository are never hashed or read. Fatal CLI input paths outside the
  repository return exit code 2.

Artifact packages in the product SPDX always carry the actual verified file
SHA-256. A source archive checksum is never assigned to a firmware binary or
product artifact.

Do not combine outputs from different commits or configurations. Conflict
records name the exact mismatch and affected components become
`CONFLICTING_EVIDENCE`; no apparently verified product SBOM is produced for
those claims.

## Product inventory statuses

| Status | Meaning |
|---|---|
| `EXACT_VERIFIED` | All manifest metadata, artifacts, configuration and available source-revision evidence verified; build evidence complete; every known component has a resolved evidence-based classification; no conflicts, warnings, missing evidence, unknown components or planned-only components. |
| `PARTIAL` | Evidence is missing, stale or uncertain, but no hard conflict exists. Only evidence-supported relationships are claimed. |
| `PLANNED_ONLY` | No component is proven present in final artifacts and at least one component is only selected in the product plan. It is explicitly not an exact binary inventory. |
| `CONFLICTING_EVIDENCE` | Hard evidence conflicts exist. The report preserves conflict details; strict and non-strict runs exit 1. |

The human summary and evidence JSON clearly distinguish these states. A
planned-only or partial product must not be described as an exact binary
inventory.

## Product-specific vulnerability assessment

When local advisories are available, the tool calls the existing FB-007D
`build_report` over the repository SBOM and maps its per-component results onto
the product inclusion classifications. The evidence report contains:

- `confirmed_present`: `LINKED`/`PACKAGED` components with FB-007D results.
- `uncertain_inclusion`: planned-only or compiled-only components.
- `verified_excluded`: excluded components; advisory matching records are
  retained, not hidden.
- `missing_or_incomplete_evidence`: unknown components and product evidence
  gaps.
- `conflicting_evidence`: conflicted components.
- `focused_tf_psa_crypto_1_2_0`: a focused TF-PSA-Crypto 1.2.0 / CVE-2026-115493
  report derived from the existing FB-007D matcher.

The TF-PSA-Crypto 1.2.0 assessment is never suppressed solely because the
product name, memory model, execution profile or personality suggests crypto
is disabled. Whether the component is actually in the product is determined
only from inclusion evidence. Advisory applicability investigation and any
remediation are a separate security-maintenance task. This tool does not modify
or upgrade LVGL or TF-PSA-Crypto.

## Current limitations and blocked real-product verification

- The existing product builder and pack resolver do not yet emit per-third-party
  component source/archive attribution in their manifests or linker maps. Real
  builds can consume the compile commands database and linker maps when those
  outputs exist, but full automatic attribution may need a separate builder/resolver
  integration PR. This PR documents the missing evidence and does not modify
  builder internals.
- Real product-specific verification is **BLOCKED** in the current cloud
  environment because cmake, ninja, clang, lld and QEMU toolchains are absent
  and no genuine product build outputs exist. The implementation is demonstrated
  with clearly labelled synthetic fixtures only. Synthetic results are never
  evidence of genuine product inclusion.
- Source revision consistency can only be checked when the repository has Git
  metadata. In a non-Git fixture, revision state is recorded as
  `NOT_AVAILABLE_NO_GIT_REPOSITORY` rather than invented.
- Advisory matching inherits FB-007D limitations: `GIT` ancestry and
  `ECOSYSTEM` ordering remain review-only without authoritative offline proof.

## Tests

Offline synthetic fixture tests are in:

```bash
python3 -m unittest discover -s tools/verify/tests -p 'test_product_sbom.py'
```

The suite covers all 18 required cases (GUI LVGL inclusion, headless verified
LVGL exclusion, product TF-PSA-Crypto inclusion, planned but not compiled,
compiled archive not linked, multiple-artifact linking, missing linker map,
missing build manifest, artifact checksum mismatch, source revision mismatch,
conflicting build configuration, dirty tree, unknown inclusion, path traversal,
deterministic output, SPDX schema/relationship integrity, product vulnerability
assessment and strict-mode rejection) plus contrasting x86_64 GUI and ARM32
MPU-only headless synthetic profiles, packaged mapping, exclusion/link conflict,
manifest schema rejection and product identity mismatch.

Existing inventory, provenance, SBOM and vulnerability-assessment regression
tests remain under the same test directory and are run with:

```bash
python3 -m unittest discover -s tools/verify/tests -p 'test_*.py'
```
