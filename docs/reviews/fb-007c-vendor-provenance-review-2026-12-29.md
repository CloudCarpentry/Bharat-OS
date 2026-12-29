---
title: FB-007C / FB-007B Follow-up Third-Party Source and Patch Provenance Review
status: Draft
owner: Tooling & Verification Working Group
last_updated: 2026-12-29
tags:
  - docs
  - reviews
  - provenance
  - supply-chain
see_also:
  - README.md
  - ../guides/vendor-provenance.md
  - fb-007a-sbom-generator-review-2026-12-29.md
---

# FB-007C / FB-007B Follow-up Third-Party Source and Patch Provenance Review

**Review Date:** December 29, 2026  
**Scope:** Verify LVGL 9.5.0 and TF-PSA-Crypto 1.2.0 source provenance, add
structured local patch provenance and tree comparison to the existing
provenance verifier, add offline tests, and regenerate repository evidence.  
**Status:** Implemented and tested; repository-level evidence regenerated.  
**Authority:** [AGENTS.md](../../AGENTS.md), [ROADMAP.md](../../ROADMAP.md),
[PRODUCT-DELIVERY-ROADMAP.md](../roadmap/PRODUCT-DELIVERY-ROADMAP.md)

---

## 1. Summary

The existing provenance verifier now supports structured local patch records,
optional patch-file SHA-256 verification, and vendored-tree comparison against
a matching upstream source archive. It remains part of the same scanner in
`tools/verify/source_provenance.py`; no second provenance scanner was added.

Verified metadata was added for both third-party components. The previous
LVGL statement that no local patches were applied was **incorrect** and is now
replaced with structured records of the actual embedded modifications and
exclusions. TF-PSA-Crypto now has `third_party/tf-psa-crypto/SOURCE.json` and `third_party/tf-psa-crypto/PATCHES.md` metadata based
on the v1.2.0 release archive comparison.

No third-party executable source file was modified by this work. No kernel,
driver, scheduler, GUI, cryptographic executable source, LVGL executable
source, MQTT, CAN, board configuration, product builder, target YAML, global
CMake, syscall ABI, or CI workflow was changed.

## 2. Upstream Verification Results

Both release archives were downloaded from the official upstream GitHub tag
archive URLs on 2026-12-29. The tag-to-commit mapping was queried from the
official GitHub API; the offline verifier still records
`UPSTREAM_REVISION_NOT_VERIFIED` and `ARCHIVE_UPSTREAM_ORIGIN_NOT_PROVEN`
because a local checksum match alone does not prove upstream publication or
revision authenticity.

| Component | Version / tag | Verified tag commit | Release archive URL | Archive SHA-256 |
|---|---|---|---|---|
| LVGL | 9.5.0 / `v9.5.0` | `85aa60d18b3d5e5588d7b247abf90198f07c8a63` | `https://github.com/lvgl/lvgl/archive/refs/tags/v9.5.0.tar.gz` | `34a955cdf3a2d005507b704e87357af669a114523b6d3f77b5344fdc68717bc6` |
| TF-PSA-Crypto | 1.2.0 / `v1.2.0` | `73c5da561c8e5253db7b1fb440eda86fde8d8024` | `https://github.com/Mbed-TLS/TF-PSA-Crypto/archive/refs/tags/v1.2.0.tar.gz` | `5aa1b0f75a2508d5e68368be65f8c194deec7cf148134c24f38b61e2db270808` |

### LVGL findings

- The recorded LVGL commit `a50fc40e83ef724560a6aeb011f0088df63ea24a` was not
  found in the upstream repository (GitHub API returned HTTP 422). It was
  replaced with the `v9.5.0` tag commit.
- The vendored tree is a subset of the release archive. The local statement
  that no local patches were applied is false.
- The actual tree has 44 modified upstream files and one added file. Six
  structured patch records cover: commented optional library includes,
  commented OpenGL ES includes, blanked OpenGL ES/shader headers, the local
  `third_party/lvgl/upstream/src/lvgl_private.h` wrapper, the added Bharat-OS `third_party/lvgl/upstream/src/lv_version.h`, and
  whitespace/newline normalization in 36 files.
- 3,935 upstream files are excluded, mostly tests, documentation, examples,
  demos, scripts, packaging files, optional source libraries, NXP draw files,
  and OpenGL ES implementation files. The exclusion patterns are recorded in
  `third_party/lvgl/SOURCE.json`.

### TF-PSA-Crypto findings

- Version 1.2.0 is declared in the upstream `CMakeLists.txt` and version
  headers. The release tag `v1.2.0` maps to the tag commit above.
- The vendored tree has 315 files under `third_party/tf-psa-crypto/upstream/`: 301 identical to the
  release archive and 14 modified. All 14 differences are whitespace-only
  (trailing whitespace removal or final blank-line normalization) with no
  non-whitespace token changes.
- One structured patch record covers the 14 whitespace-normalized files.
- 310 upstream files in `programs/**`, `scripts/**`, and `tests/**` are
  excluded and declared in metadata. No files are missing from the declared
  exclusions.
