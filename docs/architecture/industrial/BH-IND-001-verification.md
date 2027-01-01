# BH-IND-001 industrial alarm verification

This change adds a caller-owned native C alarm and anomaly library. It is not
a substitute for physical equipment protection or industrial safety
certification.

## Public implementation

The reusable API is in
`core/stacks/include/bharat/stacks/modbus/industrial_alarm.h`. The fixed-memory
implementation is `core/stacks/modbus/industrial_alarm.c`. It provides:

- high/low thresholds, hysteresis and activation/recovery debounce;
- minimum active duration, bounded evaluation intervals and valid-quality
  requirements;
- NORMAL, PENDING, ACTIVE, ACKNOWLEDGED, RECOVERY_PENDING, CLEARED and
  DATA_INVALID lifecycle states;
- fixed rolling history, EWMA, rate-of-change, sustained deviation and stuck
  sensor detection;
- a 64-event ring journal with explicit overwrite/drop and sequence counters;
- no heap allocation in alarm evaluation.

The energy logger initializes one configurable voltage alarm and validates high,
low, recovery, acknowledgement, stuck sensor, invalid data and reconnection
behaviour. The meter simulator generates normal, high, low, drift, sudden,
oscillating, stuck, invalid and disconnected scenarios over the existing native
Modbus RTU IPC link.

## Native evidence

ARM64 is the completed native QEMU target. The final run used
`delivery/targets/qemu/arm64_energy_monitor_headless.yaml`; build, package,
runtime and final target classification were PASS. The guest serial log emitted:

```text
BH_IND_ALARM_ENGINE_READY
BH_IND_THRESHOLD_ALARM_PASS
BH_IND_HYSTERESIS_PASS
BH_IND_ANOMALY_DETECTION_PASS
BH_IND_INVALID_DATA_REJECTED
BH_IND_DEVICE_RECOVERY_PASS
BH_IND_EVENT_JOURNAL_PASS
BH_IND_DEMO_COMPLETE
```

The existing `ENERGY: MODBUS`, CRC, timeout, stale, recovery, bounded-log and
idle-sleep markers remained present. Full evidence is in
`build/evidence/arm64_energy_monitor_headless_evidence.json` and
`build/arm64-edge/manifests/boot.log`.

Host alarm benchmark results on the development Linux host, 100,000 evaluations
after 1,000 warm-up evaluations:

| Metric | Result |
|---|---:|
| Median evaluation | 341 ns |
| P95 evaluation | 360 ns |
| P99 evaluation | 361 ns |
| Alarm rule storage | 296 bytes |
| Alarm engine storage | 4,768 bytes |
| Event journal storage | 3,112 bytes |

ARM64 energy application ELF sizes from the successful native build:

| Artifact | Size |
|---|---:|
| Energy logger | 104,632 bytes |
| Meter simulator | 17,552 bytes |

The Modbus host suite passed CRC, transport, TCP, RTU and energy-monitor
checks. The PTY serial test failed twice at the existing
`test_modbus_serial.c:157` valid/chunked meter assertion; it is reported as a
separate reproducible serial blocker, not as alarm-engine evidence.

RISC-V32 and ARM32 targets were added, but native execution remains blocked:

| Gate | Status | Exact blocker |
|---|---|---|
| RISC-V32 build | PASS to run stage | |
| RISC-V32 QEMU | BLOCKED | `qemu-system-riscv32` is not installed |
| ARM32 build | BLOCKED | Link stage passed to build but target-level qualification not run |
| ARM32 QEMU | BLOCKED | Installed QEMU 8.2.2 reports `unsupported machine type` for `mps3-an536` |

The ARM32 and RISC-V32 alarm library objects were also cross-compiled with
strict warnings. Native runtime qualification is not claimed for those targets.

## Reproduction

```sh
cmake --preset host-test
cmake --build --preset host-test --target test_industrial_alarm bench_industrial_alarm
ctest --preset host-test -R 'host_test_(industrial_alarm|modbus)$' --output-on-failure
build/host-test/bharat_tests/host/bench_industrial_alarm

OBJCOPY=aarch64-linux-gnu-objcopy python3 tools/build.py all \
  --target-yaml delivery/targets/qemu/arm64_energy_monitor_headless.yaml --smoke
python3 tools/build.py all \
  --target-yaml delivery/targets/qemu/riscv32_energy_monitor_headless.yaml --smoke
python3 tools/build.py all \
  --target-yaml delivery/targets/qemu/arm32_energy_monitor_headless.yaml --smoke
```

Host, QEMU and real-hardware measurements are reported separately. QEMU timing
is not physical equipment or real-time certification evidence.
