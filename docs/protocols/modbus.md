---
title: "Modbus Protocol Library (`BH-PROTO-001` / `001B` / `001C`)"
status: Draft
owner: Documentation Working Group
last_updated: 2026-12-28
tags:
  - docs
  - protocols
  - modbus
  - industrial
  - energy
see_also:
  - README.md
---

# Modbus Protocol Library (`BH-PROTO-001` / `001B` / `001C`)

Portable, freestanding C implementation of Modbus RTU and Modbus TCP (MBAP)
framing, register maps, exception handling, a transport-independent client with
monotonic-clock timeouts, a bounded Modbus TCP stream assembler, and a
transport-independent energy-monitoring foundation.

- **BH-PROTO-001**: RTU/TCP framing, read-only meter simulator, client/server.
- **BH-PROTO-001B**: bounded TCP stream assembly for partial and batched frames.
- **BH-PROTO-001C**: real host POSIX TCP transport adapter, TCP session recovery
  contract, corrected meter arithmetic and units, energy-monitoring sample
  collector (CLI), loopback meter server, and a runnable fault-injection demo.

The freestanding protocol library remains free of OS, socket, network-driver
and scheduler dependencies. All POSIX socket code lives outside it under
`core/stacks/modbus/host/` and is compiled only into host tests and examples.

## Location

- Public headers:
  - `core/stacks/include/bharat/stacks/modbus/modbus.h`
  - `core/stacks/include/bharat/stacks/modbus/energy_monitor.h`
- Freestanding library (`bharatos_stack_modbus`):
  - `core/stacks/modbus/modbus_crc.c`
  - `core/stacks/modbus/modbus_frame.c`
  - `core/stacks/modbus/modbus_stream.c`
  - `core/stacks/modbus/modbus_server.c`
  - `core/stacks/modbus/modbus_client.c`
  - `core/stacks/modbus/energy_monitor.c`
- Host-only POSIX components (not in the freestanding library):
  - `core/stacks/modbus/host/modbus_tcp_posix.{h,c}` — TCP transport adapter and loopback listener
  - `core/stacks/modbus/host/modbus_meter_server_posix.{h,c}` — loopback read-only meter server with fault injection
- Host tests:
  - `quality/tests/host/protocols/modbus/test_modbus.c` (existing, extended)
  - `quality/tests/host/protocols/modbus/test_energy_monitor.c`
  - `quality/tests/host/protocols/modbus/test_modbus_transport.c`
  - `quality/tests/host/protocols/modbus/run_host_tests.sh`
- Example / demonstration:
  - `core/stacks/modbus/examples/energy_monitor/modbus_energy_monitor.c` — collector CLI
  - `core/stacks/modbus/examples/energy_monitor/modbus_energy_demo.c` — fault-injection demo and `serve` mode
  - `core/stacks/modbus/examples/energy_monitor/build.sh`, `run_demo.sh`, `test_interop.py`
- Design diagram: [`modbus-tcp-stream-assembler.svg`](modbus-tcp-stream-assembler.svg)

## Status

| Capability | Status | Evidence or gap |
|---|---|---|
| Modbus TCP frame encoding and decoding | Implemented | Host tests: `test_tcp_mbap_and_malformed` |
| Read coils and registers | Implemented | Host tests: `test_client_end_to_end` (RTU and TCP) |
| Simulated read-only power meter | Implemented | Corrected active/apparent power, PF, signed temperature, saturation flags; host tests |
| Transport-independent client | Implemented | `bh_modbus_transport_t`, complete/fragmented TCP loopback tests |
| Basic timeout and malformed-packet tests | Implemented | Host tests: monotonic-clock timeout, drops, bad CRC/tx/unit/proto/length |
| Fragmented TCP stream handling | Implemented and host-tested | Stream assembler + real loopback TCP server sending 3-byte response fragments |
| Multiple frames received together | Implemented and host-tested | Stream test feeds two complete ADUs in one buffer; extra response rejected |
| Real TCP transport adapter (host POSIX) | Implemented and host-tested | `test_modbus_transport`, `modbus_energy_demo` on loopback sockets |
| Session recovery after timeout/corruption/disconnect | Implemented and host-tested | Real TCP fault-injection tests and demo scenarios |
| Independent Modbus interoperability | Verified on host loopback | Python stdlib client against Bharat server and Python server against Bharat client |
| Energy monitoring foundation + CLI | Implemented and host-tested | `energy_monitor.c/.h`, `test_energy_monitor`, `modbus_energy_monitor` |
| Native Bharat runtime qualification | Pending | No kernel/driver/netstack transport adapter; no QEMU/on-target Modbus run |
| Physical device qualification | Pending | No physical meter or hardware adapter tested |
| Industry pack qualification | Blocked | `delivery/packs/components.yaml` context only; pack qualification is separate |

