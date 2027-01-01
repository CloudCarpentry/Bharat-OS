---
title: Verified Third-Party Source and Local Patch Provenance
status: Draft
owner: Tooling & Verification Working Group
last_updated: 2026-12-29
tags:
  - docs
  - guides
  - provenance
  - supply-chain
see_also:
  - ../reviews/fb-007c-vendor-provenance-review-2026-12-29.md
  - sbom-generation.md
---

# Verified Third-Party Source and Local Patch Provenance

`tools/verify/source_provenance.py` validates third-party source provenance in
an offline, read-only pass. It verifies local source archive checksums,
compares a vendored tree with a matching upstream archive, and checks structured
local patch records and optional patch-file checksums.

> **Scope statement:** A matching SHA-256 proves that the local archive bytes
> match the declared digest. It does not prove that an upstream project
> published the archive, and it is not legal advice or a vulnerability report.
> The offline verifier always records `UPSTREAM_REVISION_NOT_VERIFIED` for a
> declared revision and `ARCHIVE_UPSTREAM_ORIGIN_NOT_PROVEN` for a matching
> archive unless a separate human or trust process verifies origin.

## Supplying upstream archives

Archives are never committed and are never downloaded by the verifier. Get the
exact release archive from the declared upstream source, check its recorded
SHA-256, and pass a component mapping:

```bash
curl -L -o /tmp/lvgl-9.5.0.tar.gz \
  https://github.com/lvgl/lvgl/archive/refs/tags/v9.5.0.tar.gz
curl -L -o /tmp/TF-PSA-Crypto-1.2.0.tar.gz \
  https://github.com/Mbed-TLS/TF-PSA-Crypto/archive/refs/tags/v1.2.0.tar.gz

sha256sum /tmp/lvgl-9.5.0.tar.gz /tmp/TF-PSA-Crypto-1.2.0.tar.gz

python3 tools/verify/source_provenance.py --format json --strict \
  --archive lvgl=/tmp/lvgl-9.5.0.tar.gz \
  --archive tf-psa-crypto=/tmp/TF-PSA-Crypto-1.2.0.tar.gz

python3 tools/verify/generate_sbom.py --format spdx-json \
  --output build/fb-007c/bharat-os.spdx.json \
  --timestamp 2026-12-29T00:00:00Z \
  --archive lvgl=/tmp/lvgl-9.5.0.tar.gz \
  --archive tf-psa-crypto=/tmp/TF-PSA-Crypto-1.2.0.tar.gz
```

On Windows PowerShell, use the same Python commands and pass paths such as
`--archive lvgl=C:\temp\lvgl-9.5.0.tar.gz`. The report records only the archive
file name for an external path, not the absolute host path.

If an archive is unavailable, do not replace `archive_sha256` with a guessed
value. Leave the metadata explicitly unverified and expect strict mode to fail
with `ARCHIVE_NOT_PROVIDED` or `ARCHIVE_HASH_NOT_DECLARED`.

## Component provenance metadata

Each component keeps its provenance in a component-level SOURCE.json file. The existing fields (`name`, `version`, `tag`, `commit`, `repository`,
`license`, `archive_sha256`, `vendoring_method`, `local_patches`) remain
supported. The extended optional fields are:

```json
{
  "archive_url": "https://example.org/project/archive/v1.2.3.tar.gz",
  "source_comparison": {
    "vendored_root": "upstream",
    "excluded_paths": ["tests/**", "docs/**"]
  },
  "local_patches": [
    {
      "id": "PROJECT-LOCAL-001",
      "purpose": "Why the local change exists.",
      "upstream_status": "not-submitted",
      "modified_files": ["src/example.c"],
      "added_files": ["src/local_header.h"],
      "patch_file": "patches/0001-example.patch",
      "patch_sha256": "<64 lowercase hexadecimal characters>"
    }
  ]
}
```

- Paths and glob patterns are relative to `source_comparison.vendored_root` and
  archive root. Absolute paths, drive-qualified paths, and `..` segments are
  rejected.
- `modified_files` and `added_files` are compared with the actual archive-to-
  vendored-tree difference. Any undeclared modification or addition is a tree
  mismatch and returns exit code 1.
- `excluded_paths` lists upstream files intentionally left out of the vendored
  tree. Archive files that are absent and not covered by an exclusion are
  reported as missing and return exit code 1.
- `patch_file` is relative to the component directory (for example
  `third_party/<component>/patches/0001.patch`). When present, `patch_sha256`
  must match the file bytes. A missing or incorrect patch checksum is reported;
  an incorrect checksum returns exit code 1.
- `purpose` and `upstream_status` record why a patch exists and its upstream
  status. They are validated when present. Legacy string or boolean
  `local_patches` values remain accepted for compatibility.
- `archive_url` records the exact source artifact URL. The archive's SHA-256
  remains in the existing `archive_sha256` field.

## Verification output

The JSON report keeps the existing component fields and adds:

- `verification_status`: one component-level status, such as
  `SOURCE_TREE_VERIFIED_CLEAN`,
  `SOURCE_TREE_VERIFIED_WITH_LOCAL_MODIFICATIONS`,
  `SOURCE_TREE_MISMATCH`, `ARCHIVE_CHECKSUM_MISMATCH`,
  `PATCH_VERIFICATION_FAILED`, `METADATA_INCOMPLETE`, or
  `ARCHIVE_NOT_VERIFIED`.
- `provenance.archive_url`, `provenance.local_patch_records`, and
  `provenance.source_comparison`.
- `tree_verification`: archive and vendored file counts, identical files,
  modified files, added files, excluded files, missing files, unexpected
  modifications/additions, stale declared patch paths, and exclusion patterns.

Archives are read in memory and are never extracted to disk. Symlink, hardlink,
and other non-regular tar members are rejected, as are archive member paths
with absolute paths or `..` segments.

## Exit codes

| Code | Meaning |
|---|---|
| `0` | Scan completed with no blocking error under the selected policy. |
| `1` | Archive checksum mismatch, tree mismatch, patch checksum mismatch, or `--strict` violation. |
| `2` | CLI, mapping, malformed metadata JSON, archive read, or filesystem error. |

## Offline tests

```bash
python3 -m unittest \
  tools.verify.tests.test_provenance_patches \
  tools.verify.tests.test_source_provenance \
  tools.verify.tests.test_license_inventory \
  tools.verify.tests.test_generate_sbom
```

The tests use only synthetic temporary fixtures and never access the network.
