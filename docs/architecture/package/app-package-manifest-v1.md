---
title: Draft Application Package Manifest v1 (bharat.pkg/v1)
status: Draft for review
owner: Packaging Working Group
last_updated: 2027-01-02
tags:
  - docs
  - architecture
  - packaging
  - draft
see_also:
  - ../../reviews/BH-PKG-P0-001A.md
  - ../../reviews/BH-PKG-P0-001B.md
---

# Draft application package manifest v1 (`bharat.pkg/v1`)

This is a **narrowly scoped draft format for review**. It is not a permanent
package standard. It exists so the BH-PKG-P0-001B validator and inspection
tool have a small, bounded format to check while native application
installation, permissions and product compatibility are designed.

No earlier native application manifest format exists in the repository. The
SDK `core` README lists application manifest schema definitions as future
scope only. This document is the draft v1 input to that work.

## Package container

A package is a standard single-disk ZIP archive (ZIP64, encryption, symlinks,
special files and multi-disk archives are rejected by the existing secure ZIP
reader). It has exactly one root entry named `manifest.json` and UTF-8 JSON
manifest content.

Rules:

- `manifest.json` must be a file at the archive root. It must not be a
  directory.
- The manifest must be valid UTF-8 and valid JSON with no duplicate keys at any
  object level, no control characters in strings, and no unknown fields.
- Nesting depth is bounded (default 16). Manifest size is bounded (default
  64 KiB).
- `schema_version` must be integer `1`. Other values are rejected as
  unsupported schema versions.
- JSON numbers are non-negative integers only. Fractions, signs and exponents
  are rejected.

## Manifest fields

Top-level object. All fields except the marked optional ones are required.

