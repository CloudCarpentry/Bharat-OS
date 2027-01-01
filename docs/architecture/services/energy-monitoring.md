---
title: "Native Energy Monitoring Service (BH-ENERGY-001C)"
status: Draft
owner: Documentation Working Group
last_updated: 2027-01-01
tags:
  - docs
  - architecture
  - services
  - energy
  - modbus
  - rtos
see_also:
  - ../../protocols/modbus.md
---

# Native Energy Monitoring Service (BH-ENERGY-001C)

## Scope

`arm64_energy_monitor_headless` and `riscv32_energy_monitor_headless` are native
Bharat-OS QEMU demos of an industrial energy monitor. In each, two native
user-space processes run under `rt-supervisor`:

- `energy_meter_simulator` is a read-only Modbus meter with the portable
  `bh_modbus_meter_sim_t` register map. It answers function code 04 requests.
- `energy_logger` polls the meter through `bh_energy_monitor_t` and the portable
  Modbus RTU client. It keeps a fixed-size local history, verifies quality,
  rejects bad CRC, bounds timeouts, detects stale data, recovers, and sleeps
  between polls. Its caller-owned scheduler uses monotonic absolute deadlines,
  skips overdue polls instead of bursting catch-up requests, and gates offline
  probes through the device-health recovery deadline.

The measurement is never passed directly from the simulator. The logger receives
encoded Modbus RTU response bytes and decodes them. Fault injection changes what
the meter sends, or withholds its reply, so the logger's own error paths run.

This is a simulation of the serial link, not an RS-485 implementation. It does
not prove electrical behaviour, UART timing, or physical-meter interoperability.

## Polling and recovery

`bh_energy_polling_t` is caller-owned state in the Modbus stack. Each call to
`bh_energy_polling_step()` performs no more than one poll. When execution misses
one or more deadlines, the engine records the misses and advances to the next
future deadline; it never sends a burst of stale requests. Deadlines saturate
instead of wrapping, and a regressing caller clock rebases the schedule.

The logger uses `bh_energy_monitor_should_poll()` for the actual continuous
path. While the meter is offline, ordinary polling is suppressed until the
health state's next recovery deadline. The simulated fault sequence exercises
CRC failures, disconnection, bounded recovery probes, reconnection, the
configured successful-measurement threshold, and delayed execution. Only valid,
fresh measurements enter the fixed-capacity history.

<img src="energy-monitoring.svg" alt="Energy monitor polling, offline recovery gating, and bounded measurement history" width="760" />

## Architecture

```
rt-supervisor
  |-- energy_meter_simulator (separate process, service id 25)
  |     bh_modbus_meter_sim_t + bh_modbus_server_handle_pdu
  |     receive endpoint <--- encoded Modbus RTU request
  |     send endpoint    ---> encoded Modbus RTU response
  |
  `-- energy_logger (separate process, service id 26)
        bh_energy_monitor_t -> bh_modbus_client -> bh_modbus_rtu_*
        send endpoint    ---> encoded Modbus RTU request
        receive endpoint <--- encoded Modbus RTU response
        bh_energy_native_transport_t (portable transport contract)
