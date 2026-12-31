---
title: "BH-SDK-006C: Native SDK Build Dependency Closure and Application Integration"
status: Implemented
owner: Kernel Working Group
last_updated: "2026-12-31"
tags:
  - review
  - sdk
  - native
  - build
see_also:
  - docs/dev/sdk_guide.md
  - interface/sdk/README.md
  - interface/sdk/examples/README.md
  - docs/reviews/BH-SDK-006B.md
---

# BH-SDK-006C engineering review

## Scope

Implemented files:

- `interface/sdk/CMakeLists.txt`: standalone NATIVE SDK build closure, explicit
  toolchain/architecture/profile/memory-model identity checks, configure-time
  authoritative syscall generation, private include closure, authoritative
  runtime/syscall source compilation, HOST/NATIVE link separation and clear
  missing-toolchain/missing-artifact configuration errors.
- `interface/sdk/lib/internal/native_support.h`,
  `interface/sdk/lib/runtime/native_support.c`,
  `interface/sdk/lib/runtime/native_syscall_bridge.c`: private NATIVE support
  boundary that consumes generated syscall numbers and the authoritative
  runtime/UAPI headers without exporting them.
- `interface/sdk/lib/runtime/native_backend.c`: complete native `bh_backend_*`
  implementation (console write, `QUERY_SYSTEM` system information, monotonic
  time, sleep tick conversion and process exit), replacing the stale
  `bh_runtime_abort`/`bh_runtime_debug_print` symbols and undefined `bharat_exit`.
- `interface/sdk/lib/memory/hmem_native.c`: corrected `bh_hmem_get_info` name,
  current `bh_hmem_create_args_t` layout, generated syscall numbers, public SDK
  status mapping and no UAPI/SDK status enum collision.
- `interface/sdk/examples/hmem_buffer/main.c`: removed hosted libc `<string.h>`
  dependency so the same example compiles for HOST and freestanding NATIVE.
- `interface/sdk/bin/bh-clang`: NATIVE compile/link flags, installed-prefix
  include/library discovery, GNU ld/LLD x86_64 image-base selection, and no
  HOST `-pthread` in NATIVE links.
- `interface/sdk/cmake/BharatSDKConfig.cmake.in`: exports and validates
  `BharatSDK_BACKEND`, `BharatSDK_ARCH`, `BharatSDK_PROFILE`,
  `BharatSDK_MEMORY_MODEL` and `BharatSDK_PERSONALITY`; rejects backend,
  architecture, profile or memory-model mismatches.
- `interface/sdk/tests/CMakeLists.txt`,
  `interface/sdk/tests/check_cmake_consumer.cmake`,
  `interface/sdk/tests/check_native_elf.cmake`,
  `interface/sdk/tests/consumer/CMakeLists.txt`,
  `interface/sdk/tests/consumer/main.c`: HOST runnable tests remain; NATIVE
  tests are compile/link/package checks with ELF identity verification and an
  installed-package consumer that references all SDK libraries.
- `tools/sdk/sdk_checks.py`, `tools/sdk/check_sdk.py`,
  `tools/sdk/build_sysroot.py`: NATIVE standalone SDK sysroot planning
  (`--sdk-project`), toolchain/memory-model override, observed manifest
  `memory_model`, and corresponding artifact validation.
- `delivery/cmake/modules/BharatCommon.cmake`: use GNU ld `-Ttext-segment` for
  x86_64 when the compiler is not Clang while preserving LLD `--image-base`.
- `quality/tests/tools/test_sdk_tooling.py`: updated native header audit
  expectations and added NATIVE SDK project planning checks.
- `interface/sdk/examples/README.md`, `interface/sdk/README.md`,
  `docs/dev/sdk_guide.md`, this review: packaging instructions, evidence
  distinction and blockers.

No kernel, scheduler, syscall ABI/numbering, capability authorization, HMEM
kernel semantics or GUI code was changed. No public SDK header layout or
function semantics was changed.

## Native dependency closure

The NATIVE SDK build compiles the existing OS sources and SDK backend sources
into the existing SDK libraries; there is no parallel build system.

