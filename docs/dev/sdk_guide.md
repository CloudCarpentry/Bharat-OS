---
title: Bharat-OS SDK Developer Guide
status: Active
owner: Kernel Working Group
last_updated: "2026-12-31"
tags:
  - docs
  - dev
  - sdk
  - toolchain
see_also:
  - ../../interface/sdk/README.md
  - toolchain_guide.md
  - ../reviews/BH-SDK-006A.md
  - ../reviews/BH-SDK-006B.md
  - ../reviews/BH-SDK-006C.md
---

# Bharat-OS SDK developer guide

This guide covers the current SDK project in `interface/sdk/`, the compiler
wrapper `interface/sdk/bin/bh-clang`, the sysroot planner
`tools/sdk/build_sysroot.py`, and the offline validator
`tools/sdk/check_sdk.py`.

The SDK has two backends:

- `HOST`: hosted development on the developer machine. This keeps the quick
  start workflow.
- `NATIVE`: Bharat-OS target libraries for one explicit architecture. Native
  invocation requires an explicitly selected compatible compiler or an
  authoritative CMake toolchain file. It never silently falls back to the host
  compiler.

All tools work without QEMU, Renode, Clang, LLD or a cross compiler. The
validation tools are static. A valid static result does not prove native
compilation, linking, schedulability or production qualification.

## Linux and WSL

Run commands from the repository root.

```sh
# Host quick start through the wrapper.
interface/sdk/bin/bh-clang interface/sdk/examples/hello/main.c -o hello.bh
./hello.bh

# Standalone SDK build, tests and install (HOST).
cmake -S interface/sdk -B build/sdk -DBHARAT_SDK_BUILD_TESTS=ON
cmake --build build/sdk
ctest --test-dir build/sdk --output-on-failure
cmake --install build/sdk --prefix "$PWD/bharat-sdk"
```

## NATIVE SDK build and packaging

The NATIVE build compiles the authoritative Bharat-OS runtime and syscall
sources into the existing SDK libraries and generates syscall numbers with
`tools/abi/syscall_abi.py --generate`. It requires an explicit toolchain file,
`BHARAT_SDK_ARCH` and `BHARAT_SDK_PROFILE` (or `BHARAT_DEVICE_PROFILE`). The
memory model is derived from the architecture/profile unless
`BHARAT_SDK_MEMORY_MODEL` is set explicitly. HOST and NATIVE builds and
packages cannot be mixed.

For x86_64 with the available GCC cross toolchain (from the repository root):

```sh
# NATIVE SDK build with tests and examples.
cmake -S interface/sdk -B build/sdk-native-x86_64 -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=../../delivery/cmake/toolchains/x86_64-gcc.cmake \
  -DBHARAT_SDK_BACKEND=NATIVE \
  -DBHARAT_SDK_ARCH=x86_64 \
  -DBHARAT_SDK_PROFILE=DESKTOP \
  -DBHARAT_SDK_MEMORY_MODEL=MMU_FULL \
  -DBHARAT_SDK_BUILD_TESTS=ON \
  -DBHARAT_SDK_BUILD_EXAMPLES=ON
cmake --build build/sdk-native-x86_64
ctest --test-dir build/sdk-native-x86_64 --output-on-failure

# Clean installed sysroot plus manifest (required by bh-clang NATIVE links).
python3 tools/sdk/build_sysroot.py \
  --preset x86_64-qemu-desktop-debug --build-type Debug \
  --backend NATIVE --sdk-project \
  --toolchain-file delivery/cmake/toolchains/x86_64-gcc.cmake \
  --out-dir build/sysroot-native-x86_64-gcc

python3 tools/sdk/check_sdk.py check-sysroot \
  --sysroot build/sysroot-native-x86_64-gcc --headers \
  --expected-backend NATIVE --expected-arch x86_64 \
  --expected-memory-model MMU_FULL --json
```

For ARM64, use a matching `aarch64-*` toolchain and
`-DBHARAT_SDK_ARCH=arm64`; RISC-V, ARM32 and PIE/MPU paths use the same build
system and identity checks. Use `--preset arm64-edge --build-type Release
--backend NATIVE --sdk-project --toolchain-file <arm64-toolchain>` for an
ARM64 package.

### Native application compile and link commands

External CMake consumers use the installed package (the toolchain file must be
an absolute path or relative to the consumer source directory):

