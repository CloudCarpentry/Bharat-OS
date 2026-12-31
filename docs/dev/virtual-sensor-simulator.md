# Virtual Multi-Sensor Simulator (BH-ROB-001B)

Status: Implemented (simulated only; no physical sensors, native drivers, or hardware)

## Scope

This document describes the Python virtual multi-sensor simulator located at
`tools/simulation/sensors/`. The simulator provides deterministic,
host-side, synthetic sensor observations for software testing. It does not
modify the kernel, scheduler, memory management, sensor UAPI, native sensor
drivers, or sensor manager.

All outputs are explicitly simulated.

## Files

- `tools/simulation/sensors/sensor_simulator.py` — core engine, clock, faults.
- `tools/simulation/sensors/scenarios.py` — scenario loading, validation, runner.
- `tools/simulation/sensors/cli.py` — local CLI.
- `tools/simulation/sensors/scenarios/*.json` — 12 deterministic scenarios.
- `tools/simulation/sensors/fixtures/*.json` — generated trace fixtures.
- `quality/tests/simulation/test_virtual_sensors.py` — automated tests.

## Basic usage

List scenarios:

```bash
python3 -m tools.simulation.sensors.cli list
```

Run one scenario:

```bash
python3 -m tools.simulation.sensors.cli run tools/simulation/sensors/scenarios/01_normal_stationary.json
```

Save trace:

```bash
python3 -m tools.simulation.sensors.cli run tools/simulation/sensors/scenarios/01_normal_stationary.json -o /tmp/trace.json
```

Replay and validate:

```bash
python3 -m tools.simulation.sensors.cli replay /tmp/trace.json
```

Demo:

```bash
python3 -m tools.simulation.sensors.cli demo
```

## Native UAPI mapping

Native sensor type ids match `interface/include/bharat/uapi/device/sensor.h`:
IMU=1, GPS=2, TEMPERATURE=3, BATTERY=4, DISTANCE=5, SPEED=6.
Maximum four values per native sample (`BH_SENSOR_MAX_VALUES`).
Six-axis or nine-axis IMU data does not fit one native sample; additional
axes are kept as experimental host-only records until an approved native
contract exists.

## Additional sensors

Barometer and magnetometer are experimental host-only records and are not
part of the native UAPI.

## Fault injection

Supported fault categories: missing samples, dropout, stale timestamps,
duplicate samples, out-of-order timestamps, frozen/constant values, invalid
values, out-of-range measurements, spikes, gradual drift, calibration offset,
restart/recovery, and conflicting observations.

## Integration readiness

Generated traces can be consumed by:
- Existing virtual sensor drivers via byte/sample adapters.
- Sensor manager tests as synthetic input.
- Robotics demonstrations as reference data.
- QEMU/Renode device simulation as expected traces.
- Future sensor-fusion tests as deterministic fixtures.

Native transport adapters are not implemented in this PR.
