# Native Sensor Trace Replay and Fault Injection Provider (BH-SENSOR-002A)

## Scope

This component connects the Python multi-sensor simulator to portable native
Bharat-OS C sensor components. It adds a compact trace format and a bounded,
allocation-free replay provider. It does not change the sensor syscall ABI.

## Compact trace format

- Header: 24 bytes (`BHSENS01`, version, record count, record size, flags).
- Record: 40 bytes (type, value count, flags, sensor id, timestamp, sequence,
  trace flags, four float values).
- Fixed-width fields are decoded byte-by-byte. No C struct padding is serialized.

## C API

- `core/drivers/sensor/replay/sensor_trace_replay.h`
- Validation: `bh_sensor_trace_validate()`
- Replay: `bh_sensor_trace_replay_init()`, `bh_sensor_trace_replay_next()`,
  `bh_sensor_trace_replay_poll()`, `bh_sensor_trace_replay_read_type()`
- Virtual clock: function pointer or caller-owned `uint64_t`
- Virtual sensor integration: `bh_virtual_sensors_init_with_trace()`

## Speed sensor support

Speed (type 6) is now accepted by the virtual sensor driver and sensor manager,
matching the UAPI.

## Python conversion

```bash
python3 -m tools.simulation.sensors.cli convert trace.json -o trace.bin --max-records 64
```

## Tests

- `quality/tests/simulation/test_sensor_trace_replay.py`
- `quality/tests/host/drivers/test_sensor_trace_replay.c`

## QEMU

QEMU and CMake are not available in this restricted environment. Reproduction
commands are documented in the review. Host C tests pass with GCC.
EOF
echo done