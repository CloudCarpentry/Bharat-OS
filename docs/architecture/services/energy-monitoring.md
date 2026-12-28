---
title: "Native Energy Monitoring Service (BH-ENERGY-001A)"
status: Draft
owner: Documentation Working Group
last_updated: 2026-12-28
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

# Native Energy Monitoring Service (BH-ENERGY-001A)

## Scope

`arm64_energy_monitor_headless` is a native Bharat-OS ARM64 QEMU demo of an
industrial energy monitor. Two native user-space processes run under
`rt-supervisor`:

- `energy_meter_simulator` is a read-only Modbus meter with the portable
  `bh_modbus_meter_sim_t` register map. It answers function code 04 requests.
- `energy_logger` polls the meter through `bh_energy_monitor_t` and the portable
  Modbus RTU client. It keeps a fixed-size local history, verifies quality,
  rejects bad CRC, bounds timeouts, detects stale data, recovers, and sleeps
  between polls.

The measurement is never passed directly from the simulator. The logger receives
encoded Modbus RTU response bytes and decodes them. Fault injection changes what
the meter sends, or withholds its reply, so the logger's own error paths run.

This is a simulation of the serial link, not an RS-485 implementation. It does
not prove electrical behaviour, UART timing, or physical-meter interoperability.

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
```

Expected QEMU result: `PASS: All 28 required boot contract markers observed
successfully, and no forbidden markers found.`

## QEMU evidence (2026-12-28)

Platform: QEMU 8.2.2 `virt`, Cortex-A72, 1 CPU, 64 MiB, TCG (no KVM), static
native runtime, MMU-Lite. This is simulation evidence only.

| Item | Observed |
| --- | --- |
| Contract markers | 28/28 required, no forbidden |
| Sample | 231.0 V, 5000 mA, 499.8 Hz, 28.5 °C, PF 0.98 |
| Apparent / active power | 1155 VA / 1131 W |
| Boot to first measurement, host wall clock | 10.6 s |
| Guest monotonic time at first sample | 9.1–9.8 s across runs |
| First Modbus transaction | 16–19 ms |
| Drop-reply timeout | 379–399 ms (configured deadline 200 ms; QEMU TCG scheduling) |
| Recovery after timeout/stale | 7–11 ms |
| Poll interval after tests | 1 s |
| Idle host CPU after `RT_RUNTIME: STABLE` | 0.40 % over 5 s |
| History capacity | 8 samples, 8 retained after 12 appends, 4 dropped |

## Footprint (ARM64, static, 64 MiB guest)

| Artifact | Size |
| --- | --- |
| `energy_logger` executable | 38,376 bytes (load segments 34,092 B) |
| `energy_meter_simulator` executable | 17,160 bytes (load segments 14,672 B) |
| Linked Modbus + energy-monitor text in logger | 16,308 bytes |
| Linked Modbus + energy-monitor text in simulator | 8,312 bytes |
| `rt-supervisor` | 33,720 bytes |
| Packaged `init_module.bin` (supervisor + rt_task + rt_libc + both apps) | 183,656 bytes |
| `kernel.bin` | 496,800 bytes |

Approximate runtime virtual memory per program: logger about 108 KiB and
simulator about 88 KiB, including page-rounded image, a 64 KiB user stack, a
4 KiB startup page and a 4 KiB guard page. This excludes kernel process,
capability and thread objects. The 64 MiB guest is the target memory bound; the
applications add no dynamic allocation and keep no files.

The logger history is `8 * sizeof(bh_energy_sample_t)` plus 32 bytes of indexes
and counters. It is a fixed array; overflow drops the oldest sample and increments
`dropped`.

## Smaller profiles

Only the 64 MiB guest profile was built and run. For a smaller device, the only
application-level memory knob without changing behaviour is
`BH_ENERGY_LOG_CAPACITY` (default 8). Setting it to 4 removes four samples from
both binaries' static data. The IPC transport adds no queue or heap: one 64-byte
message and the bounded monitor state. The 64 KiB user stack and 4 KiB startup
page are kernel loader constants, not application settings.

ARM32 and RISC-V 32 MPU profiles are smaller in RAM but need position-independent
native images and MPU region validation. Those variants, and any guest below
64 MiB, were **NOT RUN**. Do not claim a measured MCU footprint from this demo.

## Supported architectures and gaps

Only ARM64 was built and run for this task. The Modbus stack, energy monitor and
native transport are portable C and do not use architecture-specific code.

| Architecture | Static runtime target | Energy demo status | Main gap |
| --- | --- | --- | --- |
| ARM64 MMU-Lite | Yes | **Verified in QEMU** | None for the simulated demo |
| ARM32 MPU-only | Yes | Not built or run | MPU loader requires a position-independent native image; verify PIE/link layout and MPU regions before adding a target |
| RISC-V 32 MPU-only | Yes | Not built or run | Same MPU/PIE constraint; no energy target exists and its toolchain/QEMU run is not qualified |
| RISC-V 64 MMU-Lite | Yes | Not built or run | No energy target or QEMU evidence; expected work is target/CMake wiring and a contract run |
| x86_64 MMU-Lite | Yes | Not built or run | No energy target or QEMU evidence; expected work is target/CMake wiring and a contract run |

No kernel, scheduler, process, VM, capability ABI, UART or serial-driver code was
changed for this task. The only transport is native IPC; the freestanding
Modbus library still contains no POSIX host transport.

## Limitations

- IPC simulation: no RS-485 transceiver, direction control, termination,
  common-mode range, isolation, or electrical timing.
- QEMU TCG timing is not real-time. The 16 ms transaction and 379 ms timeout are
  emulator observations, not hardware latency guarantees.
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
