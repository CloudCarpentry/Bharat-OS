# BH-SENSOR-002A Review — Native C Sensor Trace Replay and Fault Injection Provider

## Scope

Implemented portable C trace replay provider, compact trace format, Python
conversion, virtual sensor integration, speed sensor support, compact fixtures,
host C tests, and Python tests.

## Verification

- `python3 -m pytest -q quality/tests/simulation/test_sensor_trace_replay.py` — PASS (13 tests).
- `python3 -m pytest -q quality/tests/simulation/test_virtual_sensors.py` — PASS (53 tests).
- GCC host C test with sanitizers — PASS.
- `python3 tools/agents/verify.py --changed-files ...` — PASS.
- `python3 tools/abi/syscall_abi.py --check` — PASS.

## QEMU

GCC, CMake, Ninja, Clang, and QEMU are unavailable in this restricted
environment. Host-validated C integration is retained. Reproduction commands:

```bash
gcc -Wall -Wextra -I. -Iinterface/include quality/tests/host/drivers/test_sensor_trace_replay.c \
  core/drivers/sensor/replay/sensor_trace_replay.c \
  core/drivers/sensor/virtual/virtual_sensors.c -o /tmp/test_sensor_trace_replay
/tmp/test_sensor_trace_replay
```
