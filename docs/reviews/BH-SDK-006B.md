---
title: "BH-SDK-006B: Installed SDK Public API and Application Portability"
status: Implemented
owner: Kernel Working Group
last_updated: "2026-12-31"
tags:
  - review
  - sdk
  - portability
see_also:
  - docs/dev/sdk_guide.md
  - interface/sdk/README.md
  - interface/sdk/examples/README.md
  - docs/reviews/BH-SDK-006A.md
---

# BH-SDK-006B engineering review

## Scope

Implemented files:

- `interface/sdk/CMakeLists.txt`: exports only approved public headers
  (`bharat/uapi/device/sensor.h` and `bharat/uapi/device/actuator.h` in
  addition to `include/` and `bharat/memory/hmem.h`), adds backend compile
  definitions to exported targets, and links the narrow sensor/actuator host
  stubs into `bharat_device`.
- `interface/sdk/cmake/BharatSDKConfig.cmake.in`: rejects a mismatched
  `BharatSDK_BACKEND`/`BHARAT_SDK_BACKEND` request, exports
  `BharatSDK_BACKEND` and `BharatSDK_INCLUDE_DIR`, and checks exported target
  backend definitions.
- `interface/sdk/include/bharat/types.h`: rejects translation units that
  define both `BHARAT_SDK_BACKEND_HOST` and `BHARAT_SDK_BACKEND_NATIVE`.
- `interface/sdk/lib/device/sensor.c`, actuator.c: fail-closed host symbols
  returning `BH_ERR_UNSUPPORTED` for the public declarations that previously
  had no definitions.
- `interface/sdk/lib/memory/hmem_native.c`,
  `interface/sdk/lib/runtime/native_backend.c`: corrected stale includes and
  calls to authoritative declarations.
- `interface/sdk/examples/actuator_control`, `capability_query`,
  `hmem_buffer`; updated `sensor_reader`; `interface/sdk/examples/README.md`
  distinguishes runnable host examples from compile-only checks.
- `interface/sdk/tests/check_public_headers.cmake`: clean install, compiles
  every installed header separately, checks repeated and forward/reverse
  include orders, enforces dependency paths under the installed include
  directory, and compiles ABI size assertions.
- `interface/sdk/tests/check_cmake_consumer.cmake`,
  `interface/sdk/tests/consumer/`: separate consumer project using
  `find_package(BharatSDK CONFIG REQUIRED)`, includes relocation and backend
  mismatch tests.
- `interface/sdk/tests/installed_abi_sizes.c`: compile-time size/offset checks
  for existing public SDK layouts.
- `tools/sdk/sdk_checks.py`: parses multi-file install rules, follows
  transitive public includes, detects source-tree include paths, and classifies
  native implementation header findings.
- `quality/tests/tools/test_sdk_tooling.py`: updated public audit expectations
  while keeping the 66-test suite.

No kernel, scheduler, GUI, syscall ABI, personality or native privilege
semantics were changed. No public structure layout was changed. No dummy native
libraries were added.

## Public packaging fixes

The installed SDK now contains 15 headers:

- the 12 headers under `interface/sdk/include/bharat/`;
- `bharat/memory/hmem.h`;
- `bharat/uapi/device/sensor.h`;
- `bharat/uapi/device/actuator.h`.

The audit no longer reports `missing_exported_uapi_header` for
`bharat/sensor.h` or `bharat/actuator.h`. The full `interface/include` tree is
not copied. Installed CMake targets use only
`${_IMPORT_PREFIX}/include`; the consumer test rejects source-tree include
paths.

## Native backend finding review

The seven findings from BH-SDK-006A are classified as follows:

| Finding | Source | Classification | Resolution / remaining state |
|---|---|---|---|
| `bharat/core/status.h` | `lib/memory/hmem_native.c` | Incorrect include | Header does not exist. Replaced with `<bharat/types.h>` for SDK status types. |
| `bharat/syscall.h` | `lib/memory/hmem_native.c` | Incorrect include | Header and `bh_syscall1()` do not exist. Uses `<bharat/uapi/syscall/bh_syscall.h>` and `bharat_syscall()`. Exporting generated syscall numbers remains architecture/authority work. |
| `bharat/system.h` | `lib/runtime/native_backend.c` | Incorrect include | Header does not exist. Removed; uses official `bharat_exit()`/`bharat_write()` declarations from `<bharat/syscalls.h>`. |
| `bharat/syscalls.h` | `lib/runtime/native_backend.c` | Valid private implementation dependency | In-tree native build provides `interface/include`; this header is not part of the installed public SDK. Native backend completeness still needs native runtime/authority work. |
| `bharat/uapi/init/bootstrap.h` | `lib/process/thread_native.c` | Valid private implementation dependency | In-tree native runtime uses startup data through `interface/include`; installed public headers do not expose it. |
| `bharat/runtime/runtime.h` | `lib/process/thread_native.c` | Valid private implementation dependency | Private `core/lib/runtime` include; in-tree native build links `bharat_libruntime`. |
| `thread_user.h` | `lib/process/thread_native.c` | Valid private implementation dependency | Private `core/lib` thread helpers used by the in-tree native build. |

