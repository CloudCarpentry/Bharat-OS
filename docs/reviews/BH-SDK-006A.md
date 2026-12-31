---
title: "BH-SDK-006A: Native SDK Toolchain Isolation, Sysroot and Developer Readiness"
status: Implemented
owner: Kernel Working Group
last_updated: "2026-12-31"
tags:
  - review
  - sdk
  - toolchain
see_also:
  - docs/dev/sdk_guide.md
  - interface/sdk/README.md
  - interface/sdk/tests/check_public_headers.cmake
---

# BH-SDK-006A engineering review

## Scope

Implemented files:

- `tools/sdk/sdk_checks.py`: shared offline logic for preset resolution,
  deterministic sysroot plans, manifest writing/validation, independent
  archive/ELF architecture inspection, artifact consistency checks and public
  header boundary audit.
- `tools/sdk/build_sysroot.py`: resolves real visible `CMakePresets.json`
  presets, validates architecture/profile/build type/backend/output directory,
  prints a deterministic dry-run plan and writes an observed manifest after a
  real install.
- `tools/sdk/check_sdk.py`: CLI with `check-artifacts`, `check-sysroot` and
  `audit-headers` subcommands, JSON output and strict exit-code handling.
- `interface/sdk/bin/bh-clang`: explicit HOST/NATIVE isolation, compiler target
  probing, authoritative toolchain file support, separate compile-only and link
  paths, and manifest-backed native library validation.
- `interface/sdk/tests/test_bh_clang.sh`: updated wrapper regression tests with
  synthetic ELF/ar archives, manifests and a mocked compiler.
- `quality/tests/tools/test_sdk_tooling.py`: 66 host-only Python tests.
- `docs/dev/sdk_guide.md`, `interface/sdk/README.md` and
  `docs/dev/toolchain_guide.md`: updated Linux, WSL and Windows instructions.

No kernel, scheduler, process management, syscall ABI, personality runtime,
native SDK public function semantics, memory manager/HMEM runtime, GUI,
product target YAML or central qualification reporting file was modified.

## Audit findings against the baseline

### WP2 — Sysroot build planning

The baseline `tools/sdk/build_sysroot.py` constructed
`{arch}-qemu-{profile}-{buildtype}` and assumed that preset existed. It did not
validate the architecture, profile, build type, preset visibility, existing
preset identity or backend, and it reported "correctly built" even on a
dry-run.

The replacement resolves actual configure presets from `CMakePresets.json`
with inheritance applied. It validates every requested field, rejects hidden
or missing presets and mismatched backend selections, and emits a
deterministic JSON plan with `status=PLANNED`, `executed=false`,
`build_status=NOT_RUN` and `install_status=NOT_RUN` for dry-run. Dry-run does
not call `subprocess.run` or write files. Real execution sets `BUILT` and
`INSTALLED` only after the corresponding commands complete.

### WP3 — HOST/NATIVE compiler isolation

The baseline `bh-clang` defaulted to `cc` for `NATIVE`, so it could silently
try an ordinary host compiler for a cross architecture. It also checked
library presence before compile-only operations and accepted any files named
`libbharat_*.a` without checking backend, architecture or content.

The hardened wrapper:

- defaults to `HOST` with `cc` and keeps the hosted quick-start auto-build;
- requires `BHARAT_SDK_CC` or an existing authoritative
  `BHARAT_SDK_TOOLCHAIN` file for `NATIVE`, with no default host compiler;
- reads `CMAKE_C_COMPILER` and `CMAKE_C_COMPILER_TARGET` from the selected
  toolchain file when present;
- probes compiler target information and rejects missing, unavailable or
  incompatible targets;
- passes the selected `--target` flag when a target triple is used;
- keeps compile-only/preprocess/assembly/dependency checks separate from link
  operations and never auto-builds in compile-only mode;
- requires manifest provenance for native links, including backend and
  architecture agreement, required libraries and current file hashes;
- rejects HOST links against native manifest libraries and native links
  against host or missing manifests.

### WP4 and WP5 — SDK artifact identity and manifests

The baseline manifest recorded only `architecture`, `profile`, `build_type`
and `source_preset`, with no library list, hashes, backend, SDK version, source
revision, selected preset details or ABI provenance.

The manifest keeps those legacy keys for compatibility and adds:

- `schema_version`, `sdk_version`, `backend`, `preset`, `source_revision`
  with `source_revision_status`, `build_configuration` and optional
  `abi_provenance` (`BH_SDK_ABI_VERSION` read from the SDK header when
  available);
