# BH-SENSOR-002B Review — Deterministic Multi-Rate Sensor Streaming, Buffering and Acquisition

## Outcome

This change adds a portable, clock-driven acquisition layer to the existing
sensor manager. It preserves the synthetic demonstration path and integrates
the BH-SENSOR-002A compact trace replay provider. It is host-verified
simulation only. No hardware timing or native runtime claim is made.

## Implemented

- Added caller-supplied monotonic clock support to `bh_sensormgr_t`.
- Added per-stream absolute deadlines, periods, and bounded missed-period
  accounting.
- Added one-slot buffered observations for each stream.
- Grouped acquisition by sensor type for multiple subscribers.
- Added stale, invalid, duplicate, overflow, early-read, regression, and
  restart diagnostics.
- Preserved handle generation invalidation and slot reset on reuse.
- Added host tests for 1 Hz, 10 Hz, 100 Hz, 200 Hz, and 1,000 Hz streams.
- Added ASan/UBSan verification.

## Verification Evidence

| Gate | Command | Status |
|---|---|---|
| Host acquisition test | `ctest --test-dir build/host-test-gcc -R host_test_sensor_acquisition` | PASS |
| Host robotics demo | `ctest --test-dir build/host-test-gcc -R host_test_robotics_demo` | PASS |
| Host trace replay | `ctest --test-dir build/host-test-gcc -R test_sensor_trace_replay` | PASS |
| Sanitizers | GCC ASan/UBSan build of `host_test_sensor_acquisition` | PASS |
| Syscall ABI | `python3 tools/abi/syscall_abi.py --check` | PASS |
| Changed-file verifier | `python3 tools/agents/verify.py --changed-files ...` | PASS |
| QEMU matrix | `python3 tools/run_qemu_matrix.py --headless --smoke --all-arch` | BLOCKED |

## Scope and Diff Hygiene

Changes are limited to sensor manager service code, host tests, CMake
registration, documentation, and a layer-reference baseline line update.
No kernel, scheduler, timer, ABI, GUI, or conveyor sensor hub files are
modified.