| SDK library | NATIVE sources / dependencies |
|---|---|
| `bharat_core` | SDK `core.c`, `native_backend.c`, `native_support.c`, `native_syscall_bridge.c`; authoritative `core/lib/runtime/src/{runtime.c,freestanding_string.c,divide.c,crt0.c}` (and `pie_start.c` for PIE); `core/lib/syscall/common/syscall.c`; `experience/user/sdk/lib/syscall/syscall_<arch>.S`. |
| `bharat_process` | SDK `process.c`, `thread.c`, `thread_native.c`; authoritative runtime/syscall symbols from `bharat_core`. |
| `bharat_compute` | SDK `hmem_native.c`, `tensor.c`; private syscall bridge and generated numbers from `bharat_core`. |
| `bharat_ipc`, `bharat_device`, `bharat_cap` | Existing SDK components, linked with the same native closure. |

Generated integration: configure runs the same authoritative generator as the
OS build:

```sh
python3 tools/abi/syscall_abi.py --generate \
  --output-inc <build>/generated/personalities/native/native_syscall_table.inc \
  --output-def <build>/generated/include/bharat/uapi/syscall/generated/table.def \
  --output-numbers <build>/generated/include/bharat/uapi/syscall/generated/numbers.h
```

The generated include directory is a private include path only. Private
includes also cover `interface/include`, `interface/uapi`, `core/lib`,
`core/lib/include`, `core/lib/vm/include`, `core/lib/runtime/include` and the
freestanding string configuration headers. They are `PRIVATE` and are never
installed. The installed public SDK still contains only the approved 15 headers.

Previously composite status headers were included together by
`hmem_native.c`; that collision was an actual integration defect. The new
private bridge keeps the authoritative `bh_syscall.h` declaration in its own
translation unit while the public SDK uses its own `BH_ERR_*` status model.

## HOST/NATIVE separation and identity

- HOST uses `host_backend.c`, `hmem_host.c`, `thread_host.c` and `Threads::Threads`.
- NATIVE uses native backends and never links pthread; `-nostdlib` and the
  entry symbol come from the NATIVE interface target.
- Native compile options mirror the OS userspace policy: freestanding flags,
  architecture flags, `-fno-pie -fno-PIC` for non-PIE (`-fPIC`/`-fPIE` with
  `-ftls-model=local-exec` for PIE/MPU), and memory-model definitions.
- Native link options are freestanding and deterministic:
  non-PIE: `-nostdlib -no-pie -Wl,-z,noexecstack -Wl,-u,_start` plus x86_64
  `-Wl,-Ttext-segment=0x40000000` (GNU ld) or `-Wl,--image-base=0x40000000`
  (Clang/LLD); PIE/MPU: `-pie --no-dynamic-linker -z,norelro -z,text
  -z,max-page-size=4096 --entry=bharat_pie_start -u,bharat_pie_start`.
- Configuration rejects NATIVE without a toolchain file, without
  `BHARAT_SDK_ARCH`, without a profile, with an unsupported architecture
  compiler target, with invalid memory model (including MMU_FULL on 32-bit),
  and with non-NATIVE personality. Missing authoritative runtime sources or the
  syscall generator also fail configure with explicit messages.
- The installed package records backend, architecture, profile, memory model
  and personality and rejects a consumer request for a different backend,
  architecture, profile or memory model.

## Audit warning resolution

Audit baseline had five classified native implementation warnings. Two were
actual build integration defects and are resolved:

| Finding | Resolution |
|---|---|
| `bharat/uapi/syscall/bh_syscall.h` in `hmem_native.c` | Removed from public-header-consuming TU; generated `bh_syscall_numbers.h` is consumed privately and the authoritative declaration lives in `native_syscall_bridge.c`. |
| `bharat/syscalls.h` in `native_backend.c` | Removed; native backend implements the SDK contract directly through generated syscalls and private runtime helpers. |

Remaining classified warnings are explicit private implementation dependencies
wired by the NATIVE build closure (generated syscall numbers, `runtime.h`,
`bootstrap.h`, `thread_user.h`). They are not installed or exposed as public
headers. Current static audit: `VALID`, 15 public headers, 0 errors,
4 classified warnings.

## External application acceptance

Examples are prepared as freestanding NATIVE applications using the public SDK
only. See `interface/sdk/examples/README.md` for the per-example compile, link,
package and guest-execution matrix. All five acceptance examples compile and
link with the installed x86_64 NATIVE package via CMake and with `bh-clang`.
Package evidence is a clean installed sysroot with a valid manifest. Guest
execution was not run because QEMU is not installed in this environment and is
explicitly **BLOCKED**.

## Verification evidence