```sh
cmake -S /path/to/app -B /tmp/app-build -G Ninja \
  -DCMAKE_PREFIX_PATH="$PWD/build/sysroot-native-x86_64-gcc" \
  -DCMAKE_TOOLCHAIN_FILE="$PWD/delivery/cmake/toolchains/x86_64-gcc.cmake"
cmake --build /tmp/app-build
```

The installed `Bharat::sdk` target supplies freestanding compile definitions,
architecture/memory-model definitions, `-nostdlib`, entry selection and the
required SDK libraries. The package rejects a consumer requesting another
backend, architecture, profile or memory model.

`bh-clang` produces the same deterministic command and validates the manifest:

```sh
export BHARAT_SDK_BACKEND=NATIVE
export BHARAT_SDK_ARCH=x86_64
export BHARAT_SDK_TOOLCHAIN="$PWD/delivery/cmake/toolchains/x86_64-gcc.cmake"
export BHARAT_SDK_BUILD_DIR="$PWD/build/sysroot-native-x86_64-gcc"
interface/sdk/bin/bh-clang interface/sdk/examples/hello/main.c -o hello.bh
interface/sdk/bin/bh-clang interface/sdk/examples/hmem_buffer/main.c \
  -lbharat_compute -o hmem_buffer.bh
```

The wrapper uses freestanding flags, the target architecture flags, the
kernel's low identity base on x86_64 (`-Ttext-segment` for GNU ld, `--image-base`
for Clang/LLD), `-nostdlib -no-pie -Wl,-z,noexecstack -Wl,-u,_start` and never
adds HOST `-pthread`. With an installed prefix it reads headers from
`<prefix>/include` and archives from `<prefix>/lib` (or the flat build
output directory).

Missing-toolchain, missing-architecture and compiler-target mismatch
configurations fail with clear messages. Missing authoritative runtime sources
or generated syscall output also fail configure.

### Guest execution

QEMU is not installed in the current verification environment, so guest
execution is **BLOCKED**. Once QEMU and a matching Bharat-OS image are
available, boot the image with the generated `bharat_example_*` or external
ELF and capture the guest console. Until that runs, only compile, link and
package evidence is claimed for the NATIVE examples.

WSL uses the same Linux commands from the WSL shell. Keep the repository in
the Linux filesystem (for example `~/src/Bharat-OS`) for predictable file
permissions and path handling.

## Windows

Use either PowerShell with Python and CMake installed, or WSL.

PowerShell quick start:

```powershell
python interface/sdk/bin/bh-clang interface/sdk/examples/hello/main.c -o hello.bh
```

The `bh-clang` script is a POSIX `sh` script. On Windows it needs a POSIX
shell such as Git Bash, MSYS2 or WSL. Use `python tools/sdk/check_sdk.py`
directly from PowerShell for offline validation. Use forward slashes or let
`pathlib` normalize backslashes; manifest paths are always stored as relative
POSIX paths.

```powershell
python tools/sdk/build_sysroot.py --arch x86_64 --profile desktop --build-type Release --out-dir build/sysroot --dry-run
python tools/sdk/check_sdk.py audit-headers --repo-root . --json
```

## Installed SDK and external consumer

The installed SDK is self-contained. It installs the public headers under
`include/bharat/`, plus only the approved UAPI dependencies:
`bharat/memory/hmem.h`, `bharat/uapi/device/sensor.h` and
`bharat/uapi/device/actuator.h`. It does not copy the kernel or the full
`interface/include` tree.

```sh
cmake -S interface/sdk -B build/sdk -DBHARAT_SDK_BACKEND=HOST
cmake --build build/sdk
cmake --install build/sdk --prefix "$PWD/bharat-sdk"
```

A separate consumer project can use the existing package mechanism:

```cmake
find_package(BharatSDK CONFIG REQUIRED)
add_executable(app main.c)
target_link_libraries(app PRIVATE Bharat::sdk)
```

```sh
cmake -S my-app -B my-app-build -DCMAKE_PREFIX_PATH="$PWD/bharat-sdk"
cmake --build my-app-build
```

The package exports `BharatSDK_BACKEND` and `BharatSDK_INCLUDE_DIR` and keeps
installed includes relative to the package prefix, so the installation can be
moved to another directory. `find_package` rejects a mismatched
`BharatSDK_BACKEND` or `BHARAT_SDK_BACKEND` request. Public headers also reject
both backend macros in one translation unit, preventing accidental HOST/NATIVE
mixing.

