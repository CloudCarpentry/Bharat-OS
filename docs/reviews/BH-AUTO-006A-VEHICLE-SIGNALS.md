# BH-AUTO-006A — Vehicle Signal Catalogue and CAN Decoder

## Scope

Implemented a freestanding C11 signal catalogue and decoder in
`core/stacks/vehicle/`, with a caller-owned sample store and synthetic battery
dashboard demonstration. The implementation reuses `can_frame_t`; its layout
and the existing simulator are unchanged.

## Implemented

- Up to 256 validated definitions per immutable catalogue.
- Unique signal IDs; multiple signals may share bus and CAN ID.
- Standard and extended identifier validation and matching.
- Little-endian Intel and big-endian Motorola DBC sawtooth bit numbering.
- Signed/unsigned extraction for bit lengths 1 through 64.
- Rational fixed-point scaling, offset, inclusive range and checked overflow.
- Caller-owned samples with never-received, valid, stale, out-of-range,
  malformed and unsupported states.
- Caller-time monotonic freshness checks and independent stores per device.
- Synthetic voltage, current, temperature, SOC, SOH, speed and device status.

## Test instructions

With GCC:

```sh
gcc -std=c11 -ffreestanding -fno-builtin -Wall -Wextra -Werror \
  -Icore/stacks/vehicle/include -Icore/stacks/include -Iinterface/include \
  quality/tests/host/stacks/can/test_vehicle_signals.c \
  core/stacks/vehicle/signals/bh_vehicle_signals.c \
  -o build/vehicle-signals/test
build/vehicle-signals/test

gcc -std=c11 -ffreestanding -fno-builtin -Wall -Wextra -Werror \
  -Icore/stacks/vehicle/include -Icore/stacks/include -Iinterface/include \
  core/stacks/vehicle/examples/bh_vehicle_signal_demo.c \
  core/stacks/vehicle/signals/bh_vehicle_signals.c \
  -o build/vehicle-signals/demo
build/vehicle-signals/demo
```

The tests cover Intel and Motorola golden vectors, signed extraction,
cross-byte and 1-/64-bit boundaries, scale and offset, overflow and range,
definition validation, identifier type and bus matching, malformed/FD frames,
short payloads, freshness, catalogue limits, independent stores and randomized
malformed frames. A mismatched store/catalogue pairing is rejected before any
sample is changed.

## Footprint and performance evidence

Measured with GCC 13.3.0 on x86-64 using the implementation object file:

| Build | `.text` | `.rodata` | `.data` | `.bss` | Notes |
|---|---:|---:|---:|---:|---|
| `-O2 -ffreestanding -fno-builtin` | 2,083 B | 0 B | 0 B | 0 B | Optimized freestanding object |
| `-g -ffreestanding -fno-builtin` | 3,814 B | 0 B | 0 B | 0 B | Development object; debug metadata excluded |
| `-m32 -O2 -ffreestanding -fno-builtin` | 2,754 B | 0 B | 0 B | 0 B | Compiled i386 host object, not ARM32 |

Host x86-64 structure sizes: definition 64 B, sample 40 B, catalogue 16 B and
store descriptor 16 B. Table + samples + both descriptors use 1,696 B for 16
signals, 6,688 B for 64, and 26,656 B for 256. Each additional independent
device needs its own 40 B sample per signal and a 16 B store descriptor; the
immutable definitions can be shared. GCC `-fstack-usage` reported 80 B for
`bh_vehicle_signal_decode_frame` and 8 B for each other non-inlined library
function in this build.

The architecture document records a single host timing run for last-entry
lookup and full-match frame decoding at 16, 64 and 256 signals. Those values
are compiler- and host-dependent observations only. The deterministic work
bounds are at most 32,640 duplicate comparisons during initialization, 256
lookup comparisons, a bounded linear scan of 256 definitions per frame, and
at most 64 extracted bits per matching signal.

## Evidence distinctions

- **Host simulation:** Unit tests and the synthetic dashboard executable are
  run on the host, including ASan/UBSan runs; related CAN filter, ISO-TP and
  UDS host tests were also run directly with GCC. CMake/CTest integration was
  not run because CMake is unavailable.
- **Cross-compilation:** x86-64 and i386 host object compilation succeeded.
  ARM64 (`aarch64-linux-gnu-gcc`), ARM32 (`arm-linux-gnueabihf-gcc`), RISC-V
  64 (`riscv64-linux-gnu-gcc`) and RISC-V 32 (`riscv32-unknown-elf-gcc`) are
  BLOCKED because those compilers are unavailable. Clang is also unavailable.
- **Native runtime execution:** Not established by host execution or compilation.
- **QEMU:** The five-target matrix is BLOCKED because all five `qemu-system-*`
  executables are unavailable.
- **Physical CAN hardware:** Not tested.
- No manufacturer protocol compatibility, vehicle safety, functional-safety
  certification or physical actuation is claimed.

## Verification matrix

| Gate | Command | Status | Evidence |
|---|---|---|---|
| Focused vehicle tests and demo | Direct GCC freestanding compile/run commands above | PASS | Unit test and all demo assertions passed |
| ASan/UBSan | Same targets with `-fsanitize=address,undefined` | PASS | Unit test and demo completed without sanitizer reports |
| CAN / ISO-TP / UDS regressions | Direct GCC builds of `test_can_filter`, `test_can_route`, `test_isotp`, `test_uds` | PASS | Each executable reported its test passed |
| Repository verifier | `python3 tools/agents/verify.py --changed-files core/stacks/vehicle/CMakeLists.txt core/stacks/vehicle/include/bharat/vehicle/bh_vehicle_signals.h core/stacks/vehicle/signals/bh_vehicle_signals.c core/stacks/vehicle/examples/bh_vehicle_signal_demo.c quality/tests/host/CMakeLists.txt quality/tests/host/stacks/can/test_vehicle_signals.c docs/architecture/vehicle-signal-catalogue.md docs/architecture/AUTOMOTIVE_ARCHITECTURE.md docs/reviews/BH-AUTO-006A-VEHICLE-SIGNALS.md` | PASS | Applicable verifier gates passed; ABI correctly skipped |
| CMake dependency linter / CTest | `python3 tools/lint/check_cmake_dependencies.py` / CMake host-test preset | BLOCKED | CMake is unavailable in the environment |
| Five-target QEMU | `python3 tools/run_qemu_matrix.py --headless --smoke --all-arch` | BLOCKED | All five QEMU system emulators unavailable |
| Cross-compilation | GCC for ARM64, ARM32, RISC-V64, RISC-V32 | BLOCKED | Cross compilers unavailable; x86-64/i386 host objects did compile |
| Native target runtime / physical hardware | Not run; no target or physical CAN system available | BLOCKED | Host execution does not qualify native runtime or hardware |
| Secret scanning | No local `secret_scanning` tool is available | BLOCKED | Manual credential-pattern scan returned no matches |

## Deferred

- DBC file parsing and multiplexed signals (BH-AUTO-006B).
- CAN-FD signals.
- Calibration persistence, signal authorization and safety policy.
- Real-vehicle or physical CAN qualification.