```

`rt-supervisor` creates two IPC endpoint pairs. It sends one 16-byte
`bh_energy_link_t` message for each endpoint half, plus the other program's
process id. It gives the logger `SEND` on the meter's receive endpoint and
`RECEIVE` on its own reply endpoint. It gives the simulator `RECEIVE` on its
request endpoint and `SEND` on the logger's reply endpoint. The supervisor keeps
the other halves so the endpoints stay alive.

The logger never has a capability to read the meter's memory or to send on its
own reply endpoint. Every received message is checked against the expected peer
process id from the kernel-authenticated IPC envelope. The logger's attempt to
send on its receive-only capability is denied by the kernel and logged as an
audit event.

## Transport

`bh_energy_native_transport_t` implements the existing
`bh_modbus_transport_t` contract:

- one IPC message carries one complete encoded Modbus RTU ADU;
- payload is at most 64 bytes, with 56 bytes for Modbus data after the kind and
  length fields;
- receive is bounded by the monitor's transaction deadline; kernel monotonic
  time is read with `SYSCALL_TIME_GET`;
- messages from another process, of another kind, or of an invalid length are
  rejected;
- the send path is bounded to 100 ms and never spins;
- no POSIX socket, serial, poll or PTY code is linked into either program.

The RTU stream assembler waits for `t3.5` by asking the transport for a receive
deadline. On an IPC link this is a simulated inter-frame delay. On real hardware
the transport must provide the same deadline and the serial driver must provide
the byte timing.

Fault control is a one-byte control message from the logger to the simulator:

| Fault | Simulator action |
| --- | --- |
| `NONE` | Encode and send the normal response |
| `BAD_CRC` | Flip the last CRC byte; the logger must return `BH_MODBUS_ERR_BAD_CRC` |
| `DROP_REPLY` | Use the request but send no response; the logger must time out |

Because an endpoint has one message slot, the control send completes only after
the simulator has taken the control message. The following request cannot reach
the simulator before the fault is applied.

## Capabilities and isolation

| Process | Capabilities used |
| --- | --- |
| `energy_logger` | bootstrap/event/process caps, endpoint SEND to the meter, endpoint RECEIVE for replies |
| `energy_meter_simulator` | bootstrap/event/process caps, endpoint RECEIVE for requests, endpoint SEND for replies |

Neither program opens a file, maps shared memory, or gets a UART/serial device.
The logger has no send right on its receive endpoint. The simulator has no
receive right on its send endpoint. The supervisor passes peer process ids, and
both programs discard messages whose sender does not match.

## Build and run

From the repository root, with CMake, Ninja, Clang/LLD and QEMU installed:

```sh
python3 tools/build.py build \
  --target-yaml delivery/targets/qemu/arm64_energy_monitor_headless.yaml

python3 tools/build.py run \
  --target-yaml delivery/targets/qemu/arm64_energy_monitor_headless.yaml \
  --smoke

python3 tools/build.py build \
  --target-yaml delivery/targets/qemu/riscv32_energy_monitor_headless.yaml

python3 tools/build.py run \
  --target-yaml delivery/targets/qemu/riscv32_energy_monitor_headless.yaml \
  --smoke
