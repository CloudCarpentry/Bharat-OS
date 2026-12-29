---
title: Repository-Level SPDX 2.3 SBOM Generation
status: Draft
owner: Tooling & Verification Working Group
last_updated: 2026-12-29
tags:
  - docs
  - guides
  - sbom
  - supply-chain
see_also:
  - ../reviews/fb-007a-sbom-generator-review-2026-12-29.md
  - ../roadmap/PRODUCT-DELIVERY-ROADMAP.md
---
# Repository-Level SPDX 2.3 SBOM Generation

`tools/verify/generate_sbom.py` emits a deterministic, offline SPDX 2.3 JSON
Software Bill of Materials (SBOM) for the third-party source dependencies that
the existing FB-007 dependency inventory discovers in the Bharat-OS repository.

> **Scope statement:** This is a **repository-level source dependency SBOM**.
> It is **not** an exact inventory of the components compiled into a particular
> OS image. It does **not** establish legal license compliance and it does
> **not** prove the absence of vulnerabilities.

## Overview

The generator is a read-only consumer of existing tooling:

- [license_inventory.py](../../tools/verify/license_inventory.py) (FB-007)
  discovers third-party components and collects license and metadata evidence.
- [source_provenance.py](../../tools/verify/source_provenance.py) (FB-007B)
  validates provenance metadata and verifies local source archive checksums.
- [spdx-2.3.schema.json](../../tools/verify/schemas/spdx-2.3.schema.json) is the
  official SPDX 2.3 JSON Schema, bundled locally for offline validation.

Dependency discovery is **not duplicated**. The generator calls the existing
inventory and provenance tooling, or reads an existing inventory JSON report.

No kernel, runtime, CMake, target YAML, board configuration, or product builder
file is modified. The generator is not wired into mandatory build gates.

## Usage

Run from the repository root:

```bash
python3 tools/verify/generate_sbom.py \
    --format spdx-json \
    --output build/sbom/bharat-os.spdx.json \
    --timestamp 2026-12-29T00:00:00Z
```

Equivalent commands on Windows and Linux use the same Python script:

```powershell
python tools\verify\generate_sbom.py --format spdx-json --output build\sbom\bharat-os.spdx.json
```

```bash
python3 tools/verify/generate_sbom.py --format spdx-json --output build/sbom/bharat-os.spdx.json
```

Read an existing inventory JSON report instead of scanning:

```bash
python3 tools/verify/license_inventory.py --repo-root . --format json > build/inventory.json
python3 tools/verify/generate_sbom.py \
    --inventory build/inventory.json \
    --output build/sbom/bharat-os.spdx.json
```

Verify a local source archive against its declared checksum:

```bash
python3 tools/verify/generate_sbom.py \
    --archive lvgl=/path/to/lvgl-9.5.0.tar.gz \
    --output build/sbom/bharat-os.spdx.json
```

### CLI options

| Option | Meaning |
|---|---|
| `--format spdx-json` | Output format. Only `spdx-json` is implemented. |
| `--output PATH` | SBOM output file. `-` (default) writes the SBOM to stdout. Parent directories are created. |
| `--repo-root PATH` | Repository root override. Defaults to the Bharat-OS root inferred from the tool path. |
| `--directory DIR` | Third-party directory relative to the repository root. Repeatable. Defaults to `third_party`. |
| `--inventory PATH` | Read an existing inventory JSON report (schema version 1.0) instead of running the scanner. |
| `--archive COMPONENT=PATH` | Map a component name or repo-relative path to a local source archive for checksum verification. Repeatable. |
| `--timestamp ISO8601` | Explicit SBOM creation timestamp. Normalized to UTC with a `Z` suffix. |
| `--document-namespace URI` | Override the generated `documentNamespace`. |
| `--strict` | Return exit code 1 when metadata is incomplete, unknown, placeholder, unverified, or mutable. |
| `--quiet` | Suppress the human-readable summary. |

### Reproducible timestamps

The SPDX `creationInfo.created` value is resolved in this order:

1. `--timestamp` when supplied.
2. `SOURCE_DATE_EPOCH` (integer Unix seconds) when set in the environment.
3. Current UTC time.

Output is reproducible when the repository state, inventory input, archive
mappings, and timestamp are the same. Package and file ordering, relationship
ordering, SPDX identifiers, and JSON key order are deterministic.

### Human-readable summary and exit codes

When writing to a file, the summary goes to stdout. When writing the SBOM to
stdout, the summary goes to stderr. The summary includes the scope statement,
component and metadata counts, outstanding metadata problems, schema validation
result, output size, and execution time.

