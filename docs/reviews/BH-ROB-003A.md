# BH-ROB-003A Review — Virtual Encoder Feedback and Closed-Loop Control

## Scope

Extended the existing virtual robotics demonstration with an opt-in closed-loop
simulation using the existing sensor manager, actuator manager, virtual sensor
bank and robot platform.

## Encoder acceptance reconciliation (#1356)

Issue #1356 left virtual encoder telemetry and the original acceptance open.
This increment adds a bounded, allocation-free virtual encoder provider with:

- signed velocity, wrapped position, direction and monotonic timestamps;
- deterministic forward and reverse position wrapping;
- read-only `BH_SENSOR_SPEED` sample encoding (velocity, position, direction);
- rejection of missing flags, malformed value counts, non-finite values,
  future-dated timestamps, stale timestamps and out-of-range values.

No permanent UAPI or ABI was changed.

## Closed-loop control

- Caller-controlled virtual time with monotonic step and maximum-step checks.
- First-order simulated motor plant.
- Bounded PI speed controller with output saturation and conditional integral
  anti-windup.
- Calculated actuator command checked for write status before reporting outputs
  as enabled; fixed demonstration commands remain only in the legacy default
  path.
- Fault injection for encoder disconnect, frozen feedback, sensor drift,
  actuator rejection, simulated motor stall and timing failures.
- Latched simulated safe state and explicit recovery that requires clear
  injections and validated feedback.
- Deterministic scenario report with requested speed, measured speed,
  controller output, tracking error and fault state.

## Verification

- `host_test_robotics_control` (new): PASS.
- Existing `host_test_robotics_demo`, `host_test_robot_platform`,
  `host_test_sensor_acquisition`, `host_test_sensor_trace_replay`: PASS.
- New test with ASan and UBSan (`-fsanitize=address,undefined
  -fno-sanitize-recover=undefined`): PASS.
- Observed tracking: requested 1.000 m/s, measured 0.995 m/s, output 0.497,
  error 0.005 m/s after 4 s at 100 Hz.
- Memory footprint: demo 4512 bytes, encoder 40 bytes, report 80 bytes.

## Boundaries and blocked evidence

- Simulation only; no physical motor, aircraft or robot deployment.
- No kernel scheduler, timer architecture, GUI or permanent UAPI changes.
- No safety certification or hard real-time claims.
- QEMU execution: BLOCKED (no QEMU or cross-toolchain available in the
  environment).