Current static audit result: `status=VALID`, `errors=0`, `warnings=5` (the
remaining classified native implementation dependencies). Standalone NATIVE
CMake builds still require the native compiler, generated syscall header and
in-tree private runtime include/library setup; this task did not manufacture
them.

## Installed-header compilation checks

`check_public_headers.cmake` creates a temporary clean installation and:

1. Requires the approved UAPI headers and rejects non-public headers such as
   `bharat/syscalls.h`, `bharat/runtime/runtime.h`, `thread_user.h` and
   `bharat/uapi/init/bootstrap.h`.
2. Clears compiler include environment variables and works outside the source
   tree.
3. Compiles a separate C translation unit for every installed header with only
   `-I <installed-prefix>/include` and standard compiler headers.
4. Includes each header twice in its standalone unit, plus forward-order and
   reverse-order aggregate units.
5. Runs `-MM` dependency scans and fails if any non-system dependency is
   outside the installed include directory.
6. Compiles `installed_abi_sizes.c` with static assertions for existing ABI
   sizes and offsets.
7. Verifies that defining both backend macros fails compilation.

## CMake package and consumer checks

The consumer project uses the existing `find_package(BharatSDK CONFIG
REQUIRED)` mechanism and links `Bharat::sdk`. The check builds and runs it
against a fresh install, relocates the whole install directory, removes the
original prefix, and builds and runs again from the moved prefix. It also
fails configuration when `BharatSDK_BACKEND` or `BHARAT_SDK_BACKEND` requests a
different backend from the installed package.

## Examples

`hello`, `timer`, `threads` and `hmem_buffer` are runnable on HOST with real
HOST implementations. `sensor_reader`, `actuator_control`, `ipc_pingpong`,
`capability_query`, `device_enum`, `accelerator_relu` and `gui_hello` link and
run on HOST, but report `BH_ERR_UNSUPPORTED` where no HOST backend exists. They
do not emulate native runtime execution. Compile-only header and ABI checks do
not claim runtime support.

## Verification evidence

Environment: local workspace with GCC 13.3.0 (`cc`), CMake 4.5.2 and GNU make.
Clang and cross compilers are not installed in this environment.

| Gate | Command | Status |
|---|---|---|
| Existing SDK tooling tests | `PYTHONPATH=build/host-tools/pylib:$PWD python3 -m pytest quality/tests/tools/test_sdk_tooling.py -q` | PASS (66 passed) |
| HOST SDK configure/build | `cmake -S interface/sdk -B build/sdk-006b -DBHARAT_SDK_BACKEND=HOST -DBHARAT_SDK_BUILD_TESTS=ON -DBHARAT_SDK_BUILD_EXAMPLES=ON && cmake --build build/sdk-006b -j2` | PASS |
| SDK CTest (includes installed headers and CMake consumer) | `ctest --test-dir build/sdk-006b --output-on-failure -j2` | PASS (7/7) |
| Public header audit | `python3 tools/sdk/check_sdk.py audit-headers --repo-root . --json` | PASS with findings: `VALID`, 15 headers, 0 errors, 5 classified warnings |
| Compiler wrapper tests | `bash interface/sdk/tests/test_bh_clang.sh` | PASS (17 cases) |
| ABI verification | `python3 tools/abi/syscall_abi.py --check` | PASS |
| Native compiler verification | Clang/cross compiler unavailable; standalone NATIVE probe needs private native runtime/generated headers | BLOCKED |
| Clang host compile check | Clang not installed | BLOCKED / NOT_RUN |
| GCC host compile/link | Covered by HOST CTest and consumer tests | PASS |
| Changed-file linters | `python3 tools/agents/verify.py --changed-files ... --linters-only` | PASS |
| Diff hygiene | `git diff --check` | PASS |

## Limitations

- The host examples and tests do not prove native Bharat-OS runtime behavior;
  native compile/link/execution remains blocked by the missing native toolchain
  and in-tree native runtime setup.
- The static header audit is not a compile proof by itself; the clean-install
  compilation checks provide the compile evidence for the installed headers.
- Kernel private headers remain out of the installed SDK. Native implementation
  files continue to rely on their documented private in-tree dependencies.