| Exit code | Meaning |
|---|---|
| `0` | SBOM generated, schema-validated, and no blocking integrity or strict problems were found. |
| `1` | Archive checksum mismatch, or `--strict` policy violations. |
| `2` | CLI, inventory input, filesystem, execution, or SPDX validation error. An invalid SBOM is not written. |

`--strict` returns `1` when any component has incomplete or invalid metadata,
unknown license or version, missing source location or revision, missing or
placeholder source checksum, unverified source archive checksum, mutable
revision, or unknown local patch information.

## Output format and metadata mapping

The output is SPDX 2.3 JSON (`spdxVersion: SPDX-2.3`, `dataLicense: CC0-1.0`).

| Inventory / provenance evidence | SPDX element and field | Notes |
|---|---|---|
| Repository document | `SPDXID: SPDXRef-DOCUMENT`, `name: bharat-os-source-dependencies` | `documentNamespace` is derived from the Bharat-OS source revision unless overridden. |
| Bharat-OS source revision | Root package `SPDXRef-Package-bharat-os-root` `sourceInfo` and `comment` | Read from local `git rev-parse HEAD`; `NOASSERTION` when unavailable. |
| Component source location (`path`) | Package `SPDXID` and `comment` | SPDXID is derived from the repo-relative path, so duplicate component names at different locations get distinct stable identifiers. |
| Component name | Package `name` | `NOASSERTION` when unknown. |
| Component version | Package `versionInfo` | Omitted when unknown; documented as `NOASSERTION` in `comment`. |
| Upstream repository URL | Package `downloadLocation` and `sourceInfo` | `NOASSERTION` when unknown; never guessed. |
| Upstream revision | Package `sourceInfo` and `comment` | `NOASSERTION` when unknown. |
| Declared license expression | Package `licenseDeclared` | `NOASSERTION` when unknown. Boolean operators `AND`, `OR`, `WITH` are uppercased; identifiers are not rewritten. |
| License conclusion | Package `licenseConcluded` | Always `NOASSERTION`: the tool makes no legal conclusion. |
| Copyright text | Package `copyrightText` | Always `NOASSERTION`: copyright text is not parsed or inferred. |
| Local modification / patch information | Package `sourceInfo` and `comment` | Declared `local_patches` or PATCHES.md summary from the inventory; `NOASSERTION` when unknown. |
| License evidence file | Top-level File element `fileName`, `checksums` (SHA256), `comment` | SHA-256 covers the exact bytes of the repository-relative license/copyright evidence file. Size, scope, explicit SPDX identifiers, and heuristic candidates are recorded. Heuristic matches are never asserted as licenses. |
| Source archive checksum declaration | Package `comment` | Declared `archive_sha256` from provenance evidence. Missing, placeholder, and invalid values are reported as such. |
| Verified source archive checksum | Package `checksums` (SHA256) and `packageFileName` | Included **only** when a local archive was provided and its SHA-256 matched the declared digest. A source-tree hash is never substituted for an archive checksum. |
| Dependency relationships | `relationships` | `DOCUMENT DESCRIBES` root package, root package `CONTAINS` each component package, component package `CONTAINS` its license evidence files. No inter-component dependency is emitted because the inventory contains no dependency-edge evidence. |
| Inventory/provenance findings | Package `comment` and summary | Reported honestly, including missing and invalid metadata and placeholder values. |

### Example output excerpt

```json
{
  "spdxVersion": "SPDX-2.3",
  "dataLicense": "CC0-1.0",
  "SPDXID": "SPDXRef-DOCUMENT",
  "name": "bharat-os-source-dependencies",
  "documentNamespace": "https://github.com/CloudCarpentry/Bharat-OS/spdx/source-dependencies/<revision>",
  "documentDescribes": ["SPDXRef-Package-bharat-os-root"],
  "creationInfo": {
    "created": "2026-12-29T00:00:00Z",
    "creators": ["Tool: generate_sbom.py-1.0.0", "Organization: Bharat-OS"],
    "comment": "Repository-level source dependency SBOM ..."
  },
  "packages": [
    {
      "SPDXID": "SPDXRef-Package-third-party-lvgl",
      "name": "LVGL",
      "versionInfo": "9.5.0",
      "downloadLocation": "https://github.com/lvgl/lvgl",
      "filesAnalyzed": false,
      "primaryPackagePurpose": "SOURCE",
      "licenseDeclared": "MIT",
      "licenseConcluded": "NOASSERTION",
      "copyrightText": "NOASSERTION",
      "sourceInfo": "Upstream repository: https://github.com/lvgl/lvgl; Upstream revision: ...; Local patches: none declared ...",
      "comment": "... Source archive SHA-256: declared value 'placeholder' is a placeholder, not a checksum ..."
    }
  ],
  "files": [
    {
      "SPDXID": "SPDXRef-File-third-party-lvgl-LICENSE",
      "fileName": "third_party/lvgl/LICENSE",
      "checksums": [{"algorithm": "SHA256", "checksumValue": "..."}],
      "licenseConcluded": "NOASSERTION",
      "licenseInfoInFiles": ["NOASSERTION"],
      "copyrightText": "NOASSERTION",
      "comment": "Repository-relative license/copyright evidence file. ..."
    }
  ],
  "relationships": [
    {"spdxElementId": "SPDXRef-DOCUMENT", "relationshipType": "DESCRIBES", "relatedSpdxElement": "SPDXRef-Package-bharat-os-root"},
    {"spdxElementId": "SPDXRef-Package-bharat-os-root", "relationshipType": "CONTAINS", "relatedSpdxElement": "SPDXRef-Package-third-party-lvgl"}
  ]
}
```