Three qualification levels are deliberately kept separate:

1. **Host socket interoperability** — verified in this change on Linux loopback
   sockets (Bharat-to-Bharat and independent Python client/server).
2. **Native Bharat runtime qualification** — NOT done. The host POSIX adapter
   is not the Bharat runtime transport.
3. **Physical device qualification** — NOT done. No real meter or serial/TCP
   plant hardware was used.

## Engineering Guarantees

- **Zero dynamic allocation in the protocol library**: callers supply register
  maps, buffers, client state, stream state and monitor state.
- **Freestanding library**: `<stdint.h>`, `<stdbool.h>`, `<stddef.h>` only;
  32-bit and 64-bit safe; explicit big-endian payload and little-endian RTU
  CRC-16 helpers. The POSIX adapter is outside the library.
- **Fail closed**: strict bounds and overflow checks (`start + qty`), exact MBAP
  `length` matching, `protocol_id == 0`, CRC-16 validation, unit/transaction ID
  matching, and latched TCP session faults.
- **Monotonic deadlines**: timeouts use injected `now_ns(ctx)`; the host adapter
  uses `clock_gettime(CLOCK_MONOTONIC)`. No spin-count waits.
- **Bounded buffers and attempts**: fixed stream buffer, fixed host buffers,
  bounded connect/reconnect attempts, bounded per-transaction send/recv.
- **Loopback-only host endpoints**: listener binds `127.0.0.1`; adapter rejects
  non-loopback destinations unless `allow_non_loopback` is explicitly set.
- **Read-only default demo**: `bh_modbus_meter_sim_init()` sets `read_only = true`;
  FC 05/06/15/16 return exception `0x01` (`ILLEGAL_FUNCTION`).

## Supported Operations

- Framing: RTU (CRC-16 polynomial `0xA001`), TCP MBAP (`protocol_id = 0`).
- Read: FC `0x01` (Coils), `0x02` (Discrete Inputs), `0x03` (Holding
  Registers), `0x04` (Input Registers).
- Write (server, disabled when `read_only = true`): FC `0x06` (Write Single
  Register).
- Exceptions: `fc | 0x80` with standard exception codes (`0x01`–`0x06`).

## Modbus TCP Frame Layout

```text
+----------+------------+----------+--------+----------+-------------------+
| tx id    | proto = 0  | length   | unit   | function | PDU data          |
| 2 bytes  | 2 bytes    | 2 bytes  | 1 byte | 1 byte   | 0..252 bytes      |
+----------+------------+----------+--------+----------+-------------------+
|<--------- MBAP header (7 bytes) ---------->|<--------- PDU (1..253) -->|
```

- `length` counts `unit + function + PDU data`. Minimum is `2` (total ADU `8`
  bytes). Maximum is `254` (total ADU `260` bytes: `BH_MODBUS_TCP_MAX_ADU`).
- Any non-zero `protocol_id` is rejected before the frame is accepted.

## Bounded TCP Stream Assembler (`BH-PROTO-001B`)

![Modbus TCP stream assembler design](modbus-tcp-stream-assembler.svg)

### Data flow

