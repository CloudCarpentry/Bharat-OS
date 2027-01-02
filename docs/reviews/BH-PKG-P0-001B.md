---
title: BH-PKG-P0-001B Native Application Package Manifest and Metadata Validation Engine
status: Implemented (host-verified)
owner: Packaging Working Group
last_updated: 2027-01-02
---

# BH-PKG-P0-001B Review

## 1. Summary

Added a portable, bounded, caller-workspace application package validator on
top of the existing secure ZIP archive reader (BH-PKG-P0-001A) and the
existing audited TF-PSA-Crypto SHA-256 implementation. The milestone performs
package inspection and validation only. It does not extract files, install
applications, launch executables, grant permissions, verify signatures,
download dependencies or activate updates.

Because no native application manifest format exists in the repository, the
milestone defines a narrowly scoped **draft v1** format (`bharat.pkg/v1`) for
review in `docs/architecture/package/app-package-manifest-v1.md` with
`app-package-manifest-v1.schema.json`. It is not declared a permanent package
standard.

## 2. Files

- `core/lib/pkg/pkg.h` - public validation, compatibility and manifest parser
  API, limits, workspace, result and draft manifest structures.
- `core/lib/pkg/bh_pkg_manifest.c` - strict bounded single-pass JSON reader and
  draft v1 manifest decoder (no heap allocation, fixed storage).
- `core/lib/pkg/bh_pkg_validate.c` - package content validation, integrity
  verification and pure platform compatibility engine.
- `core/lib/pkg/bh_pkg_sha256.c` - SHA-256 adapter over the vendored
  TF-PSA-Crypto `sha256.c` one-shot function. That source is built into
  `bharat_pkg` in all builds. `bh_pkg_sha256_config.h` is the minimal
  freestanding TF-PSA-Crypto configuration.
- `core/lib/pkg/CMakeLists.txt`, `core/lib/CMakeLists.txt` -
  `bharat_pkg` library target and `BHARAT_ENABLE_PKG` option (requires
  `BHARAT_ENABLE_ZIP`).
- `tools/pkg/bh_pkg_inspect.c` - read-only host inspection utility.
- `quality/tests/pkg/gen_pkg_fixtures.py` - independent Python fixture
  generator using only `json`, `hashlib`, `struct`, `zlib` (no project code).
- `quality/tests/pkg/test_pkg_validate.c` - valid, invalid, compatibility,
  parser, limit, SHA-256 and 100,000-case malformed-input tests.
- `quality/tests/pkg/bench_pkg.c` - host parsing cost, validation throughput
  and temporary-memory measurements.
- `quality/tests/pkg/run_host_tests.sh` - reproducible standalone GCC runner
  with ASan+UBSan and existing ZIP/DEFLATE regression tests.
- `docs/architecture/package/app-package-manifest-v1.md`,
  `docs/architecture/package/app-package-manifest-v1.schema.json` - draft v1
  manifest format and JSON schema for review.
- `docs/reviews/BH-PKG-P0-001B.md` - this document.

## 3. Draft v1 manifest format

A package is a single-disk ZIP archive with one root file `manifest.json`.
Required fields: `schema_version` (must be 1), `id`, `name`, `version`,
`publisher`, `entry_point`, `entry_sha256`, `target` (`arch`, `personality`),
`min_os_version`. Optional fields: `min_abi_version`, `assets`,
`dependencies`, `permissions`, `requirements` (`memory_profile`,
`memory_bytes`, `capabilities`).

The parser rejects duplicate keys at any object level, invalid UTF-8, control
characters, unsupported JSON escapes, non-integer numbers, unknown fields,
values beyond fixed capacity, missing required fields, invalid identifier,
version and path syntax, unsupported architectures, personalities, memory
profiles, capabilities and permissions, and excessive nesting. Manifest
content is size bounded (default 64 KiB) and nesting bounded (default 16).

`target.arch` accepts `x86_64`, `arm64`, `riscv64`, `arm32`, `riscv32`.
`target.personality` accepts `native`, `linux`, `android`.

Permission entries are closed-set requests only: `network`, `storage`,
`display`, `sensors`, `mmu`, `can`, `actuator`, `power`, `accelerator`,
`crypto`, `ipc`, `hmem`, `process_manage`, `fault_domain_manage`. They map to
existing capability concepts but grant no authority.

## 4. Package content validation