## Schema validation method

Every generated document is validated before it is written:

1. The document is checked against the bundled official SPDX 2.3 JSON Schema at
   [spdx-2.3.schema.json](../../tools/verify/schemas/spdx-2.3.schema.json)
   using a small standard-library validator that implements the JSON Schema
   keyword subset present in that schema (`type`, `required`, `properties`,
   `additionalProperties`, `items`, `enum`, `minItems`).
2. Relationship integrity is checked: unique and syntactically valid SPDXIDs,
   all relationship endpoints and `documentDescribes` targets exist, described
   elements are packages, and every file element is referenced by a
   relationship.

If validation fails, the tool exits with code 2 and does not write the SBOM.
The bundled schema was copied verbatim from the SPDX Specification v2.3
repository (project spdx/spdx-spec, tag v2.3, file schemas/spdx-schema.json). Schema
validation is also covered by [test_generate_sbom.py](../../tools/verify/tests/test_generate_sbom.py).

## Known limitations

- Repository-level only: it does not model per-product or per-image component
  selection, compile-time feature flags, linked static libraries, or binary
  artifacts.
- No dependency edges between third-party components are asserted because the
  existing inventory carries no dependency-graph evidence.
- Copyright text and concluded licenses are always `NOASSERTION`. Heuristic
  license text matches are recorded as unverified comments only.
- Source archives are verified only when supplied locally with `--archive`.
  Offline verification cannot prove that a declared revision or matching
  archive was published by the declared upstream project.
- A verified archive checksum identifies the archive bytes, not every file in
  the vendored source tree. Only license evidence files are individually hashed
  as SPDX File elements.
- Placeholder and missing archive checksums in component metadata are reported,
  not repaired.
- Only SPDX 2.3 JSON is implemented. CycloneDX is not implemented.
- The tool does not perform vulnerability scanning, license compatibility
  analysis, or legal compliance assessment.
- The check of the Bharat-OS working tree dirty state is recorded in the root
  package, but dirty-tree changes are not enumerated.

## Future integration plan

This generator is the repository-level foundation for build-profile-specific
SBOMs (`FB-007E`) and release attribution packages (`FB-007F`):

| Product profile | Planned integration |
|---|---|
| Desktop | Derive the component subset from desktop packs and GUI/network components selected by the product plan, then emit a per-image SPDX document. |
| Mobile | Map Android/Linux personality and UI components selected by mobile targets into a profile SBOM with per-artifact checksums. |
| Edge / embedded | Combine target YAML capability packs with the selected drivers/services to produce compact per-target SBOMs for release firmware. |
| Automotive | Attach the profile SBOM to signed ECU/firmware manifests with strict mode enforced and archive checksums verified before release. |
| Robotics | Generate per-robot product SBOMs from the robotics pack resolution output and link to test evidence. |
| Data-centre / cloud | Generate SBOMs for cloud/VM images from the product manifest and packaging pipeline, then sign and publish them with release checksums. |

Planned steps:

1. Feed product manifest and pack-resolver selected component lists into the
   generator so only components actually compiled into an image are included.
2. Add per-artifact package checksums from the product manifest.
3. Add an optional Nirmaan command (`nirmaan sbom generate`) as a thin wrapper
   over this tool once product-profile integration exists.
4. Integrate schema validation and `--strict` into release preparation
   (`FB-007F` / `BH-DEL-014`) with explicit approval, not into mandatory local
   build gates.
5. Optionally add CycloneDX output after SPDX support is fully adopted.
