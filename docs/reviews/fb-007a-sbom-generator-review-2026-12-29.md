---
title: FB-007A / BH-DEL-011A Repository-Level SPDX SBOM Generator Review
status: Draft
owner: Tooling & Verification Working Group
last_updated: 2026-12-29
tags:
  - docs
  - reviews
  - sbom
  - supply-chain
see_also:
  - README.md
  - ../guides/sbom-generation.md
---
# FB-007A / BH-DEL-011A Repository-Level SPDX SBOM Generator Review

**Review Date:** December 29, 2026  
**Scope:** Deterministic, offline SPDX 2.3 JSON SBOM generation from existing FB-007 dependency inventory and FB-007B provenance evidence.  
**Status:** Implemented and tested; repository-level source SBOM generated.  
**Authority:** [AGENTS.md](../../AGENTS.md), [ROADMAP.md](../../ROADMAP.md), [PRODUCT-DELIVERY-ROADMAP.md](../roadmap/PRODUCT-DELIVERY-ROADMAP.md)

---

## 1. Summary

Added a standalone standard-library Python tool that generates a deterministic,
offline SPDX 2.3 JSON Software Bill of Materials from the existing third-party
license and dependency inventory and source provenance verifier.

The generated document is a **repository-level source dependency SBOM**. It is
not an exact inventory of any compiled OS image, does not certify legal license
compliance, and does not assess vulnerabilities. Unknown metadata is reported
as `NOASSERTION` or omitted where appropriate; no versions, licenses, dependency
relations, or package checksums are invented.

## 2. Changed and Added Files

| File | Change |
|---|---|
| `tools/verify/generate_sbom.py` | New SPDX 2.3 JSON SBOM generator CLI, inventory input validation, deterministic identifier assignment, provenance reuse, SPDX schema validation, relationship integrity checks, human-readable summary. |
| `tools/verify/schemas/spdx-2.3.schema.json` | Bundled official SPDX 2.3 JSON Schema for reproducible offline validation. |
| `tools/verify/tests/test_generate_sbom.py` | 12 stdlib unit tests covering valid metadata, missing license, unknown version, invalid inventory, duplicate names, missing/placeholder/verified checksums, determinism, escaping paths, Windows/Linux portability, SPDX and relationship integrity, honest incomplete-evidence reporting, and CLI/file output handling. |
| `docs/guides/sbom-generation.md` | Usage, output metadata mapping, example output, validation method, limitations, and future product-profile integration plan. |
| `docs/reviews/fb-007a-sbom-generator-review-2026-12-29.md` | This review and verification evidence. |
| `ROADMAP.md` | FB-007A status updated with evidence reference. |

Existing files `tools/verify/license_inventory.py`, `tools/verify/source_provenance.py`,
product manifest code, kernel code, runtime code, CMake files, target YAML,
board configurations, and CI workflows were **not modified**.

## 3. Implementation Notes

- **No duplicate dependency discovery:** the generator calls
  `license_inventory.run_inventory` and `source_provenance.run_verification`,
  or reads an existing inventory JSON report supplied with `--inventory`.
- **Stable identifiers:** package SPDXIDs derive from repo-relative source
  paths, so two components with the same name at different locations receive
  distinct stable identifiers.
- **Verified checksums identify exactly what was hashed:** every license
  evidence file is an SPDX File element with the SHA-256 of that exact file.
  A package checksum is included only when a supplied local source archive
  matched the declared archive SHA-256; the comment names the archive.
- **Relationships:** only evidence-supported relationships are emitted:
  document describes root package, root contains third-party packages, and
  packages contain their license evidence files. No inter-component
  dependency is invented.
- **Offline validation:** the bundled official SPDX 2.3 JSON Schema is
  validated by a standard-library schema-keyword validator plus relationship
  integrity checks before writing output. The tool also fails with exit code 2
  rather than writing an invalid SBOM.
- **Reproducibility:** `--timestamp` or `SOURCE_DATE_EPOCH` fixes creation time;
  JSON keys, packages, files, and relationships are sorted deterministically.

## 4. Actual Bharat-OS Repository Evidence

Command executed offline from the repository root (network not used; verified
again in-process with `socket.socket` blocked):

```bash
python3 tools/verify/generate_sbom.py \
    --format spdx-json \
    --output build/sbom/bharat-os.spdx.json \
    --timestamp 2026-12-29T00:00:00Z
```

Generated artifact (ignored build output, not committed):

- Path: generated SBOM under the repository `build` directory as
  `build/sbom/bharat-os.spdx.json`
- Size: **21,322 bytes**
- SHA-256: `f396ec003fe287d7f3f6307ca0dab883434574197823e4572db7bd9e6c2efe75`
- Execution time: **0.656 s**
- Bharat-OS source revision: `acc20e6fcedeac512b72ca6ca474c600097ec133`