The existing ZIP reader performs archive structure validation (EOCD, central
directory, local headers, data descriptors, path safety, duplicate archive
names, CRC32, overlapping records, entry types, encryption, ZIP64,
multi-disk). Package validation maps ZIP errors to package statuses:

- Missing or directory `manifest.json` -> `BH_PKG_ERR_MANIFEST_MISSING`.
- Oversized manifest, archive, entry or workspace buffer -> `BH_PKG_ERR_LIMIT`.
- Unsafe archive path, duplicate archive entry, corrupted ZIP structure ->
  `BH_PKG_ERR_ZIP`.
- Symlink, special file, unsupported compression method -> 
  `BH_PKG_ERR_UNSUPPORTED_ENTRY`.
- Missing or directory entry point -> `BH_PKG_ERR_ENTRY_MISSING`.
- Missing or directory declared asset -> `BH_PKG_ERR_RESOURCE_MISSING`.
- Any file entry that is not `manifest.json`, the entry point or a declared
  asset -> `BH_PKG_ERR_UNDECLARED_CONTENT`. Directory entries are structural
  and allowed.
- File path that is a directory prefix of another file path -> 
  `BH_PKG_ERR_PATH_CONFLICT`. Duplicate asset paths, asset equal to entry
  point or `manifest.json`, and entry point equal to `manifest.json` are also
  rejected.
- Duplicate dependency identifiers and self-dependency ->
  `BH_PKG_ERR_DUPLICATE_IDENTITY`.
- ZIP CRC/decompression/read failure -> `BH_PKG_ERR_CONTENT`.
- Declared size mismatch -> `BH_PKG_ERR_SIZE_MISMATCH`.
- Declared SHA-256 mismatch -> `BH_PKG_ERR_DIGEST_MISMATCH`.

All content stays in caller-owned buffers. Nothing is extracted to a live
directory, installed or executed.

## 5. Integrity and signature status

- `bh_pkg_sha256()` reuses the existing audited vendored TF-PSA-Crypto code.
  All builds compile the vendored `sha256.c` with a minimal freestanding config
  and call its one-shot function. No new cryptographic algorithm was written.
  This avoids the PSA API path, which needs generated driver wrappers that are
  not tracked in this repository and pulls in host time headers.
- Entry-point and asset SHA-256 digests are verified independently of ZIP
  CRC32. ZIP CRC32 remains corruption detection only.
- Draft v1 has no signature field. `bh_pkg_result_t` always reports
  `BH_PKG_SIGNATURE_ABSENT` and `BH_PKG_TRUST_UNTRUSTED`. The inspection tool
  prints signature status as absent/unverified and never calls an unsigned
  package trusted.

## 6. Platform compatibility

`bh_pkg_check_compat()` is a pure function over a parsed manifest and a
platform description. It checks architecture, personality mask, memory profile
rank (`mpu_only` < `mmu_lite` < `mmu_full`), memory size, required OS/API
capabilities, allowed permission policy mask, minimum OS version and minimum
ABI version. It returns a bitmask of explicit reason bits plus the first
failing status in documented priority order. A denied permission request is an
incompatibility reason; it is never a grant.

## 7. Verification evidence

Reproduce from the repository root:

```bash
bash quality/tests/pkg/run_host_tests.sh
```

Observed results (host x86_64, GCC 13.3.0, Python 3.12.3):

| Check | Command | Status |
|---|---|---|
| Independent fixture generation | `python3 quality/tests/pkg/gen_pkg_fixtures.py <dir>` | PASS |
| Valid package fixtures (11 archives) | `test_pkg_validate` | PASS |
| Invalid package fixtures (59 cases) | `test_pkg_validate` | PASS |
| Compatibility matrix (5 archs, 3 personalities, memory, capabilities, permissions, OS/ABI) | `test_pkg_validate` | PASS |
| Parser, SHA-256 vectors and configurable limits | `test_pkg_validate` | PASS |
| Deterministic malformed-input cases | `test_pkg_validate` (50,000 package + 50,000 manifest) | PASS (100,000) |
| Host inspection tool (valid, incompatible, denied permission, invalid) | `bh_pkg_inspect` | PASS |
| ASan + UBSan | `-fsanitize=address,undefined` build of `test_pkg_validate` and tool | PASS |
| Existing DEFLATE regression (10,000 raw + 300 zlib) | `test_deflate_raw` | PASS |
| Existing ZIP regression (51 valid archives) | `test_zip_reader` | PASS |
| Existing ZIP malformed regression (39 fixtures + 100,000 iterations) | `test_zip_malformed` | PASS |
| Existing ZIP parallel regression (8 threads) | `test_zip_parallel` | PASS |
| CMake build / five-target QEMU matrix | `tools/run_qemu_matrix.py` | BLOCKED (CMake, cross-compilers and QEMU not installed) |
| `tools/agents/verify.py` | `python3 tools/agents/verify.py --changed-files <files>` | PASS (Agent Config, Layer References, Display Tiers, UI Assets, Scheduler Ownership; Syscall ABI SKIPPED: no ABI changes) |