- Original license and attribution files were preserved. The existing
  `core/lib/crypto/README.md` statement that no upstream changes existed was
  corrected to refer to the documented whitespace-only normalization.

### Tree comparison counts

| Component | Upstream files | Vendored files | Identical | Modified | Added | Excluded | Missing | Patch records | Verification status |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---|
| LVGL | 4,847 | 913 | 868 | 44 | 1 | 3,935 | 0 | 6 | `SOURCE_TREE_VERIFIED_WITH_LOCAL_MODIFICATIONS` |
| TF-PSA-Crypto | 625 | 315 | 301 | 14 | 0 | 310 | 0 | 1 | `SOURCE_TREE_VERIFIED_WITH_LOCAL_MODIFICATIONS` |
| **Total** | **5,472** | **1,228** | **1,169** | **58** | **1** | **4,245** | **0** | **7** | |

No standalone patch files exist for these embedded changes, so no patch-file
checksums apply to the current repository metadata. The verifier supports and
tests optional patch-file checksums for future patches.

## 3. Implementation Notes

| File | Change |
|---|---|
| `tools/verify/source_provenance.py` | Added structured `local_patches` validation, optional `archive_url` and `source_comparison` metadata, in-memory tar archive comparison, vendored-tree hashing, missing/excluded/added/modified reporting, optional patch-file SHA-256 checks, new verification statuses and summary counts. Existing fields and legacy `local_patches` forms remain compatible. |
| `tools/verify/license_inventory.py` | Preserves `archive_url` and `source_comparison` in component `third_party/<component>/SOURCE.json` metadata; existing inventory output remains compatible. |
| `tools/verify/generate_sbom.py` | Carries archive URL, tree verification summary, and structured patch records into SPDX package comments; strict mode reports tree/patch violations; summary counts include tree and patch evidence. |
| `tools/verify/tests/test_provenance_patches.py` | 12 offline synthetic-fixture tests covering valid metadata, missing/placeholder checksum, archive mismatch, declared modified source, added/removed files, excluded removed files, incorrect patch checksum, unexpected untracked modification, malformed manifests, path traversal (metadata and archive member), and deterministic output. |
| `third_party/lvgl/SOURCE.json`, `third_party/lvgl/PATCHES.md`, `third_party/lvgl/README.bharat.md` | Corrected upstream revision, archive URL/checksum, exclusions, and six structured patch records. |
| `third_party/tf-psa-crypto/SOURCE.json`, `third_party/tf-psa-crypto/PATCHES.md` | Added compatible verified provenance metadata, exclusions, and one structured whitespace patch record. |
| `core/lib/crypto/README.md` | Corrected modification statement to reference documented whitespace-only normalization. |
| `docs/guides/vendor-provenance.md` | Documented metadata schema, archive supply commands, output, exit codes, security limits, and offline tests. |
| `ROADMAP.md` | Marked FB-007B and FB-007C done for repository-level offline verification with limitations recorded. |

The existing provenance scanner was extended; no duplicate dependency or source
discovery scanner was created.

## 4. Automated Tests and Verification Evidence

| Gate | Command | Status |
|---|---|---|
| New provenance patch/tree tests | `python3 -m unittest tools.verify.tests.test_provenance_patches -v` | PASS (12 tests) |
| Existing provenance tests | `python3 -m unittest tools.verify.tests.test_source_provenance -v` | PASS (16 tests) |
| Inventory tests | `python3 -m unittest tools.verify.tests.test_license_inventory -v` | PASS (15 tests) |
| SBOM tests | `python3 -m unittest tools.verify.tests.test_generate_sbom -v` | PASS (12 tests) |
| Combined regression set | `python3 -m unittest tools.verify.tests.test_provenance_patches tools.verify.tests.test_source_provenance tools.verify.tests.test_license_inventory tools.verify.tests.test_generate_sbom` | PASS (55 tests) |
| Strict inventory regeneration | `python3 tools/verify/license_inventory.py --repo-root . --format json --strict > build/fb-007c/inventory.json` | PASS (exit 0) |
| Strict provenance regeneration | `python3 tools/verify/source_provenance.py --repo-root . --format json --strict --archive lvgl=... --archive tf-psa-crypto=... > build/fb-007c/provenance.json` | PASS (exit 0, 0 strict violations) |
| SBOM regeneration | `python3 tools/verify/generate_sbom.py --repo-root . --format spdx-json --output build/fb-007c/bharat-os.spdx.json --timestamp 2026-12-29T00:00:00Z --archive lvgl=... --archive tf-psa-crypto=...` | PASS (exit 0, 0 SPDX validation errors) |
| Deterministic reruns | Ran inventory, provenance, and SBOM regeneration twice with identical inputs/timestamp; compared bytes | PASS (identical bytes) |
| Offline operation | Ran provenance and SBOM generation in-process with `socket.socket` and `socket.create_connection` blocked; compared bytes | PASS (exit 0, identical bytes) |
| Documentation front matter | `python3 tools/docs/check_front_matter.py` filtered for the new docs | PASS for added docs; the repository-wide checker still reports pre-existing violations in unrelated files |
| Documentation path references | `python3 tools/docs/check_doc_paths.py` filtered for the new docs | PASS for added docs; the repository-wide checker still reports pre-existing drift in unrelated docs |
| Kernel/CMake/core isolation | `git diff --stat` and changed-file review | PASS (tooling, metadata, tests, docs, roadmap only; no third-party executable source changed) |

