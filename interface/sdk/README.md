# Bharat-OS SDK Structure

This repository contains the SDK surface for Bharat-OS, establishing the contract for platformization across Native, Linux, and Android personalities.

## Layout

* `core/`: Core SDK components for all app developers (manifest schema, generic IPC clients).
* `native/`: The true OS definition SDK (UI/window APIs, service registration, full capability-aware APIs).
* `compat/`: SDKs for bridging legacy code.
  * `linux/`: Syscall mapping docs, compatibility headers, unsupported API matrices.
  * `android/`: Stubbed Android HAL headers, ART bridging config.
* `runtime-host/`: SDK for runtime maintainers (embedding contract for Java, Python, Node, etc.).
* `bindings/`: Language specific SDK wrappers for interacting with the `native` SDK or `runtime-host`.
* `tools/`: Build and packaging tools (`bharat-pkg`, `bharat-run`, build targets).

## Bharat SDK v0.1 quick start

The root of this directory is also a standalone CMake project. Its public
headers under `include/bharat/` do not include kernel-private headers.

```sh
interface/sdk/bin/bh-clang interface/sdk/examples/hello/main.c -o hello.bh
./hello.bh
```

For installed CMake consumption, configure and install the SDK, then use
`find_package(BharatSDK CONFIG REQUIRED)` and link `Bharat::sdk`:

```sh
cmake -S interface/sdk -B build/sdk -DBHARAT_SDK_BACKEND=HOST -DBHARAT_SDK_BUILD_TESTS=ON
cmake --build build/sdk
ctest --test-dir build/sdk --output-on-failure
cmake --install build/sdk --prefix "$PWD/bharat-sdk"
```

The installation is self-contained: it exports `include/bharat/**`,
`bharat/memory/hmem.h`, `bharat/uapi/device/sensor.h` and
`bharat/uapi/device/actuator.h`. It does not copy the kernel or the full
`interface/include` tree. Installed targets point only at the installed
`include` directory.

The package records `BharatSDK_BACKEND` (`HOST` or `NATIVE`),
`BharatSDK_ARCH`, `BharatSDK_PROFILE`, `BharatSDK_MEMORY_MODEL` and
`BharatSDK_PERSONALITY`, and rejects a request for a different backend,
architecture, profile or memory model. Public headers also reject both
backend macros in one translation unit, so HOST and NATIVE libraries cannot be
mixed by accident. The install directory can be relocated after installation.

For a NATIVE build, select a matching toolchain, architecture, profile and
memory model explicitly:

```sh
cmake -S interface/sdk -B build/sdk-native-x86_64 -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=../../delivery/cmake/toolchains/x86_64-gcc.cmake \
  -DBHARAT_SDK_BACKEND=NATIVE -DBHARAT_SDK_ARCH=x86_64 \
  -DBHARAT_SDK_PROFILE=DESKTOP -DBHARAT_SDK_MEMORY_MODEL=MMU_FULL \
  -DBHARAT_SDK_BUILD_TESTS=ON -DBHARAT_SDK_BUILD_EXAMPLES=ON
cmake --build build/sdk-native-x86_64
ctest --test-dir build/sdk-native-x86_64 --output-on-failure

# Installed sysroot and manifest for external applications.
python3 tools/sdk/build_sysroot.py \
  --preset x86_64-qemu-desktop-debug --build-type Debug \
  --backend NATIVE --sdk-project \
  --toolchain-file delivery/cmake/toolchains/x86_64-gcc.cmake \
  --out-dir build/sysroot-native-x86_64-gcc
```

The NATIVE build compiles the authoritative `core/lib/runtime` and
`core/lib/syscall` sources plus the architecture syscall assembly, generates
syscall numbers with `tools/abi/syscall_abi.py --generate`, and uses private
in-tree include paths that are never installed. External applications use
`find_package(BharatSDK CONFIG REQUIRED)` with the matching toolchain, or
`bh-clang` with a manifest-backed installed/build directory.

The installed-header CTest compiles every installed header with only the
installed include directory and standard compiler headers. It also tests
repeated and reordered includes, ABI sizes, and a separate consumer project
with relocation and backend-mismatch checks. See
[`examples/README.md`](examples/README.md) for runnable HOST examples versus
compile-only checks.

