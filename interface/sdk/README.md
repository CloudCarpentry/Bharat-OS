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
cmake -S interface/sdk -B build/sdk -DBHARAT_SDK_BUILD_TESTS=ON
cmake --build build/sdk
ctest --test-dir build/sdk --output-on-failure
cmake --install build/sdk --prefix "$PWD/bharat-sdk"
```

### Compiler Wrapper Toolchain Isolation

The `bh-clang` compiler wrapper provides strict separation between HOST and NATIVE builds to prevent accidental mixing of binaries.
By default, it uses the `HOST` backend.

For `NATIVE` backend compilation, you must provide the `--bh-backend=NATIVE` and specify an architecture using `--bh-arch=<arch>` (e.g., `x86_64`, `arm64`, `riscv64`, `arm32`, `riscv32`).
NATIVE libraries will not be built silently. You must pre-build the native SDK before linking.

Example native compile:
```sh
export BHARAT_SDK_BACKEND=NATIVE
export BHARAT_SDK_ARCH=x86_64
interface/sdk/bin/bh-clang interface/sdk/examples/hello/main.c -o hello.bh
```

SDK v0.1 provides working hosted implementations of console output, logging,
monotonic time, sleep, exit, system information and threads. Process, IPC,
device, sensor, accelerator, and capability APIs are the initial narrow source
surface but return `BH_ERR_UNSUPPORTED` on the hosted backend. Examples report
that limitation rather than simulating native Bharat-OS behavior.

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

On Bharat-OS, console output, time, sleep and exit of the SDK are not
implemented yet. Programs in this tree use the C library for them
(`core/lib/bharatlibc`) and link `bharat_sdk_threads` for the threads.

### Boundary and authority rules

The SDK owns no kernel object and maintains no mutable global registry. Handles
and capabilities are fixed-width opaque values. Resource acquisition carries
explicit authority, and unavailable operations fail closed. Future native
bindings must consume generated syscall numbers and stable UAPI or service
contracts; they must not include `core/kernel` headers or reproduce syscall
tables.