```

Expected QEMU result: `PASS: All 37 required boot contract markers observed
successfully, and no forbidden markers found.`

## QEMU evidence (2027-01-01)

Platform: QEMU 8.2.2, TCG (no KVM), native static runtime, one CPU per target.
Both tests use separate logger and meter processes exchanging encoded RTU
messages through native IPC. The latency ranges summarize repeated successful
runs; TCG scheduling causes run-to-run variation. This is simulation evidence
only.

| Observation | ARM64 MMU-Lite, 64 MiB | RISC-V 32 MPU, 256 MiB |
| --- | --- | --- |
| Contract markers | 37/37, no forbidden | 37/37, no forbidden |
| Configured poll interval | 100 ms | 100 ms |
| CRC fault to OFFLINE | 499.9–500.0 ms | 407.9 ms |
| Minimum observed recovery-probe gap | 100.2–100.8 ms | 100.1–101.7 ms |
| OFFLINE to HEALTHY | 401.0–402.0 ms | 402.0–578.1 ms |
| Continuous poll attempts | 13 | 13 |
| Valid / invalid observations | 6 / 7 | 6 / 7 |
| Total missed periods (including deliberate delay) | 5 | 9 |
| Missed periods during delayed-execution scenario | 2 | 5 |
| Health-state transitions | 4 | 4 |
| History drops | 10 | 10 |
| Observed span of poll completions | 1.401–1.402 s | 1.780–1.794 s |
| Idle host CPU | Not measured | Not measured |

Both serial logs and structured evidence are retained in the generated build
tree:

| Target | Serial log | Structured evidence |
| --- | --- | --- |
| ARM64 | `build/arm64-edge/manifests/boot.log` | `build/evidence/arm64_energy_monitor_headless_evidence.json` |
| RISC-V 32 | `build/riscv32-qemu-mmu-lite-headless/manifests/boot.log` | `build/evidence/riscv32_energy_monitor_headless_evidence.json` |

## Footprint

| Artifact | ARM64 | RISC-V 32 |
| --- | ---: | ---: |
| `energy_logger` ELF file | 45,208 B | 36,848 B |
| Logger text / data / BSS (`size`) | 39,360 / 0 / 0 B | 30,841 / 124 / 0 B |
| `energy_meter_simulator` ELF file | 17,336 B | 8,912 B |
| Simulator text / data / BSS (`size`) | 14,380 / 0 / 112 B | 5,849 / 72 / 81 B |
| Packaged `init_module.bin` | 184,504 B | 175,076 B |
| Kernel artifact | `kernel.bin`, 496,784 B | `kernel.elf`, 648,268 B |

Caller-owned state measured on the host ABI: monitor 2,528 B, polling scheduler
56 B, sample 48 B, and bounded history 408 B total (384 B of sample entries
plus indexes/counters). The library and applications do not allocate
dynamically. These ELF sizes exclude process stacks, startup regions, and kernel
process/capability/thread objects. The target RAM sizes are bounds, not measured
peak resident-memory figures. Summing page-rounded `PT_LOAD` segments and the
existing per-process 64 KiB stack, 4 KiB startup page, and 4 KiB guard gives
static virtual-memory estimates of about 116 / 96 KiB for the ARM64 logger /
simulator and 112 / 88 KiB for the RISC-V 32 logger / simulator. These are
layout estimates, not runtime peak measurements.

## Smaller profiles

`BH_ENERGY_LOG_CAPACITY` (default 8) controls static history capacity. The IPC
transport adds no queue or heap: one 64-byte message and bounded monitor state.
The RISC-V 32 MPU variant was built and run using its native static-runtime
target. ARM32 energy-monitor execution was not attempted; neither 32-bit result
is an MCU footprint or hardware qualification.

## Supported architectures and gaps

The Modbus stack, polling engine, energy monitor and native transport are
portable C and contain no architecture-specific code.

| Architecture | Static runtime target | Energy demo status | Main gap |
| --- | --- | --- | --- |
| ARM64 MMU-Lite | Yes | **Verified in QEMU** | Simulated serial transport only |
| ARM32 MPU-only | Yes | Not attempted | Energy-specific target and runtime qualification remain |
| RISC-V 32 MPU-only | Yes | **Verified in QEMU** | Simulated serial transport only |
| RISC-V 64 MMU-Lite | Yes | Not built or run | No energy target or QEMU evidence; expected work is target/CMake wiring and a contract run |
| x86_64 MMU-Lite | Yes | Not built or run | No energy target or QEMU evidence; expected work is target/CMake wiring and a contract run |

No kernel, scheduler, process, VM, capability ABI, UART or serial-driver code was
changed for this task. The only transport is native IPC; the freestanding
Modbus library still contains no POSIX host transport.

## Limitations

- IPC simulation: no RS-485 transceiver, direction control, termination,
  common-mode range, isolation, or electrical timing.
- QEMU TCG timing is not real-time. Observed fault-detection and recovery
  durations are emulator results, not hardware latency guarantees.
- One outstanding Modbus request; no pipelining or multiple masters.
- Fixed history of 8 samples and no persistence.
- Fault injection is deliberate control traffic, not physical noise.
- No real meter, cable, UART or field installation was tested.

## Next steps for a physical meter

1. Add a native UART/serial transport that implements
   `bh_modbus_transport_t`, including bounded send, receive deadline,
   `session_invalidate`, and explicit RS-485 direction control.
2. Use the existing RTU stream assembler; do not duplicate framing in the driver.
3. Measure `t1.5`/`t3.5` with the actual UART FIFO, interrupt latency and
   transceiver turnaround.
4. Verify A/B levels, bias, termination, isolation and EMC on the installation.
5. Run read-only FC 04 against the chosen meter, including exception responses,
   cable disconnect, reconnect and recovery.
6. Keep QEMU/IPC evidence, host/PTY evidence and physical RS-485 evidence
   separate. Do not claim physical qualification from this demo.
