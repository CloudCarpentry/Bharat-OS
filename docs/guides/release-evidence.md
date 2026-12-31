---
title: Release Evidence and Attribution Bundle (FB-007F)
status: Draft
owner: Tooling & Verification Working Group
last_updated: 2026-12-29
tags:
  - docs
  - guides
  - sbom
  - supply-chain
  - release
see_also:
  - ../reviews/FB-007F-RELEASE-EVIDENCE.md
  - ../guides/product-sbom.md
  - ../guides/sbom-generation.md
  - ../guides/vulnerability-assessment.md
  - ../guides/vendor-provenance.md
  - ../roadmap/PRODUCT-DELIVERY-ROADMAP.md
---

# Release Evidence and Attribution Bundle (FB-007F)

`tools/verify/generate_release_bundle.py` assembles a deterministic, offline
release evidence bundle from existing Bharat-OS supply-chain tooling. It
implements FB-007F. A standalone verifier,
`tools/verify/verify_release_bundle.py`, detects modified, missing or mismatched
evidence after packaging.

> **Scope statement:** This bundle is factual repository and build evidence only.
> It is not a legal compliance conclusion, certification or commercial
> compliance statement, and it does not prove the absence of vulnerabilities.
> Missing evidence is never reported as `PASS`.

## Bundle layout

```text
RELEASE-MANIFEST.json
RELEASE-NOTES.md
THIRD-PARTY-NOTICES.txt
SHA256SUMS
LICENSES/
sbom/
  product.spdx.json
  product-evidence.json
provenance/
  source-provenance.json
  license-inventory.json
  product-manifest.json
security/
  vulnerability-report.json
qualification/
  test-results.json
  footprint-report.json
  release-readiness.json
```

Every file except `RELEASE-MANIFEST.json` and `SHA256SUMS` is listed in
`SHA256SUMS` and in `RELEASE-MANIFEST.json` `evidence_files` with a SHA-256 and
size. `LICENSES/` contains license texts deduplicated by SHA-256, with component
attribution in the manifest.

## Usage

Run from the repository root:

```bash
python tools/verify/generate_release_bundle.py \
    --manifest build/product-manifest.json \
    --repository-sbom build/sbom/bharat-os.spdx.json \
    --output-dir release-evidence \
    --now 2026-12-29T00:00:00Z \
    --zip
```

On Windows, use `python` instead of `python3` and Windows separators. The tool
is offline and uses only the Python standard library.

Useful options:

- `--repo-root PATH` overrides the repository root.
- `--release-version VERSION` overrides the product version (default: product
  manifest version, otherwise `UNKNOWN`).
- `--license-dir DIR` selects the directory scanned by the license inventory
  (default: `third_party`).
- `--provenance-dir DIR` selects the directory scanned by the provenance
  verifier (default: `--license-dir`).
- `--source-archive COMPONENT=ARCHIVE` may be repeated for provenance checks.
- `--evidence-file PATH` supplies supplemental FB-007E evidence JSON.
- `--test-results PATH` supplies host/QEMU/real-hardware test evidence JSON.
- `--advisories PATH` selects a local OSV file or directory (default:
  `security/osv` when present).
- `--max-advisory-age-days N` applies FB-007D advisory freshness policy.
- `--now RFC3339` sets a deterministic timestamp. `SOURCE_DATE_EPOCH` is
  honored when `--now` is omitted.
- `--zip` writes a deterministic ZIP archive beside the output directory.
- `--zip-output PATH` selects the archive path and implies `--zip`.
- `--strict` exits 1 on any non-PASS gate, synthetic evidence, warning, missing
  evidence, unresolved licensing obligation or conflict.
- `--quiet` suppresses the human-readable summary on standard error.

The output directory must not exist or must be empty. Existing archives are not
overwritten.

### Exit codes

| Exit code | Meaning |
|---|---|
| `0` | Bundle generated with no integrity conflict. Non-strict mode may contain labelled `PARTIAL`, `NOT_RUN`, `BLOCKED` or synthetic results. |
| `1` | Integrity conflict or strict-mode violation. |
| `2` | Fatal CLI, input, schema or path-safety error. |

## Standalone verifier

```bash
python tools/verify/verify_release_bundle.py \
    --bundle release-evidence \
    --repo-root . \
    --zip release-evidence.zip \
    --strict
```

The verifier checks required files, SHA-256 sums, path safety, manifest
consistency, bundled product/provenance identity, artifact hashes, qualification
readiness and the optional ZIP archive. Findings are split into integrity and
strict severities. Integrity failures exit 1; fatal input or filesystem errors
exit 2.

## Qualification states

Gate statuses are `PASS`, `FAIL`, `BLOCKED`, `NOT_RUN`, `PARTIAL` and
`UNKNOWN`. Missing evidence never becomes `PASS`. Synthetic fixture evidence is
clearly labelled and makes real product qualification `BLOCKED`.

Gate IDs:

- `build`
- `packaging`
- `product_sbom_completeness`
- `dependency_provenance`
- `vulnerability_assessment`
- `host_testing`
- `qemu_testing`
- `real_hardware_testing`
- `memory_and_resource_budgets`
- `licensing_review`

## TF-PSA-Crypto 1.2.0 advisory preservation

The TF-PSA-Crypto 1.2.0 advisory assessment is preserved from FB-007D and is
never suppressed because of product name, memory model, execution profile or
personality. The bundle records `advisory_preservation` in
`qualification/release-readiness.json`.

## Real product verification status

Real product verification remains **BLOCKED**: no cmake, ninja, clang, lld or
QEMU toolchains and no genuine product outputs are available in this
environment. Synthetic fixtures are clearly labelled and are not genuine
product evidence. The implementation is demonstrated with 30 synthetic tests
covering both x86_64 GUI and ARM32/RISC-V-class MPU-only headless profiles.

## Tests

```bash
python3 -m unittest discover -s tools/verify/tests -p 'test_release_bundle.py'
```

All verify tests:

```bash
python3 -m unittest discover -s tools/verify/tests -p 'test_*.py'
```