An installed-header check compiles every installed header using only the
installed include directory and standard compiler headers. It also tests
repeated includes, forward and reverse include orders, dependency isolation
and existing ABI structure sizes. The CTest suite includes a separate consumer
project with relocation and backend mismatch checks.

## Host quick start (HOST backend)

`bh-clang` defaults to the `HOST` backend and the `cc` compiler. If
`interface/sdk/build-host` (or `BHARAT_SDK_BUILD_DIR`) has no
`libbharat_core.a`, the wrapper builds the hosted SDK with
`-DBHARAT_SDK_BACKEND=HOST`. This is the only automatic build path.

Compile-only operations (`-c`, `-E`, `-S`, `-M`, `-MM`, `-fsyntax-only`) never
link SDK archives and never start a build.

## Native backend isolation (NATIVE)

Select the backend and architecture explicitly:

```sh
export BHARAT_SDK_BACKEND=NATIVE
export BHARAT_SDK_ARCH=arm64
export BHARAT_SDK_CC=/path/to/compatible/clang-or-cross-compiler
# Or use an authoritative CMake toolchain file:
# export BHARAT_SDK_TOOLCHAIN="$PWD/delivery/cmake/toolchains/aarch64-elf-clang.cmake"
# Optional clang target triple when the compiler needs one:
# export BHARAT_SDK_TARGET=aarch64-unknown-none-elf
```

Native invocation rules:

- `BHARAT_SDK_ARCH` must be one of `x86_64`, `arm64`, `riscv64`, `arm32`,
  `riscv32`.
- A compiler must come from `BHARAT_SDK_CC` or from
  `BHARAT_SDK_TOOLCHAIN`. There is no default host compiler for `NATIVE`.
- The wrapper probes compiler target information (`-dumpmachine` or
  `-print-target-triple`, or through `--target=<triple>`). A compiler target
  that does not match the architecture fails.
- A conflicting `BHARAT_SDK_CC` and toolchain compiler fails.
- Linking requires prebuilt native libraries with a manifest. The wrapper
  rejects missing manifests, wrong backends, wrong architectures, missing
  required libraries and stale archive hashes. It never rebuilds native
  libraries with the `HOST` backend.
- Compile-only mode checks the compiler and architecture but does not require
  or link SDK libraries.

Target notes: the `--target` flag is only added when a target triple is
selected. GCC-style cross compilers normally report the target through
`-dumpmachine`; Clang toolchains use `CMAKE_C_COMPILER_TARGET`.

## Sysroot build plan and build

`tools/sdk/build_sysroot.py` reads the real `CMakePresets.json`. It does not
construct preset names.

Dry-run (reads presets only; no build, install, subprocess or file writes):

```sh
python3 tools/sdk/build_sysroot.py \
  --arch x86_64 --profile desktop --build-type Release \
  --out-dir build/sysroot --dry-run
```

Or select an existing preset directly:

```sh
python3 tools/sdk/build_sysroot.py \
  --preset arm64-edge --out-dir build/sysroot-arm64 --dry-run
```

The dry-run prints deterministic JSON with `"status": "PLANNED"`,
`"executed": false`, `"build_status": "NOT_RUN"` and
`"install_status": "NOT_RUN"`. It never reports `BUILT` or `INSTALLED`.

Validation covers architecture, device profile, build type, preset
existence/visibility, backend compatibility and safe output directory rules.
Absolute filesystem roots, drive roots, the repository root, existing files and
`..` traversal are rejected.

Remove `--dry-run` to configure, build and install. The tool writes
`<out-dir>/manifest.json` only after all commands succeed. The manifest keeps
the old keys (`architecture`, `profile`, `build_type`, `source_preset`) and
records available `sdk_version`, `backend`, `preset`, `source_revision`,
`build_configuration`, `abi_provenance`, installed public headers and
libraries with SHA-256 and file sizes. Missing provenance is stored as `null`,
never invented.

## Artifact and sysroot validation