| Metric | Count |
|---|---:|
| Total components discovered | 2 |
| Total components represented in SBOM | 2 |
| Components with known licenses | 2 |
| Components with unknown licenses | 0 |
| Components with known versions | 2 |
| Components with unknown versions | 0 |
| Components with known revisions | 1 |
| Components with verified source integrity (local archive checksum match) | 0 |
| Valid declared source checksums | 0 |
| License evidence files hashed | 14 |
| SPDX schema validation errors | 0 |

### Outstanding metadata problems (reported honestly)

- `lvgl` (`third_party/lvgl`): `ARCHIVE_INTEGRITY_NOT_VERIFIED`,
  `PLACEHOLDER_VALUE`, `SOURCE_CHECKSUM_PLACEHOLDER` — SOURCE.json
  archive_sha256 is set to `placeholder`; no local source archive was provided.
- `tf-psa-crypto` (`third_party/tf-psa-crypto`): `ARCHIVE_INTEGRITY_NOT_VERIFIED`,
  `LOCAL_PATCH_INFO_UNKNOWN`, `METADATA_MISSING`, `REVISION_UNKNOWN`,
  `SOURCE_CHECKSUM_UNKNOWN` — missing SOURCE.json, no declared revision, no
  declared source checksum, and no declared local patch information. Its
  license expression was taken from the existing README evidence.

No component has verified source integrity in this run because no locally
supplied archive matched a declared checksum. The SBOM records the declared
checksum state rather than inventing verified values.

## 5. Verification Evidence

| Gate | Command | Status |
|---|---|---|
| New SBOM generator unit tests | `python3 -m unittest tools.verify.tests.test_generate_sbom -v` | PASS (12 tests) |
| Existing FB-007/FB-007B regression tests | `python3 -m unittest tools.verify.tests.test_generate_sbom tools.verify.tests.test_license_inventory tools.verify.tests.test_source_provenance` | PASS (43 tests) |
| Real repository SBOM generation | `python3 tools/verify/generate_sbom.py --format spdx-json --output build/sbom/bharat-os.spdx.json --timestamp 2026-12-29T00:00:00Z` | PASS (exit 0) |
| Deterministic output | Ran generator twice with the same explicit timestamp; compared bytes | PASS (identical SHA-256) |
| Offline operation | Ran generation in-process with `socket.socket` blocked; compared bytes | PASS (exit 0, identical output) |
| Bundled SPDX 2.3 schema validation | In-tool validation against bundled schema plus relationship integrity check | PASS (0 errors) |
| Independent SPDX schema validation | One-off validation with `jsonschema` 4.26.0 against the same bundled official SPDX 2.3 schema (not a repo dependency) | PASS |
| Documentation front matter | `python3 tools/docs/check_front_matter.py` (with PyYAML available) | PASS for added docs; the repository-wide checker still reports 8 pre-existing violations in unrelated files |
| Documentation path references | `python3 tools/docs/check_doc_paths.py` filtered for the two added docs | PASS for added docs; the repository-wide checker still reports pre-existing drift in unrelated docs |
| Kernel/CMake/core isolation | `git diff --stat` review of changed files | PASS (only tooling, tests, docs, roadmap touched) |

The full five-target QEMU build matrix was not run because this change adds a
standalone Python tool, tests, and documentation only; no kernel, runtime,
ABI, CMake, board, or target configuration file changed.

## 6. Limitations

- Repository-level dependency view only; no per-image or per-product component
  selection.
- No inter-component dependency edges because the inventory holds no
  dependency graph evidence.
- No legal license conclusion or copyright extraction (`NOASSERTION`).
- Source archives are verified only when supplied locally; upstream
  publication and revision authenticity are not proven offline.
- Heuristic license text matches are recorded as unverified comments only.
- CycloneDX output is not implemented.
- No vulnerability scanning or license compatibility analysis.

## 7. Future Product-Profile Integration

See the future integration plan in
[../guides/sbom-generation.md](../guides/sbom-generation.md). In short:
build-profile-specific SBOMs (`FB-007E`) will consume product manifest and pack
resolver selected component lists for desktop, mobile, edge, automotive,
robotics, and data-centre profiles; release package generation (`FB-007F`) will
attach per-artifact checksums and signed release evidence. Integration into
mandatory build gates is intentionally deferred.

## 8. Isolation and Diff Hygiene

- No changes to `core/kernel/`, `core/arch/`, scheduler, memory allocators,
  DMA/IOMMU/TLB, personalities, MQTT/Modbus, GUI/mobile apps, product builder
  internals, board configurations, target YAML, global CMake files, syscall ABI,
  or shared CI workflows.
- No generated build artifacts are committed; the real SBOM and inventory test
  outputs remain in ignored build directories.
- No third-party source files were modified.