### Compiler Wrapper Toolchain Isolation

The `bh-clang` compiler wrapper separates `HOST` and `NATIVE` builds.
By default, it uses the `HOST` backend and `cc`. The hosted quick start still
builds `interface/sdk/build-host` when `libbharat_core.a` is missing.

For `NATIVE`, select the architecture and an explicit compatible compiler or
an authoritative CMake toolchain file:

```sh
export BHARAT_SDK_BACKEND=NATIVE
export BHARAT_SDK_ARCH=x86_64
export BHARAT_SDK_CC=/path/to/compatible/compiler
# Alternative:
# export BHARAT_SDK_TOOLCHAIN="$PWD/delivery/cmake/toolchains/x86_64-elf-clang.cmake"
interface/sdk/bin/bh-clang interface/sdk/examples/hello/main.c -o hello.bh
```

The wrapper probes compiler target information and rejects a compiler target
that does not match `BHARAT_SDK_ARCH`. It has no default host compiler for
`NATIVE`. If `NATIVE` libraries are missing, the wrapper fails; it never
rebuilds them with the `HOST` backend. Native links require a manifest with
matching backend and architecture, required libraries and current file
hashes. The wrapper adds freestanding compile/link flags, the target
architecture flags, the x86_64 image base suitable for GNU ld or LLD, and the
native startup entry; it never adds `-pthread` for NATIVE. Set
`BHARAT_SDK_BUILD_DIR` to the installed sysroot (or build directory).
Compile-only flags (`-c`, `-E`, `-S`, `-M`, `-MM`, `-fsyntax-only`) do not link
or require SDK libraries.

### Offline SDK checks

```sh
python3 tools/sdk/build_sysroot.py \
  --arch x86_64 --profile desktop --build-type Release \
  --out-dir build/sysroot --dry-run
python3 tools/sdk/check_sdk.py check-artifacts \
  --sdk-dir build/sdk --expected-backend NATIVE --expected-arch x86_64 --json
python3 tools/sdk/check_sdk.py audit-headers --repo-root . --json
```

See [`docs/dev/sdk_guide.md`](../../docs/dev/sdk_guide.md) for Linux, WSL and
Windows instructions, manifest fields and the static audit limits.

SDK v0.1 provides working hosted implementations of console output, logging,
monotonic time, sleep, exit, system information, threads and HMEM memory.
Process, IPC, device, sensor, actuator, accelerator and capability APIs are
the initial narrow source surface and return `BH_ERR_UNSUPPORTED` on the hosted
backend. Examples report that limitation rather than simulating native
Bharat-OS behavior.

### Threads

`bharat/thread.h` starts and joins threads, and has a mutex and a condition for
them. Variables marked `_Thread_local` work. It is the same interface on
Bharat-OS and on the hosted backend, where the threads are those of the
computer. [`examples/threads/main.c`](examples/threads/main.c) shows all of it.

- Every thread has to be joined once. A program can have 32 besides the first.
- A mutex must be unlocked by the thread that locked it, and cannot be locked
  twice. It does not check this.
- The thread that holds a mutex does not get the priority of one that waits.
- C11 `threads.h` and pthreads are not there, but can be built on top.

On Bharat-OS, the NATIVE backend implements console output, system
information, monotonic time, sleep and exit through generated syscall numbers
and the authoritative runtime/UAPI headers. Programs in this tree can also use
`core/lib/bharatlibc` and `bharat_sdk_threads`. Native IPC, device, sensor,
actuator and capability SDK entry points remain unsupported stubs in v0.1;
HMEM native wrappers consume the existing HMEM syscalls and are supported on
MMU targets. NATIVE guest execution requires QEMU and a matching OS image and
is not claimed by compile/link/package tests.

### Boundary and authority rules

The SDK owns no kernel object and maintains no mutable global registry. Handles
and capabilities are fixed-width opaque values. Resource acquisition carries
explicit authority, and unavailable operations fail closed. Future native
bindings must consume generated syscall numbers and stable UAPI or service
contracts; they must not include `core/kernel` headers or reproduce syscall
tables.