```mermaid
flowchart LR
    T["TCP transport fragments<br/>1..N bytes per recv"] --> F["bh_modbus_tcp_stream_feed()<br/>append to bounded buffer"]
    F --> N["bh_modbus_tcp_stream_next()<br/>validate MBAP, wait for full ADU"]
    N -->|"BH_MODBUS_OK"| D["Existing bh_modbus_tcp_decode()<br/>header + PDU to caller"]
    N -->|"BH_MODBUS_NEED_MORE"| K["Keep bytes buffered"]
    N -->|"BAD_PROTO_ID / BAD_LENGTH"| E["Latch fault, discard buffer<br/>only stream_reset() recovers"]
    D --> C["TCP client loop<br/>bh_modbus_client_read_regs()"]
    C --> M["Simulated industrial meter<br/>read-only register map"]
```

The stream buffer is fixed at `BH_MODBUS_TCP_STREAM_BUF_CAP` (520 bytes = two
maximum TCP ADUs). `feed` appends without consuming and returns
`BH_MODBUS_ERR_BUFFER_TOO_SMALL` unchanged if full. `next` checks
`protocol_id == 0` and `2 <= length <= 254` after 6 header bytes, before waiting
for the payload; it reuses `bh_modbus_tcp_decode()` for complete frames.
Incomplete data returns `BH_MODBUS_NEED_MORE`. A bad header/decoder result
latches a fault and discards buffered bytes; only `bh_modbus_tcp_stream_reset()`
clears it.

## Real TCP Transport Adapter (`BH-PROTO-001C`)

All POSIX code is host-only. The transport interface was extended in a
backward-compatible way (new fields appended after the original four fields):

```c
typedef struct {
    int (*send)(void *ctx, const uint8_t *buf, size_t len);
    int (*recv)(void *ctx, uint8_t *buf, size_t max_len, size_t *out_len, uint64_t deadline_ns);
    uint64_t (*now_ns)(void *ctx);
    void *ctx;
    int (*send_deadline)(void *ctx, const uint8_t *buf, size_t len, uint64_t deadline_ns);
    void (*session_invalidate)(void *ctx);
} bh_modbus_transport_t;
```

- `send_deadline` bounds sends by the same transaction deadline as `recv`. If a
  legacy transport omits it, the client calls `send` (the POSIX adapter's legacy
  `send` uses a configured bounded I/O timeout).
- `session_invalidate` closes/discards connection state after an ambiguous TCP
  failure so the next send reconnects cleanly. If omitted, the client latches
  `BH_MODBUS_ERR_SESSION_FAULT` until `bh_modbus_client_reset_session()`.

### Host architecture

```mermaid
flowchart TB
    subgraph Host["Host-only POSIX (core/stacks/modbus/host)"]
        AD["bh_modbus_posix_t<br/>non-blocking socket, poll, monotonic deadline,<br/>bounded reconnect, session_invalidate"]
        SRV["bh_modbus_meter_server_t<br/>127.0.0.1 listener, one client at a time,<br/>fault injection"]
    end
    subgraph Example["Example (core/stacks/modbus/examples/energy_monitor)"]
        CLI["modbus_energy_monitor CLI<br/>JSON/CSV collector"]
        DEMO["modbus_energy_demo<br/>scenarios + serve mode"]
    end
    subgraph Lib["Freestanding library (bharatos_stack_modbus)"]
        CL["bh_modbus_client_t<br/>deadline + session recovery"]
        ST["bh_modbus_tcp_stream_t"]
        EN["bh_energy_monitor_t<br/>polling, validation, stale, counters"]
        PD["bh_modbus_server_handle_pdu<br/>bh_modbus_tcp_encode/decode"]
        METER["bh_modbus_meter_sim_t<br/>read-only register map"]
    end
    CLI --> EN
    DEMO --> EN
    EN --> CL
    AD --> CL
    CL --> ST
    CL --> PD
    SRV --> PD
    SRV --> METER
    SRV --> ST
    AD <-->|"loopback TCP 127.0.0.1"| SRV
```

### Adapter behaviour

