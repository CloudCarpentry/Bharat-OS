# Bharat SDK v0.1 examples

Build all examples with the standalone SDK project:

```sh
cmake -S interface/sdk -B build/sdk -DBHARAT_SDK_BACKEND=HOST
cmake --build build/sdk
```

## Runnable on HOST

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

## Compile-only checks

The installed-header test compiles every installed public header as its own C
translation unit using only the installed SDK include directory and standard
compiler headers. It also compiles repeated, forward-order and reverse-order
includes and the ABI size checks in `tests/installed_abi_sizes.c`. That test is
compile-only and does not claim runtime support.