```sh
# Prebuilt or installed SDK library set.
python3 tools/sdk/check_sdk.py check-artifacts \
  --sdk-dir build/sdk \
  --expected-arch x86_64 --expected-backend NATIVE --json

# Full sysroot with manifest and installed public headers.
python3 tools/sdk/check_sdk.py check-sysroot \
  --sysroot bharat-sdk --headers --json

# Public header boundary audit against repository install rules.
python3 tools/sdk/check_sdk.py audit-headers --repo-root . --json
```

Checks include:

- Manifest structure, backend and architecture.
- Required library set (`core`, `process`, `ipc`, `device`, `cap`; `compute`
  when requested or listed).
- Independent ELF member architecture inspection inside Unix `ar` archives.
  An archive filename is never treated as architecture proof.
- Recorded file availability, SHA-256 and size for stale/missing/mixed files.
- Preset, profile, build type, SDK version and ABI provenance consistency.
- Unlisted or extra libraries/headers in a sysroot.

Exit codes: `0` for valid (or unresolved unless `--strict`), `1` for
confirmed invalid configuration or strict unresolved findings, `2` for command
or path errors. `--allow-missing-manifest` exists only for the HOST quick-start
workflow; `NATIVE` always requires a manifest.

## Public SDK boundary

`audit-headers` statically follows public includes using the same include
search paths as the existing checker
`interface/sdk/tests/check_public_headers.cmake`:
`interface/sdk/include`, `interface/uapi`, `interface/include`.

It reports:

- Missing exported UAPI headers, including transitive dependencies of installed
  headers.
- Source-tree or absolute include paths that leak into public headers.
- Kernel-private header dependencies.
- Unresolved generated headers.
- Private include-path dependencies.
- Native backend implementation headers that are not in the installed public
  header set. These findings carry a classification such as valid private
  implementation dependency or architecture/authority work.

BH-SDK-006B fixed the sensor and actuator UAPI packaging errors. BH-SDK-006C
resolved the two native build-integration defects (the direct `bh_syscall.h`
and `bharat/syscalls.h` dependencies). The audit reports no errors for the
current tree; four native implementation warnings remain classified as
explicit private build-closure dependencies and are documented in
`docs/reviews/BH-SDK-006C.md`.

This is a static dependency audit. It is not proof that all headers compile.
The clean-install `check_public_headers.cmake` test is the compile check for
installed headers. Native backend headers outside the installed public set
need separate native build work; this tool does not change public header
semantics.

## Tests

```sh
PYTHONPATH=build/host-tools/pylib:$PWD python3 -m pytest \
  quality/tests/tools/test_sdk_tooling.py -q
bash interface/sdk/tests/test_bh_clang.sh
cmake -S interface/sdk -B build/sdk -DBHARAT_SDK_BACKEND=HOST \
  -DBHARAT_SDK_BUILD_TESTS=ON -DBHARAT_SDK_BUILD_EXAMPLES=ON
cmake --build build/sdk
ctest --test-dir build/sdk --output-on-failure
python3 tools/sdk/check_sdk.py audit-headers --repo-root . --json
```

# NATIVE compile/link/package tests (no host execution of bare-metal ELFs).
cmake -S interface/sdk -B build/sdk-native-x86_64 -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=../../delivery/cmake/toolchains/x86_64-gcc.cmake \
  -DBHARAT_SDK_BACKEND=NATIVE -DBHARAT_SDK_ARCH=x86_64 \
  -DBHARAT_SDK_PROFILE=DESKTOP -DBHARAT_SDK_MEMORY_MODEL=MMU_FULL \
  -DBHARAT_SDK_BUILD_TESTS=ON -DBHARAT_SDK_BUILD_EXAMPLES=ON
cmake --build build/sdk-native-x86_64
ctest --test-dir build/sdk-native-x86_64 --output-on-failure
```

The CTest suite installs to a clean prefix, compiles every installed header
with each available compiler in test scope, and builds/runs the separate CMake
consumer before and after relocating the SDK install on HOST. For NATIVE it
builds and relocates the consumer, verifies its ELF architecture, links the
acceptance examples with `Bharat::sdk`, and does not execute bare-metal ELFs on
the host. The wrapper/Python tests use mocked compilers and synthetic ELF/ar
archives for validation logic, while the x86_64 GCC NATIVE build links real
generated headers and authoritative runtime artifacts. Guest execution and
ARM64/RISC-V/Clang/LLD runs remain `BLOCKED`/`NOT_RUN` until those toolchains
and QEMU are available.