- **Real sockets**: non-blocking `AF_INET`/`AF_INET6` TCP stream sockets.
- **Connect**: non-blocking connect with bounded connect timeout per attempt,
  bounded overall transaction deadline, bounded attempts (`max_connect_attempts`
  for initial connection, `max_reconnect_attempts` after invalidate/disconnect),
  bounded retry delay, `EINTR` handling. Errors map to
  `CONNECT_REFUSED`, `CONNECT_TIMEOUT` or `CONNECT_FAILED`.
- **Partial sends**: loops `send()` with `MSG_NOSIGNAL` and `poll(POLLOUT)`
  until all bytes are sent or the transaction deadline expires. A timeout closes
  the socket. If no bytes were sent on a stale connection, one reconnect retry
  is allowed within the deadline.
- **Partial receives**: loops `recv()` with `poll(POLLIN)` until bytes arrive,
  EOF/disconnect or deadline. The client feeds fragments into the stream
  assembler.
- **Interrupted system calls**: `EINTR` is retried in connect, send, recv, poll,
  accept and sleep paths, with the monotonic deadline recomputed.
- **Explicit EOF**: `recv() == 0` sets `bh_modbus_posix_eof() == true` and
  `last_error == BH_MODBUS_POSIX_ERR_EOF`, closes the socket, and returns `-1`.
- **Connection refused / disconnect**: mapped to explicit `last_error` values
  and counters; socket is closed and next request reconnects within bounds.
- **Clean release**: `bh_modbus_posix_close()` and
  `bh_modbus_posix_listener_close()` close descriptors idempotently.
- **Loopback guard**: `bh_modbus_posix_init()` rejects non-loopback addresses
  with `BH_MODBUS_POSIX_ERR_LOOPBACK_REQUIRED` unless
  `allow_non_loopback = true`. The listener helper binds only `127.0.0.1`.

## TCP Session Recovery Contract (`BH-PROTO-001C`)

Resetting the parser does not remove stale bytes from the kernel socket.
`BH-PROTO-001C` closes the connection (`session_invalidate`) on any ambiguous
TCP failure before new data is accepted. The next exchange opens a new
connection with bounded reconnect attempts.

| Failure | Client result | Session action |
|---|---|---|
| Partial response timeout | `BH_MODBUS_ERR_TIMEOUT` | Adapter closes socket; client calls `session_invalidate`; next send reconnects |
| Malformed MBAP header (bad protocol ID/length) | `BH_MODBUS_ERR_BAD_PROTO_ID` / `BAD_LENGTH` | Stream latches fault, client invalidates socket; reconnect before next data |
| Incorrect transaction ID | `BH_MODBUS_ERR_BAD_TX_ID` | Client invalidates socket; reconnect before next data |
| Unexpected additional response (trailing bytes after the frame in one receive) | `BH_MODBUS_ERR_BAD_FRAME` | Client invalidates socket; reconnect before next data |
| Connection interruption / EOF / disconnect | `BH_MODBUS_ERR_TRANSPORT` | Adapter closes socket and reports EOF/error; client invalidates; next send reconnects |
| Delayed response past deadline | `BH_MODBUS_ERR_TIMEOUT` | Adapter closes socket; reconnect after delay completes |
| Transport without `session_invalidate` | `BH_MODBUS_ERR_SESSION_FAULT` on next request | Fails closed until `bh_modbus_client_reset_session()` |
| Modbus exception response (valid frame) | `BH_MODBUS_ERR_EXCEPTION` (+ code) | Connection stays valid |

The per-exchange stream reset is now paired with connection invalidation. It is
never treated as sufficient recovery by itself for ambiguous TCP sessions.

```mermaid
sequenceDiagram
    participant C as Client
    participant A as POSIX adapter
    participant S as Meter server
    C->>A: send FC04 request (bounded deadline)
    A->>S: TCP request
    S-->>A: partial response (5 bytes), then delay
    A-->>C: poll deadline expires
    A->>A: close socket (discard stale bytes)
    C->>C: session_invalidate + stream reset
    C-->>C: return TIMEOUT, failed_polls++
    C->>A: next request
    A->>S: reconnect (bounded attempts), new socket
    S-->>C: complete valid response
    C-->>C: valid sample, sequence++, reconnect_attempts++
```