Fixture categories include: valid native x86_64 package with assets,
dependencies, permissions and requirements; multi-architecture packages for
all five architectures; Linux and Android personality packages; minimal
package; stored entries; UTF-8 metadata and asset path; directory entries;
missing/malformed/directory/oversized/empty manifest; duplicate keys at top and
nested levels; invalid UTF-8, invalid escape and control escape; excessive
nesting; schema versions 0, 2 and string; missing and unknown fields; unknown
arch, personality, memory profile, capability and permission; invalid
identifiers, versions, OS versions, digest format and entry paths; missing
entry point; directory entry point; entry point equal to manifest; missing
asset; asset/entry/manifest conflicts; duplicate asset; duplicate and self
dependency; undeclared file; directory-prefix path conflict; entry/asset digest
mismatch; asset size mismatch; corrupted entry, asset and manifest; symlink
entry; duplicate ZIP entry; ZIP traversal; unsupported compression method.

## 8. Measurements (host x86_64, GCC -O2)

Host measurements only; no target-architecture measurements were taken.
Fixture: `native_x86_64` package (1,316 bytes; manifest 570 bytes; 3 declared
files including the manifest).

| Metric | Value |
|---|---|
| Manifest parse cost | 5.35 us per manifest (~186,800 parses/s) |
| Full package validation | 53.7 us per package (~18,600 packages/s, ~23.4 MB/s) |
| Temporary memory (caller workspace) | 320,916 bytes total |
| - ZIP entries (256 capacity) | 20,480 bytes |
| - ZIP name arena | 32,768 bytes |
| - Manifest buffer (80 KiB) | 81,920 bytes |
| - Entry buffer (128 KiB) | 131,072 bytes |
| - DEFLATE workspace | 2,484 bytes |
| - Result + manifest | 52,192 bytes |
| `sizeof(bh_pkg_manifest_t)` | 26,032 bytes |
| `sizeof(bh_pkg_result_t)` | 26,160 bytes |
| `sizeof(bh_pkg_workspace_t)` | 72 bytes |
| `bh_pkg_manifest.o` text/data/BSS | 14,399 / 528 / 0 bytes |
| `bh_pkg_validate.o` text/data/BSS | 7,201 / 0 / 0 bytes |
| `bh_pkg_sha256.o` text/data/BSS | 215 / 0 / 0 bytes |

The 528-byte data section of `bh_pkg_manifest.o` holds constant name tables and
string literals; there is no mutable global state. The library performs no
heap allocation.

## 9. Limitations

- Draft v1 is a review format, not a permanent package standard. It has no
  signature field and no install layout rules.
- ZIP64 is rejected, not decoded. Each uncompressed entry must fit in one
  caller buffer (default maximum 16 MiB). Manifest size is bounded to 64 KiB.
- Compatibility is a pure declaration check. It does not prove that a binary
  runs, that capabilities will be granted, or that a product accepts the
  package for installation.
- Permission requests are not enforced or granted. The platform policy mask is
  a caller-supplied check input only.
- SHA-256 verifies declared content bytes; it does not authenticate the
  manifest or the publisher. No signature verification or trusted publisher
  policy exists.
- Cross-compiler builds, CMake-based builds and the five-target QEMU matrix
  were not run because CMake, cross-compilers and QEMU are unavailable in this
  environment. The new code is freestanding C11 with no architecture-specific
  parts, no heap allocation and no mutable globals, but those target builds
  remain unverified.
- The existing `quality/tests/zip/run_host_tests.sh` includes unrelated image
  smoke tests whose link line predates the JPEG module added by BH-MEDIA-P1-001C.
  This task did not modify that script. The package runner runs the existing
  ZIP and DEFLATE regression tests directly.

## 10. Scope compliance

No changes were made to the kernel, capability ABI, ADR-056, native process
launcher, Android Binder, filesystem internals or desktop UI. No APK
installation, signature trust decision, dependency downloading, automatic
extraction, executable launching or OTA activation was implemented.