- `public_headers` and `libraries` entries with relative POSIX paths, SHA-256
  and file size.

Missing provenance values are stored as `null`, never manufactured. Validation
rejects: missing manifest for `NATIVE` or required provenance; malformed
manifests and unsafe paths; wrong backend/architecture/profile/build type/
preset/version; stale file size or SHA-256; missing recorded files; malformed
or wrong-architecture archives; mixed-architecture unlisted artifacts; and
reports unlisted same-architecture files and missing ABI/source-revision
evidence explicitly.

Archive validation reuses `tools/bench/archive_footprint.py` for structure and
`tools/bench/elf_footprint.py` for ELF class/machine mapping. It inspects ELF
members inside each archive; an archive filename is not architecture proof.
The tool never deletes user directories or artifacts.

### WP6 — Public SDK boundary audit

Static audit of `interface/sdk/include/bharat/` against the install rules in
`interface/sdk/CMakeLists.txt` and the include-path authority in
`interface/sdk/tests/check_public_headers.cmake` found:

- 12 public headers scanned.
- **2 confirmed boundary errors:** `bharat/actuator.h` includes
  `bharat/uapi/device/actuator.h` and `bharat/sensor.h` includes
  `bharat/uapi/device/sensor.h`. Both headers resolve under
  `interface/include/` in the build tree but are not exported by the SDK
  install rules, so an installed sysroot is missing them.
- **0 kernel-private dependencies** in the public SDK headers.
- **7 native backend header findings:** native implementation sources
  (`hmem_native.c`, `thread_native.c`, `native_backend.c`) depend on
  `bharat/core/status.h`, `bharat/syscall.h`, `bharat/system.h` (not present
  in public include paths), `bharat/runtime/runtime.h` and `thread_user.h`
  (private `core/lib` headers), plus `bharat/uapi/init/bootstrap.h` and
  `bharat/syscalls.h` (not exported by SDK install rules).

These are static findings requiring a subsequent native SDK build investigation.
No public header metadata or native SDK source semantics were changed here.
The compile-based `check_public_headers.cmake` check remains the compile
authority; static audit is not proof that all headers compile.

## Verification evidence

Environment: local workspace with Python 3.12, workspace-local pytest/PyYAML
in `build/host-tools/pylib`, host `gcc`/`cc` and CMake. Clang, LLD and cross
compilers needed for a real native SDK build were not used or required.

| Gate | Command | Status |
|---|---|---|
| Python syntax | `python3 -m py_compile tools/sdk/sdk_checks.py tools/sdk/build_sysroot.py tools/sdk/check_sdk.py` | PASS |
| Shell syntax | `sh -n interface/sdk/bin/bh-clang && bash -n interface/sdk/tests/test_bh_clang.sh` | PASS |
| Focused Python tests | `PYTHONPATH=build/host-tools/pylib:$PWD python3 -m pytest quality/tests/tools/test_sdk_tooling.py -q` | PASS (66 passed) |
| Wrapper shell tests | `bash interface/sdk/tests/test_bh_clang.sh` | PASS (17 cases) |
| Dry-run plan smoke | `python3 tools/sdk/build_sysroot.py --preset arm64-edge --out-dir build/sdk-plan-test --dry-run` | PASS (`PLANNED`, `NOT_RUN`, no writes) |
| Public header audit smoke | `python3 tools/sdk/check_sdk.py audit-headers --repo-root . --json` | FINDINGS (2 errors, 7 warnings; no compile claim) |
| Changed-file linters | `python3 tools/agents/verify.py --changed-files ... --linters-only` | PASS |
| Syscall ABI check | `python3 tools/abi/syscall_abi.py --check` | PASS (no ABI changes) |
| Diff hygiene | `git diff --check` | PASS |
| Real native compile/link/execution | requires native Clang/LLD/cross toolchain | BLOCKED / NOT_RUN |
| QEMU / Renode execution | not applicable to static tooling verification | NOT_RUN |

## Limitations and honesty notes

- Test fixtures use synthetic ELF headers inside temporary ar archives and a
  mocked compiler executable. They verify tooling behavior, not real native
  code generation or link compatibility.
- No dummy native library exists in the repository; synthetic fixtures live
  only in temporary test directories and are never reported as genuine SDK
  components.
- The public header audit is static. The two missing UAPI exports and the
  native backend private/unavailable headers are reported findings, not fixed
  public headers or build definitions.
- Real native SDK compilation, linking, execution and installed-sysroot
  qualification remain blocked until a compatible native compiler/toolchain is
  available. A valid static manifest or plan does not prove production
  qualification.