## Meter Simulator Register Map and Units (`BH-PROTO-001C`)

Existing input register addresses `0..7` keep their meaning. Registers `8` and
`9` are explicit additions. All multi-register values are big-endian 16-bit.

| Input reg | Name | Units / encoding |
|---|---|---|
| 0 | `V_dV` voltage | 0.1 V/LSB (`2310` = 231.0 V, `2300` = 230.0 V) |
| 1 | `I_mA` current | 1 mA/LSB (`5000` = 5.000 A) |
| 2 | `P_W` active power | 1 W/LSB, saturated at `0xFFFF` |
| 3 | `PF_c` power factor | 0.01/LSB (`98` = 0.98) |
| 4 | `Freq_cHz` frequency | 0.01 Hz/LSB (`4998` = 49.98 Hz) |
| 5 | `Temp_dC` temperature | 0.1 degC/LSB, signed 16-bit two's complement (e.g. `0xFF83` = -12.5 degC) |
| 6 | `Status` | bit0 mains_ok, bit1 overtemp, bit2 alarm |
| 7 | `Energy_kWh` | 1 kWh/LSB |
| 8 | `S_VA` apparent power | 1 VA/LSB, saturated at `0xFFFF` |
| 9 | `Calc_flags` | bit0 P saturated, bit1 S saturated, bit2 PF clamped |

Example: `0xFF83` is `-(0x10000 - 0xFF83) = -125` in tenths = -12.5 degC.
`bh_modbus_decode_temp_dc()` performs the portable signed conversion.

| Holding reg | Name | Units / encoding |
|---|---|---|
| 0 | Rated voltage | 0.1 V/LSB (`2300` = 230.0 V) |
| 1 | Rated current | 1 mA/LSB (`16000` = 16.000 A) |
| 2 | Poll interval | 1 ms/LSB |
| 3 | Unit mode | 1 = read-only demonstration mode |

Discrete inputs: bit0 mains_ok, bit1 overtemp, bit2 alarm. Coils: bit0..7
reserved, read-only.

### Conversion and power rules

- Apparent power: `S_VA = (V_dV * I_mA) / 10000` (integer truncation).
- Active power: `P_W = (S_VA_unclamped * PF_c) / 100` (integer truncation).
  With default `PF_c = 98`, `2310 dV` and `5000 mA` give `S = 1155 VA` and
  `P = 1131 W`.
- Intermediate math uses `uint64_t`; both 16-bit power registers saturate at
  `0xFFFF` and set the matching `Calc_flags` bit instead of wrapping.
- Power factor above 100 is clamped to 100 and sets `PF_CLAMPED`.
- Signed temperature is encoded/decoded with two's-complement helpers; negative
  values round-trip correctly across 16-bit registers.
- Frequency `4998` is 49.98 Hz (centi-hertz), not 4998 Hz.
- The simulator remains deterministic and read-only by default. Write attempts
  return exception `0x01` and do not change holding registers.

## Energy Monitoring Foundation (`BH-PROTO-001C`)

`energy_monitor.h/.c` is transport-independent. `bh_energy_monitor_init()`
takes any `bh_modbus_transport_t`; polling, validation, stale handling and
counters do not know about sockets or POSIX.

- `bh_energy_monitor_poll()` reads all 10 input registers (FC 04, quantity 10).
- Returns `BH_MODBUS_OK` when the protocol read succeeded; always inspect
  `sample.valid` and `sample.quality`. Protocol/transport errors return the
  Modbus status.
- Timestamped sample record: monotonic `timestamp_ns`, 1-based `sequence`,
  raw/scaled voltage, current, active power, apparent power, power factor,
  frequency, signed temperature, status, calc flags, quality flags, valid/stale.
- Quality flags: `VALID`, `STALE`, `VOLTAGE_OUT_OF_RANGE`,
  `CURRENT_OUT_OF_RANGE`, `FREQ_OUT_OF_RANGE`, `TEMP_OUT_OF_RANGE`,
  `PF_OUT_OF_RANGE`, `SATURATED`, `STATUS_ALARM`, `MAINS_LOST`.
