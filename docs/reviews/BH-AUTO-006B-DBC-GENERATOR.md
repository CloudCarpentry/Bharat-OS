# BH-AUTO-006B — DBC Generator Evidence

## Scope and architecture

Implemented a bounded, offline Python DBC importer and static C catalogue
generator. It reuses `bh_vehicle_signal_definition_t` and the existing
`can_frame_t` decoder. The generator, synthetic fixtures, demo and tests live
outside the kernel; no CAN frame ABI, physical driver, global build workflow,
or runtime decoder was changed.

The generated table is immutable. The Python parser is build-time-only and is
not linked into firmware. The generator uses only the Python standard library,
exact decimal rational arithmetic, and bounded file/message/signal/numeric
limits. It neither interprets DBC text as code nor invokes a shell.

## Implemented subset

- Classical CAN `BO_` messages and `SG_` signals, standard 11-bit and DBC
  bit-31-marked extended 29-bit identifiers.
- Intel and Motorola DBC sawtooth layouts, signed and unsigned values,
  rational scaling, integer offsets, exact physical bounds, units and
  transmitter/receiver metadata.
- Mapping of controller IDs, signal IDs, unit IDs, per-signal freshness and
  configuration revision.
- Deterministic C11 definitions and optional JSON metadata with input and
  configuration SHA-256 fingerprints.
- Synthetic battery/vehicle and robotics DBC fixtures. The end-to-end demo
  compiles generated tables with the existing decoder and checks battery,
  vehicle, Intel, Motorola and extended-identifier payloads.

Multiplexing, CAN-FD, floating-point signal types, multi-transmitter
declarations, `VFrameFormat` overrides, and runtime values the current
definition cannot represent are rejected. Non-decoding metadata can be
diagnosed in normal mode or rejected with `--strict`. This is not a complete
DBC parser or a claim of vehicle/manufacturer compatibility.

## Host footprint and performance evidence

Measured on the available x86-64 host with GCC and the ten-signal synthetic
battery catalogue:

| Component/build | `.text` | `.rodata` | `.data` | `.bss` |
|---|---:|---:|---:|---:|
| Existing decoder, `-O2 -ffreestanding -fno-builtin` | 2,083 B | 0 B | 0 B | 0 B |
| Existing decoder, `-Os -ffreestanding -fno-builtin` | 1,647 B | 0 B | 0 B | 0 B |
| Generated catalogue, `-Os -ffreestanding -fno-builtin` | 0 B | 672 B | 0 B | 0 B |

The generated C, header and metadata JSON are 6,249 B, 1,326 B and 11,107 B.
The catalogue object has no undefined symbols, executable text, mutable
initialized data or BSS; its 672-byte read-only section contains the immutable
ten-definition table and associated count/alignment. There is no DBC parser in
the runtime object.

On this host, ten strict battery-catalogue CLI generations averaged 60.835 ms
(median 53.448 ms; observed range 52.161–124.261 ms), including interpreter
startup and file output. This is a host observation, not a target timing or
real-time guarantee.

Host ABI sizes are 64 B per immutable signal definition, 40 B per mutable
sample, and 16 B each for catalogue and store descriptors. For one catalogue
and sample store, the caller-owned memory totals are:

| Signals | Definitions | Samples | Descriptors | Total |
|---:|---:|---:|---:|---:|
| 16 | 1,024 B | 640 B | 32 B | 1,696 B |
| 64 | 4,096 B | 2,560 B | 32 B | 6,688 B |
| 256 | 16,384 B | 10,240 B | 32 B | 26,656 B |

Definitions may be shared read-only across instances; each independent device
owns its sample array and store descriptor. Catalogue lookup is bounded
`O(N)`, and frame decoding scans at most 256 definitions. A matching signal
extracts at most 64 bits; in the maximum same-frame case, extraction work is
bounded by 256 × 64 bit steps. No cycle-level benchmark or hard real-time claim
is made.

## Verification matrix