The full five-target QEMU build matrix was not run because this change adds
Python verification tooling, metadata, tests, and documentation only. It does
not change kernel, runtime, ABI, CMake, board, or target configuration files.

## 5. Actual Repository Evidence

Generated artifacts remain under the ignored `build/fb-007c/` directory and are
not committed.

| Artifact | Size | SHA-256 |
|---|---:|---|
| `build/fb-007c/inventory.json` | 31,439 bytes | `64f443b1ab7300febe72eea97c59d4b335beb5fa8c7a6fe801c4925a4efe6a01` |
| `build/fb-007c/provenance.json` | 301,873 bytes | `baace30af6b1e09738df9c50fa531f620f5701777b7dab2bd3df96ec465ae0b4` |
| `build/fb-007c/bharat-os.spdx.json` | 31,352 bytes | `dcffce7bf0dd74a76d3ffdeb7d122a069e2a764da1cd0659ad0d7d99175f19a6` |

The SBOM was generated with `--timestamp 2026-12-29T00:00:00Z` and source
revision `aa42fbac671f3154f3f4802a650f7d1a9d04df18`.

### Before and after counts

| Metric | Before (FB-007A evidence) | After (FB-007C evidence) |
|---|---:|---:|
| Components discovered | 2 | 2 |
| Components with valid metadata | 0 (one placeholder, one missing component SOURCE.json) | 2 |
| Components with known declared revisions | 1 (LVGL commit not found upstream) | 2 (both match official tag commits via GitHub API) |
| Components with immutable declared revisions | 1 (unverified and incorrect) | 2 |
| Verified local source archives (hash match) | 0 | 2 |
| Valid declared source checksums | 0 | 2 |
| Components with archive checksum mismatch | 0 | 0 |
| Components with verified vendored tree match | 0 (feature did not exist) | 2 (both with declared local modifications) |
| Structured local patch records | 0 (LVGL incorrectly declared none; TF unknown) | 7 |
| Known modified vendored files | 0 recorded (59 actual differences were unrecorded) | 58 declared and confirmed |
| Known added vendored files | 0 recorded | 1 declared and confirmed |
| Missing vendored files outside declared exclusions | Not reported | 0 |
| Excluded upstream files recorded | Not reported | 4,245 |
| Unexpected modifications/additions | Not reported | 0 |
| Unknown metadata counts in inventory | revision unknown: 1; checksum/archive unknown or placeholder: 2; local patch info unknown: 1 | All zero |
| Remaining offline origin limitations | 2 components unverified | 2 `UPSTREAM_REVISION_NOT_VERIFIED` and 2 `ARCHIVE_UPSTREAM_ORIGIN_NOT_PROVEN` findings remain explicit |

The post-change strict provenance report has zero strict violations. The two
remaining `UPSTREAM_REVISION_NOT_VERIFIED` and two
`ARCHIVE_UPSTREAM_ORIGIN_NOT_PROVEN` findings are deliberate offline honesty
limits, not metadata gaps. The GitHub API tag/commit checks are recorded above
as external evidence; they do not turn the offline verifier into an online
attestation tool.

## 6. Limitations

- Checksum and tree comparison prove local byte equality only. Upstream
  publication, signing, and revision authenticity need a separate trust
  mechanism; the offline verifier keeps those limitations explicit.
- `excluded_paths` for the existing LVGL and TF-PSA-Crypto trees describe the
  current vendored scope reconstructed from the release archive comparison.
  Historical vendoring logs were not available to confirm why each excluded
  file was originally omitted.
- The LVGL and TF-PSA-Crypto local changes are embedded in the vendored files;
  no standalone patch files exist for them. Patch-file checksum validation is
  implemented and tested but not applicable to these two components today.
- No executable third-party source was repaired or removed. The local
  modifications remain exactly as they were; only metadata and verification
  evidence were updated.
- The SBOM remains a repository-level source dependency SBOM, not an exact
  inventory of a compiled OS image. It does not claim legal compliance or
  absence of vulnerabilities.
- No online revision verification, signature verification, or SLSA-style
  attestation is added to the verifier.

## 7. Isolation and Diff Hygiene

- No changes to `core/kernel/`, `core/arch/`, schedulers, allocators,
  DMA/IOMMU/TLB, personalities, MQTT, CAN, board configurations, target YAML,
  product builder internals, global CMake files, syscall ABI, or CI workflows.
- No third-party executable source file was changed.
- Generated artifacts under `build/fb-007c/` and downloaded archives under
  temporary directories outside the repository are not committed.
- No generated build artifacts are committed.