- Bounds defaults: voltage `<= 600.0 V`, current `<= 65.000 A`, frequency
  `40.00..70.00 Hz`, temperature `-40.0..125.0 degC`, PF `<= 1.00`. Saturation
  flags from the meter make the sample invalid.
- Counters: `successful_polls` (valid samples), `failed_polls` (transport,
  protocol or validation failures), `connection_errors` (timeout, transport,
  session/framing faults), `validation_failures`.
- Stale detection: `bh_energy_monitor_is_stale()` and
  `bh_energy_monitor_last_sample()` compare monotonic time with
  `stale_timeout_ns` (default 3 x poll interval).
- Configurable polling interval: `bh_energy_monitor_config_t.poll_interval_ns`
  plus CLI `--interval-ms`.
- Scaled integer helpers: `bh_energy_voltage_mv()`, `bh_energy_current_ua()`,
  `bh_energy_frequency_mhz()`, `bh_energy_temperature_mc()`,
  `bh_energy_pf_milli()`.

### Collector CLI

`modbus_energy_monitor` emits NDJSON (one measurement object per poll) or CSV.

```bash
bash core/stacks/modbus/examples/energy_monitor/build.sh
core/stacks/modbus/examples/energy_monitor/build/modbus_energy_monitor \
  --host 127.0.0.1 --port 1502 --unit 1 --count 3 \
  --interval-ms 1000 --timeout-ms 500 --stale-ms 3000 \
  --reconnect 2 --format json
```

Options: `--host`, `--port`, `--unit`, `--interval-ms`, `--count` (0 until
signal), `--timeout-ms`, `--stale-ms`, `--reconnect`, `--retry-ms`,
`--format json|csv`, `--help`. Exit code: `0` all samples valid, `1` at least
one failure/invalid sample, `2` usage/transport-init error.

Sample JSON record observed from the loopback simulated meter:

```json
{"type":"measurement","timestamp_ns":2536510393962,"sequence":1,"valid":true,"stale":false,"quality":1,"voltage_v":231.0,"current_a":5.000,"active_power_w":1131,"apparent_power_va":1155,"power_factor":0.98,"frequency_hz":49.98,"temperature_c":28.5,"status":1,"calc_flags":0,"error":"NONE","successful_polls":1,"failed_polls":0,"connection_errors":0,"validation_failures":0}
```

Sample CSV row:

```text
timestamp_ns,sequence,valid,stale,quality,voltage_v,current_a,active_power_w,apparent_power_va,power_factor,frequency_hz,temperature_c,status,calc_flags,error,successful_polls,failed_polls,connection_errors
2536579101382,1,true,false,1,231.0,5.000,1131,1155,0.98,49.98,28.5,1,0,NONE,1,0,0
```

### Example build, run, and interoperability commands

```bash
# Build the demo and collector CLI into examples/energy_monitor/build/
bash core/stacks/modbus/examples/energy_monitor/build.sh

# Run all loopback fault-injection scenarios
bash core/stacks/modbus/examples/energy_monitor/run_demo.sh

# Run a standalone loopback meter server (ephemeral port, 3 requests)
core/stacks/modbus/examples/energy_monitor/build/modbus_energy_demo \
  serve --port 0 --max-requests 3

# Independent Python stdlib interoperability tests
python3 core/stacks/modbus/examples/energy_monitor/test_interop.py
```

`test_interop.py` builds the example binaries if missing. It uses hand-built
MBAP/PDU bytes in Python and does not call Bharat code for framing or decoding:

- Independent Python server -> Bharat client/collector CLI (two valid JSON
  samples, signed temperature `-4.5 degC`, active/apparent power consistent).
- Independent Python client -> Bharat loopback server: FC 04 returns the 10
  expected registers; FC 06 write returns exception `0x86/0x01`; FC 03 confirms
  holding register 0 remains `2300`.

These are host loopback socket interoperability results, not native Bharat
runtime or physical device qualification.

## Host Test Commands and Results