Environment: local VM, GCC 13.3.0, `x86_64-linux-gnu-gcc`/`ld` 2.39, CMake
4.5.2, Ninja, Python 3.12. Clang, LLD, ARM64 cross compilers and QEMU are not
installed.

| Gate | Command | Status |
|---|---|---|
| Native SDK configure/build | `cmake -S interface/sdk -B build/sdk-native-006c -G Ninja -DCMAKE_TOOLCHAIN_FILE=../../delivery/cmake/toolchains/x86_64-gcc.cmake -DBHARAT_SDK_BACKEND=NATIVE -DBHARAT_SDK_ARCH=x86_64 -DBHARAT_SDK_PROFILE=DESKTOP -DBHARAT_SDK_MEMORY_MODEL=MMU_FULL -DBHARAT_SDK_BUILD_TESTS=ON -DBHARAT_SDK_BUILD_EXAMPLES=ON && cmake --build build/sdk-native-006c` | PASS |
| Native CTest (headers, consumer relocation, wrapper, native ELF links) | `ctest --test-dir build/sdk-native-006c --output-on-failure` | PASS (8/8) |
| NATIVE sysroot package/manifest | `python3 tools/sdk/build_sysroot.py --preset x86_64-qemu-desktop-debug --build-type Debug --backend NATIVE --sdk-project --toolchain-file delivery/cmake/toolchains/x86_64-gcc.cmake --out-dir build/sysroot-native-x86_64-gcc` | PASS |
| Installed sysroot check | `python3 tools/sdk/check_sdk.py check-sysroot --sysroot build/sysroot-native-x86_64-gcc --headers --json` | PASS (`VALID`, valid headers) |
| HOST SDK configure/build/CTest | `cmake -S interface/sdk -B build/sdk-host-006c -DBHARAT_SDK_BACKEND=HOST -DBHARAT_SDK_BUILD_TESTS=ON -DBHARAT_SDK_BUILD_EXAMPLES=ON && cmake --build build/sdk-host-006c && ctest --test-dir build/sdk-host-006c --output-on-failure` | PASS (7/7) |
| Existing SDK tooling tests | `PYTHONPATH=build/host-tools/pylib:$PWD python3 -m pytest quality/tests/tools/test_sdk_tooling.py -q` | PASS |
| Wrapper shell tests | `bash interface/sdk/tests/test_bh_clang.sh` | PASS |
| Public header audit | `python3 tools/sdk/check_sdk.py audit-headers --repo-root . --json` | PASS (`VALID`, 15 headers, 0 errors, 4 classified warnings) |
| Native config guards | missing toolchain, missing arch, and x86_64 compiler/arm64 arch mismatch configure attempts | PASS (fail with clear messages) |
| External wrapper links | `bh-clang` on `hello`, `timer`, `threads`, `ipc_pingpong`, `hmem_buffer` against installed sysroot | PASS (five ELF64 x86_64 statically linked executables) |
| External CMake package links | External temp project using installed `Bharat::sdk` for the five examples | PASS (five ELF64 x86_64 executables) |
| Syscall ABI check | `python3 tools/abi/syscall_abi.py --check` | PASS |
| Changed-file linters | `python3 tools/agents/verify.py --changed-files ... --linters-only` | PASS for agent config, layer references, display tiers, UI assets, scheduler ownership and syscall ABI; ABI manifests BLOCKED (missing Python module `pycparser`) |
| Diff hygiene | `git diff --check` | PASS |
| Guest QEMU execution | QEMU binaries not installed | BLOCKED / NOT_RUN |
| Clang/LLD/ARM64/RISC-V native links | toolchains not installed | BLOCKED / NOT_RUN |

## Limitations and remaining blockers

- Guest execution (and therefore runtime behavior of hello, timer, threads,
  IPC and HMEM on Bharat-OS) remains unverified until QEMU and a matching OS
  image are available. The exact reproduction commands are in
  `docs/dev/sdk_guide.md`.
- Only x86_64 GCC was compiled and linked here. ARM64, RISC-V, ARM32, PIE/MPU
  and Clang/LLD paths have CMake support but were not executed.
- SDK IPC, capability, device, sensor, actuator and accelerator APIs remain
  narrow stubs returning `BH_ERR_UNSUPPORTED`; they compile and link, but this
  task did not add kernel or SDK IPC semantics.
- HMEM guest behavior depends on the target kernel's experimental HMEM support
  (MMU builds; MPU returns unsupported) and was not executed.
