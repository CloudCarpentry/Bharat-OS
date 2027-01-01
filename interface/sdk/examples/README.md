# Bharat SDK v0.1 examples

Build all examples with the standalone SDK project.

## HOST examples (runnable on the developer machine)

```sh
cmake -S interface/sdk -B build/sdk -DBHARAT_SDK_BACKEND=HOST
cmake --build build/sdk
```

## NATIVE examples (Bharat-OS target ELF, x86_64 GCC example)

```sh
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
```

The NATIVE build uses the authoritative Bharat-OS runtime and syscall sources,
the generated syscall ABI numbers (`tools/abi/syscall_abi.py --generate`), and
freestanding link flags (`-nostdlib`, entry `_start`). HOST and NATIVE
libraries and compile definitions cannot be mixed; see
[`../../docs/dev/sdk_guide.md`](../../docs/dev/sdk_guide.md).

The examples are built as genuine freestanding ELF executables for the selected
architecture. They are not run on the build host.

### HOST behavior

| Example | Interface | Behavior on HOST |
|---|---|---|
| `hello` | Core runtime and error handling (`bharat/os.h`) | Prints through `bh_console_write` and reads `bh_system_info`. |
| `timer` | Core runtime time and sleep | Uses monotonic time and `bh_sleep`. |
| `threads` | Threads, mutex and condition | Runs real host threads through the SDK thread layer. |
| `hmem_buffer` | Memory/HMEM (`bharat/hmem.h`) | Creates, maps, fills, syncs and destroys host memory. |
| `sensor_reader` | Sensor access (`bharat/sensor.h`) | Links and runs; reports `BH_ERR_UNSUPPORTED` because v0.1 HOST has no sensor backend. |
| `actuator_control` | Actuator access (`bharat/actuator.h`) | Links and runs; reports `BH_ERR_UNSUPPORTED` because v0.1 HOST has no actuator backend. |
| `ipc_pingpong` | IPC (`bharat/ipc.h`) | Links and runs; reports `BH_ERR_UNSUPPORTED` because v0.1 HOST has no IPC backend. |
| `capability_query` | Capability (`bharat/capability.h`) | Links and runs; reports `BH_ERR_UNSUPPORTED` because v0.1 HOST has no capability backend. |
| `device_enum` | Device enumeration | Links and runs; reports `BH_ERR_UNSUPPORTED`. |
| `accelerator_relu` | Accelerator discovery | Links and runs; reports `BH_ERR_UNSUPPORTED`. |
| `gui_hello` | GUI integration placeholder | Prints that GUI service integration is unavailable. |

These examples do not emulate a native Bharat-OS runtime. An example that prints
"unavailable on hosted v0.1 backend" is a link/run check for the SDK API; it is
not native execution.

### NATIVE acceptance evidence (x86_64 GCC, 2026-12-31)

Status vocabulary: **PASS** means the stated command ran successfully in the
recorded environment; **BLOCKED** means the required guest tooling is absent.
Compile is compiler-only, link is ELF production, package is clean install plus
manifest validation, and guest execution is running the ELF on Bharat-OS in
QEMU. Compile/link/package do not prove guest execution.

| Example | Compile | Link | Package | Guest execution |
|---|---|---|---|---|
| `hello` | PASS (GCC freestanding) | PASS (CMake `Bharat::sdk`, external consumer, `bh-clang`) | PASS (installed sysroot + manifest) | BLOCKED (QEMU not installed; ELF not run) |
| `timer` | PASS | PASS (CMake + `bh-clang`) | PASS | BLOCKED (QEMU not installed; ELF not run) |
| `threads` (create/join, mutex, condition) | PASS | PASS (CMake + `bh-clang`, links native runtime/syscall closure) | PASS | BLOCKED (QEMU not installed; ELF not run) |
| `ipc_pingpong` | PASS | PASS (CMake + `bh-clang`; SDK IPC entry point currently returns `BH_ERR_UNSUPPORTED`) | PASS | BLOCKED (QEMU not installed; guest run not claimed) |
| `hmem_buffer` (`-lbharat_compute` in wrapper) | PASS | PASS (CMake + `bh-clang`; links HMEM wrapper) | PASS | BLOCKED (QEMU not installed; MMU HMEM syscall execution not run) |

The other examples (`device_enum`, `gui_hello`, `sensor_reader`,
`actuator_control`, `capability_query`, `accelerator_relu`) also compile and
link in the NATIVE build because all SDK libraries take part in the closure.
Their guest behavior is not proven.

## Compile-only checks

The installed-header test compiles every installed public header as its own C
translation unit using only the installed SDK include directory and standard
compiler headers. It also compiles repeated, forward-order and reverse-order
includes and the ABI size checks in `tests/installed_abi_sizes.c`. That test is
compile-only and does not claim runtime support.