```bash
# Existing + new tests (isolated runner; shared CMake unchanged)
bash quality/tests/host/protocols/modbus/run_host_tests.sh

# Same tests with ASan/UBSan
bash quality/tests/host/protocols/modbus/run_host_tests.sh --sanitize

# Sanitized demo
EXTRA_CFLAGS="-g -fsanitize=address,undefined -fno-omit-frame-pointer" \
  bash core/stacks/modbus/examples/energy_monitor/build.sh /tmp/modbus_san_build
/tmp/modbus_san_build/modbus_energy_demo all
```

| Check | Observed result |
|---|---|
| Existing `test_modbus` (extended for new meter units) | PASS |
| `test_energy_monitor` (conversions, signed temp, overflow, bounds, stale, counters) | PASS |
| `test_modbus_transport` (real loopback TCP, 3-byte response fragments, partial send deadline, session recovery, bounded reconnect) | PASS |
| Same tests with ASan + UBSan | PASS |
| Sanitized `modbus_energy_demo all` | PASS |
| `run_demo.sh` all 7 scenarios | PASS |
| Independent Python server -> Bharat client | PASS (2 valid samples, temp -4.5 C) |
| Independent Python client -> Bharat server | PASS (FC04 values, FC06 exception 0x01, read-only intact) |
| Freestanding compile host GCC (`-ffreestanding -fno-builtin`) | PASS |
| Freestanding compile 32-bit (`gcc -m32 -ffreestanding`) | PASS |
| ARM64 / ARM32 / RISC-V 64 / RISC-V 32 cross-compile | BLOCKED — no cross toolchains installed (`aarch64-linux-gnu-gcc`, `arm-linux-gnueabihf-gcc`, `riscv64-linux-gnu-gcc`, etc. missing) |
| `python3 tools/agents/verify.py --changed-files ...` | Layer References, Display Tiers, UI Assets, Scheduler Ownership PASS; Agent Config FAIL due to 42 pre-existing skill frontmatter issues not in this diff |
| `python3 tools/abi/syscall_abi.py --check` | PASS |
| Native Bharat runtime / QEMU Modbus run | NOT RUN |
| Physical device / plant meter qualification | NOT RUN |

### Fault-injection results (real loopback TCP sockets)

| Injected fault | First poll result | Recovery |
|---|---|---|
| Server disconnect before reply | `BH_MODBUS_ERR_TRANSPORT` | Session invalidated, bounded reconnect, second poll valid; 2 connections observed |
| Truncated response then close | `BH_MODBUS_ERR_TRANSPORT` with EOF reported | Session invalidated, reconnect, second poll valid |
| Partial response then delay past timeout | `BH_MODBUS_ERR_TIMEOUT`; socket closed | Reconnect after delay finishes, second poll valid |
| Invalid transaction ID | `BH_MODBUS_ERR_BAD_TX_ID` | Session invalidated, reconnect, second poll valid |
| Malformed MBAP protocol ID | `BH_MODBUS_ERR_BAD_PROTO_ID` | Session invalidated, reconnect, second poll valid |
| Unexpected additional response | `BH_MODBUS_ERR_BAD_FRAME` | Session invalidated, reconnect, second poll valid |
| Delayed response past timeout | `BH_MODBUS_ERR_TIMEOUT` | Session invalidated, reconnect, second poll valid |
| Server closes after every response | Valid samples with one failed/reconnected poll | Reconnect observed (`accepted_connections >= 2`) |
| Register-write attempt (FC 06) | Server exception `0x86`, code `0x01` | Holding register 0 unchanged (`2300`); read-only preserved |

## Memory and Buffer Usage

Measured with the host x86_64 C compiler (`sizeof`). The freestanding library
does not allocate on the heap.

