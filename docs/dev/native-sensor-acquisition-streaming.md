# Native Sensor Acquisition, Streaming and Buffering (BH-SENSOR-002B)

## Scope

This document describes the portable C acquisition layer in
`core/services/device/sensormgr`. It builds on BH-SENSOR-002A trace replay and
does not change the kernel, scheduler, timer subsystem, syscall ABI, virtual
sensor ABI, or conveyor sensor hub.

## Modes

- Synthetic compatibility mode: used when no clock is configured.
  `bh_sensormgr_read()` acquires directly from the virtual sensor bank and
  preserves the previous demonstration behavior.
- Clock-driven mode: enabled by `bh_sensormgr_init_with_clock()`,
  `bh_sensormgr_init_with_clock_ptr()`, or `bh_sensormgr_set_clock()`.
  Acquisition is driven by `bh_sensormgr_acquire()` or its aliases. Reads
  return the latest buffered observation for that stream.

## Sampling Contract

- Supported rates: 1 Hz to 1,000 Hz.
- Period: `1,000,000,000 / rate_hz` nanoseconds, using integer arithmetic.
- Acquisition deadlines are absolute and per stream.
- A stream becomes due when `now_ns >= next_deadline_ns`.
- Missed periods are counted, but at most one observation is produced per
  acquisition call. There is no unbounded catch-up loop.
- Clock regression resets stream deadlines to `now_ns + period_ns` and does
  not produce samples for the skipped interval.

## Multi-Subscriber Contract

- Multiple streams may subscribe to the same sensor type.
- Acquisition is grouped by sensor type, so one underlying read is performed
  per due type even when several streams are due.
- Each stream keeps its own one-slot latest observation and delivery state.
- A fast subscriber cannot consume observations buffered for a slower
  subscriber.
- Stream handles carry a slot index and generation. Unsubscribe invalidates
  the old handle. Reused slots reset all state and increment generation.

## Read Semantics

- Clock-driven read returns `BH_ERR_TRY_AGAIN` before the first acquired
  sample. This is an early read and is counted.
- After acquisition, read returns the latest buffered sample and marks it
  delivered.
- Reads do not advance acquisition. Acquisition and application polling are
  independent.
- Synthetic mode reads acquire immediately and retain previous behavior.

## Sample Quality

- Valid samples retain `BH_SENSOR_SAMPLE_VALID`.
- Missed acquisition periods mark the delivered sample `BH_SENSOR_SAMPLE_STALE`.
- Invalid observations are counted and are not replaced with fabricated
  valid measurements.
- Duplicate timestamps are counted.
- Buffer overflow is counted when an undelivered sample is overwritten.
- Trace restarts are counted when a new timestamp is older than the previous
  one for that sensor type.

## Diagnostics

Each stream and the manager expose:

- `samples_produced`
- `samples_delivered`
- `missed_intervals`
- `stale_samples`
- `invalid_observations`
- `buffer_overflows`
- `early_reads`
- `duplicate_timestamps`
- `clock_regressions`
- `sensor_restarts`

## Memory Usage

Measured with GCC on x86_64 for the host-test object set:

- `bh_sensormgr_t`: 1,528 bytes
- `bh_sensormgr_stream_slot_t`: 136 bytes
- `bh_sensormgr_diagnostics_t`: 40 bytes
- `bh_sensor_sample_t`: 40 bytes
- `bh_sensor_trace_replay_t`: 976 bytes
- `bh_virtual_sensor_bank_t`: 32 bytes

The manager reserves eight fixed stream slots and one latest observation per
sensor type. No dynamic allocation is used.

## QEMU Readiness

QEMU runtime verification is not available in this environment. Native
verification commands are:

```sh
cmake --build build/host-test --target host_test_sensor_acquisition host_test_robotics_demo host_test_robot_platform
ctest --test-dir build/host-test -R 'sensor_acquisition|robotics_demo|robot_platform|sensor_trace_replay'
```

QEMU integration and runtime sensor acquisition testing are BLOCKED in this
environment.
