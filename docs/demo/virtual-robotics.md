---
title: Bharat Virtual Robotics Demo
status: Draft
owner: Team
last_updated: '2024-01-01'
tags:
- doc
see_also:
- none
---
# Bharat Virtual Robotics Demo

The virtual robotics path supplies five generic sensor types (IMU, GPS,
temperature, battery, and distance/LiDAR) and four normalized motor actuators.
It is deliberately a hardware capability pack rather than a separate Bharat-OS
kernel or a drone-specific API.

## Layering

```text
robotics demo stack
        |
sensormgr / actuator_mgr
        |
generic sensor / actuator UAPI
        |
virtual sensor / motor drivers
        |
QEMU robot platform instance
```

Run the focused hosted data-path test with Nirmaan or CMake:

```bash
# Using Nirmaan Developer CLI:
.\nirmaan.ps1 build drone-arm64 --smoke
.\nirmaan.ps1 build robot-riscv64 --smoke

# Or host CTest target directly:
cmake -S . -B build/robotics-demo -DBHARAT_BUILD_HOST_TESTS=ON
cmake --build build/robotics-demo --target host_test_robotics_demo
ctest --test-dir build/robotics-demo -R host_test_robotics_demo --output-on-failure
```

The test initializes the virtual platform, opens and subscribes to generic
sensors, arms four motors, renders the dashboard, rejects a stale stream and a
replayed actuator command, and verifies explicit safe-state neutralization.

## Closed-loop simulation scenario (opt-in)

`bh_robotics_demo_init_closed_loop()` enables an opt-in simulation scenario that
does not write the fixed demonstration motor commands. It binds a virtual
encoder to the existing `BH_SENSOR_SPEED` stream, reads feedback through
`bh_sensormgr`, and writes the calculated command through `bh_actuator_mgr`.

The virtual encoder provider (`core/drivers/sensor/virtual/virtual_encoder.c`)
reports signed velocity, wrapped position, direction and a monotonic timestamp.
It uses a fixed bank of four encoders, no dynamic allocation and no locks.

Closed-loop simulation contract:

- Caller supplies monotonic virtual time to each step.
- Motor dynamics are a first-order lag with a caller-configured time constant.
- Speed control is a bounded PI controller with output limits and conditional
  integral anti-windup.
- Encoder observations that are future-dated, stale, malformed, non-finite or
  out-of-range are rejected.
- Actuator write status is checked before outputs are reported as enabled.
- Fault injection covers encoder disconnect, frozen feedback, sensor drift,
  actuator rejection, simulated motor stall and timing failures.
- Unrecoverable failures latch the simulated safe state. Recovery needs the
  injections cleared, validated feedback and an explicit recovery call.

Run the focused host tests:

```bash
cc -std=c11 -g -O1 -I. -Iinterface/include \
  quality/tests/host/robotics/test_robotics_control.c \
  core/stacks/robotics/robotics_demo.c \
  core/drivers/sensor/virtual/virtual_encoder.c \
  core/drivers/sensor/virtual/virtual_sensors.c \
  core/drivers/sensor/replay/sensor_trace_replay.c \
  core/drivers/actuator/virtual/virtual_motors.c \
  core/services/device/sensormgr/sensormgr.c \
  core/services/device/actuator_mgr/actuator_mgr.c \
  core/platform/qemu/robot/robot_platform.c \
  -o /tmp/test_robotics_control && /tmp/test_robotics_control
```

Observed host result (GCC 13, -O1, 100 Hz, requested 1.000 m/s): measured
0.995 m/s, controller output 0.497, tracking error 0.005 m/s after 4 s.
Fixed memory footprint: demo 4512 bytes, encoder 40 bytes, report 80 bytes.
The 10,000-step run stayed in NORMAL with zero rejected samples.

QEMU execution is BLOCKED in the current environment because QEMU and the
cross toolchain are not available.

## Scope

This first increment is a deterministic hosted/QEMU device model. It does not
claim physical BSP integration, flight control, sensor fusion, or production IPC
transport. Hardware GPIO, I2C, SPI, PWM, UART, CAN, ADC, capture timer, and
watchdog bindings can implement the same class boundaries incrementally.

The closed-loop scenario is simulation only. It makes no safety certification,
physical motion or hard real-time claim.