| Object | Size (x86_64 host) | Notes |
|---|---|---|
| `bh_modbus_pdu_t` | 264 bytes | 1 function + 252 data + length/padding |
| `bh_modbus_tcp_stream_t` | 552 bytes | fixed 520-byte buffer + indices/counters/fault |
| `bh_modbus_client_t` | 640 bytes | includes one TCP stream |
| `bh_modbus_transport_t` | 48 bytes | 6 function pointers + ctx |
| `bh_energy_monitor_t` | 784 bytes | includes client + last sample + counters |
| `bh_energy_sample_t` | 48 bytes | timestamp, scaled fields, quality/flags |
| `bh_modbus_meter_sim_t` | 96 bytes | 10 input regs, 4 holding regs, bits, map |
| `bh_modbus_posix_t` (host only) | 256 bytes | socket/address/state/counters |
| `bh_modbus_meter_server_t` (host only) | 136 bytes | listener/config/stats |

Temporary stack use: `client_exchange()` uses two 260-byte ADU buffers plus
request/response PDUs and stream state; the meter server uses one 552-byte
stream plus 260-byte receive buffer and a 520-byte combined buffer only in the
extra-response fault path. The collector CLI uses no heap allocations of its
own; the host `pthread`/C runtime may allocate for thread startup in the demo.

## Known Limitations

- Real socket support is host-side POSIX only. The freestanding protocol library
  has no OS/network dependency and no native Bharat transport adapter yet.
- Native Bharat runtime and QEMU Modbus qualification were not executed.
- The simulator and physical meter are not connected; no physical device or
  plant network qualification was done.
- The host meter server accepts and serves one client connection at a time;
  it is a demonstration/test peer, not a production multi-client server.
- Clients support one outstanding Modbus request; pipelined requests are not
  implemented.
- The stream buffer capacity is a fixed 520 bytes; a transport fragment larger
  than that must be split by the caller.
- The host adapter is loopback-only by default; enabling `allow_non_loopback`
  is explicit and unauthenticated Modbus must not be exposed on external
  interfaces.
- RTU framing still expects a complete ADU from the transport; RTU inter-frame
  timing is not modelled.
- Corrupt TCP sessions are recovered by reconnect, not by heuristic byte
  resynchronisation.
- An invalid measurement quality still returns `BH_MODBUS_OK` from
  `bh_energy_monitor_poll()` with `sample.valid = false`; callers must check
  validity and quality flags.
- New host tests and the example use isolated scripts. They are not yet wired
  into the repository-wide CMake/Nirmaan test aggregation; that integration is
  intentionally left as a separate shared-build follow-up.

## Future Native Bharat Transport Adapter Requirements

A native Bharat runtime adapter is a future task and must:

1. Implement `bh_modbus_transport_t` using Bharat native mechanisms (endpoints,
   netmgr/driver interface) without importing host POSIX socket code into the
   freestanding library.
2. Provide both deadline-bounded send (`send_deadline`) and
   `session_invalidate`, or fail closed with `BH_MODBUS_ERR_SESSION_FAULT`.
3. Use monotonic Bharat time (`bh_ktime_now()` or equivalent) and never use
   spin-count waits.
4. Keep all buffers bounded and avoid dynamic allocation in the protocol path.
5. Map transport errors to `BH_MODBUS_ERR_TIMEOUT` / `TRANSPORT` and maintain
   the same reconnect/invalidate contract.
6. Be capability-mediated, fail closed, and never expose an unauthenticated
   Modbus server on external interfaces.
7. Be qualified with host/QEMU tests and on-target markers before claiming
   native runtime qualification.

## Integration Note

This change modifies only `core/stacks/modbus/**`,
`core/stacks/include/bharat/stacks/modbus/**`,
`quality/tests/host/protocols/modbus/**`, and `docs/protocols/modbus.md`.
It does not modify `core/kernel/`, `core/arch/`, `core/hal/`,
`core/personalities/`, `core/lib/bharatlibc/`, scheduler/process/VM/TLB/COW
code, the native syscall ABI, Linux benchmarks, network drivers or the existing
TCP/IP stack, shared industry pack configuration, global CI workflows,
`interface/contracts/implementation_maturity.json`, or shared CMake files.
Flipping `protocols.modbus.exists` in `delivery/packs/components.yaml` and
wiring new tests into shared CMake/Nirmaan remain separate follow-ups.