| Field | Type | Description |
|---|---|---|
| `schema_version` | integer | Must be `1`. |
| `id` | string | Application identifier. 3 to 127 bytes, lowercase `a-z`, digits, `.`, `_`, `-`; must contain at least one `.`; no empty labels. |
| `name` | string | Display name. 1 to 127 bytes, valid UTF-8, not blank. |
| `version` | string | Application version. 1 to 3 dot-separated numeric components (1 to 9 digits each), no leading zeros. |
| `publisher` | string | Publisher name. 1 to 127 bytes, valid UTF-8, not blank. |
| `entry_point` | string | Relative POSIX path of the executable entry file. No leading `/`, no `\`, no `:`, no `.` or `..` segments, no trailing `/`. Must not be `manifest.json`. |
| `entry_sha256` | string | 64 lowercase or uppercase hex digits: SHA-256 of the uncompressed entry-point bytes. |
| `target` | object | `{ "arch": ..., "personality": ... }`. |
| `min_os_version` | string | Minimum OS version, same numeric format as `version`. |
| `min_abi_version` | integer | Optional. Minimum Bharat ABI version (0 to 2^32-1). Absent means no ABI requirement. |
| `assets` | array | Optional. Up to 64 declared non-entry files. |
| `dependencies` | array | Optional. Up to 32 declared application dependencies. |
| `permissions` | array | Optional. Up to 24 permission requests from the closed v1 set. |
| `requirements` | object | Optional. Memory profile, memory size and required OS/API capabilities. |

### `target`

| Field | Allowed values |
|---|---|
| `arch` | `x86_64`, `arm64`, `riscv64`, `arm32`, `riscv32` |
| `personality` | `native`, `linux`, `android` |

### `assets`

Each array item is an object with:

| Field | Type | Description |
|---|---|---|
| `path` | string | Relative POSIX path, same path rules as `entry_point`, at most 255 bytes and 16 path segments. |
| `sha256` | string | 64 hex digits: SHA-256 of the uncompressed asset bytes. |
| `size_bytes` | integer | Optional. Declared uncompressed size. If present it must match. |

Duplicate paths, a path equal to `entry_point` or `manifest.json`, and two
declared file paths where one is a directory prefix of the other (for example
`a` and `a/b`) are rejected as conflicting paths.

### `dependencies`

Each array item is an object with:

| Field | Type | Description |
|---|---|---|
| `id` | string | Dependency application identifier, same rules as `id`. |
| `version` | string | Optional minimum version, same rules as `version`. |

Duplicate dependency identifiers and a dependency on the package's own `id`
are rejected as duplicate identities.

### `permissions`

A closed set of **requests only** in draft v1. A manifest entry grants no
authority. Actual authority stays with the capability system.

Allowed names:

`network`, `storage`, `display`, `sensors`, `mmu`, `can`, `actuator`,
`power`, `accelerator`, `crypto`, `ipc`, `hmem`, `process_manage`,
`fault_domain_manage`.

Unknown, duplicate or too many permission names are rejected. The inspection
tool reports requests and checks an optional platform policy mask; a denied
request is reported as an incompatibility reason and never as a grant.

### `requirements`

| Field | Type | Description |
|---|---|---|
| `memory_profile` | string | Optional. `any`, `mpu_only`, `mmu_lite` or `mmu_full`. Absent means `any`. |
| `memory_bytes` | integer | Optional. Minimum memory in bytes. |
| `capabilities` | array | Optional. Required OS/API capabilities from the closed v1 set. |

Allowed capability names:

`console.write`, `ipc.call`, `time.monotonic`, `vm.map`, `crypto.sha256`,
`storage.read`, `display.present`, `hmem.alloc`.

## Content validation policy

The validator uses the existing secure ZIP reader and never extracts files,
installs applications or launches entries.

- Archive structure, paths, CRC32 and entry types are validated by the ZIP
  reader. Unsafe paths, duplicate archive names, symlinks, special files,
  encryption, ZIP64, data in directory entries and unsupported compression
  methods are rejected.
- Every file entry in the archive must be declared: either `manifest.json`,
  the `entry_point`, or an `assets` path. Any other file is rejected as
  undeclared content. Directory entries are structural and are allowed.
- The entry point and all declared assets must exist as files.
- Files that are deleted, corrupted (CRC failure) or cannot be read are
  rejected as corrupt content.
- Declared SHA-256 digests are verified independently of ZIP CRC32. Optional
  declared asset sizes must match the uncompressed entry size.
- Package archive size, entry count, per-entry size, total uncompressed size,
  DEFLATE work, manifest size, nesting depth, path length and path depth are
  bounded by `bh_pkg_limits_t`. The caller supplies all working buffers; the
  library performs no heap allocation.

## Integrity and signature status

- Integrity uses SHA-256 from the existing audited vendored TF-PSA-Crypto code.
  CRC32 is used only for archive corruption detection.
- Draft v1 has no signature field. Every package is reported with signature
  status `ABSENT` and trust status `UNTRUSTED`. Signature verification,
  trusted publisher policy, installation and dependency download remain later
  work.

## Platform compatibility

The pure compatibility check reports explicit reasons:

| Reason | Condition |
|---|---|
| `architecture` | Package target architecture differs from platform architecture. |
| `personality` | Platform does not support the declared personality. |
| `memory_profile` | Required profile rank is higher than platform rank (`mpu_only` < `mmu_lite` < `mmu_full`). |
| `memory_size` | Required `memory_bytes` exceeds platform memory. |
| `capability` | A required capability is absent on the platform. |
| `permission` | A requested permission is not allowed by the platform policy mask. |
| `os_version` | `min_os_version` is greater than the platform OS version. |
| `abi_version` | `min_abi_version` is greater than the platform ABI version. |

All failing reasons are reported together; the returned status is the first
failing reason in the documented order.

## Example

```json
{
  "schema_version": 1,
  "id": "org.bharat.demo",
  "name": "Bharat Demo",
  "version": "1.2.0",
  "publisher": "Bharat Project",
  "entry_point": "bin/demo",
  "entry_sha256": "5308d20d7ada42febe190fdebad811e500b1814eabbb1c82809cbb83fe06e2c0",
  "target": { "arch": "x86_64", "personality": "native" },
  "min_os_version": "0.1.0",
  "min_abi_version": 1,
  "assets": [
    {
      "path": "assets/data.bin",
      "sha256": "01066d36aba33c1a5a1f154bca706eaddd1f5b322b6f9a873622d33ba6be206a",
      "size_bytes": 1408
    }
  ],
  "dependencies": [
    { "id": "org.bharat.runtime", "version": "0.1.0" }
  ],
  "permissions": ["network", "storage", "crypto"],
  "requirements": {
    "memory_profile": "mmu_lite",
    "memory_bytes": 4194304,
    "capabilities": ["console.write", "ipc.call", "time.monotonic", "crypto.sha256"]
  }
}
```

## Host inspection tool

```sh
# Build with the standalone host runner, then:
bh_pkg_inspect package.zip
bh_pkg_inspect --arch arm64 --personality native package.zip
bh_pkg_inspect --deny-permission storage package.zip
```

The tool is read-only. It reports metadata, target compatibility, dependencies,
requested permissions, validation result, integrity status and signature
status. It exits `0` for a valid compatible package, `1` for validation or
compatibility failure, and `2` for usage or I/O errors.