| Gate | Exact command / scope | Status | Evidence |
|---|---|---|---|
| Generator tests | `python3 -m unittest discover -s tools/vehicle/tests -v` | PASS | 24 tests passed, including generated-C compile and execution |
| Python syntax | `python3 -m py_compile tools/vehicle/dbc_codegen.py tools/vehicle/tests/test_dbc_codegen.py` | PASS | Both modules compile |
| Strict battery fixture | `python3 tools/vehicle/dbc_codegen.py --input examples/vehicle/battery.dbc --output-dir build/vehicle/battery --mapping examples/vehicle/battery.mapping.json --metadata --strict` | PASS | C, header and JSON generated |
| Strict robotics fixture | `python3 tools/vehicle/dbc_codegen.py --input examples/vehicle/robot_controller.dbc --output-dir build/vehicle/robot --mapping examples/vehicle/robot_controller.mapping.json --metadata --strict` | PASS | Independent C, header and JSON generated |
| End-to-end ASan/UBSan demo | `gcc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-omit-frame-pointer -Icore/stacks/vehicle/include -Icore/stacks/include -Iinterface/include -Ibuild/vehicle/battery examples/vehicle/dbc_generated_demo.c build/vehicle/battery/vehicle_signal_catalogue.c core/stacks/vehicle/signals/bh_vehicle_signals.c -o build/vehicle/battery/demo-sanitize && build/vehicle/battery/demo-sanitize` | PASS | All payload assertions completed without sanitizer reports |
| Existing vehicle regression | `gcc -std=c11 -ffreestanding -fno-builtin -Wall -Wextra -Werror -Icore/stacks/vehicle/include -Icore/stacks/include -Iinterface/include quality/tests/host/stacks/can/test_vehicle_signals.c core/stacks/vehicle/signals/bh_vehicle_signals.c -o build/vehicle-signals/test && build/vehicle-signals/test`; same flags with `core/stacks/vehicle/examples/bh_vehicle_signal_demo.c` to build/run `build/vehicle-signals/demo` | PASS | Test passed; stale, malformed and range assertions passed |
| Generated catalogue compile | Freestanding generated-C object compilation in the Python suite and `gcc -m32 -std=c11 -ffreestanding -fno-builtin -Wall -Wextra -Werror -Icore/stacks/vehicle/include -Icore/stacks/include -Iinterface/include -Ibuild/vehicle/battery -c build/vehicle/battery/vehicle_signal_catalogue.c -o build/vehicle/battery/catalogue-i386.o` | PASS | x86-64 and i386 catalogue objects compiled; i386 is supplemental, not ARM32 evidence |
| Repository verifier | `python3 tools/agents/verify.py --changed-files tools/vehicle/dbc_codegen.py tools/vehicle/tests/test_dbc_codegen.py examples/vehicle/battery.dbc examples/vehicle/battery.mapping.json examples/vehicle/robot_controller.dbc examples/vehicle/robot_controller.mapping.json examples/vehicle/dbc_generated_demo.c docs/architecture/dbc-signal-catalogue-generator.md docs/architecture/vehicle-dbc-codegen.svg docs/architecture/vehicle-signal-catalogue.md docs/reviews/BH-AUTO-006B-DBC-GENERATOR.md` | PASS | Applicable agent, layer, display, asset and scheduler checks passed; ABI correctly skipped |
| Coordinated code review / CodeQL | `parallel_validation` or standalone `code_review` and `codeql_checker` | BLOCKED | These validation tools are not available in this session |
| Layer references | `python3 tools/lint/check_layer_references.py --strict --baseline tools/lint/baselines/layer_references.allowlist` | PASS | Zero violations; 79 pre-existing allowlisted items |
| CMake dependency lint | `python3 tools/lint/check_cmake_dependencies.py` | BLOCKED | CMake executable is unavailable |
| Nirmaan doctor | `python3 tools/nirmaan/cli.py doctor` | BLOCKED | PyYAML is unavailable to read the tool manifest |
| Five-target QEMU | `python3 tools/run_qemu_matrix.py --headless --smoke --all-arch` | BLOCKED | All five QEMU executables are unavailable: x86-64, AArch64, ARM, RISC-V64 and RISC-V32 |
| Freestanding cross compilation | `command -v gcc clang aarch64-linux-gnu-gcc aarch64-none-elf-gcc arm-none-eabi-gcc arm-linux-gnueabihf-gcc riscv64-linux-gnu-gcc riscv64-unknown-elf-gcc riscv32-unknown-elf-gcc` | BLOCKED | x86-64 GCC passed; ARM64, ARM32, RISC-V64 and RISC-V32 cross-compilers are unavailable |
| Optional `cantools` comparison | Local optional comparison | BLOCKED | `cantools` is not installed; not a required dependency |
| Secret scan | `gitleaks dir --no-git tools/vehicle examples/vehicle docs/architecture/dbc-signal-catalogue-generator.md docs/architecture/vehicle-dbc-codegen.svg docs/architecture/vehicle-signal-catalogue.md docs/reviews/BH-AUTO-006B-DBC-GENERATOR.md` | BLOCKED | `gitleaks` and a local `secret_scanning` tool are unavailable; a manual common-credential-pattern search found no credential values |

Host executable results are not native-target runtime qualification. QEMU,
physical CAN hardware, and real vehicle integration were not tested.

## Security and isolation

Input is treated as bounded data; unsupported protocol constructs and unsafe
or unrepresentable values fail with diagnostics rather than being rounded or
silently mis-decoded. Generated tables contain data only. Signal authorization,
vehicle control, UDS services, physical CAN access, and safety policy are out
of scope. No kernel trust boundary or capability policy was changed.

## Documentation and diff hygiene

Usage and supported syntax are documented in
`docs/architecture/dbc-signal-catalogue-generator.md`, linked from the
existing vehicle signal guide. The SVG shows the offline conversion path and
four downstream read-only automotive/robotics consumers.

No generated build output, third-party source, kernel file, CAN ABI, product
configuration, board file, or global CI workflow is part of the change.
