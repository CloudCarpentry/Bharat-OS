---
title: "Modbus Protocol Library (`BH-PROTO-001` / `001B` / `001C` / `001D`)"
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

# Modbus Protocol Library (`BH-PROTO-001` / `001B` / `001C` / `001D`)

Portable, freestanding C implementation of Modbus RTU and Modbus TCP (MBAP)
framing, register maps, exception handling, a transport-independent client with
monotonic-clock timeouts, bounded TCP and RTU stream assemblers, and a
transport-independent energy-monitoring foundation usable over TCP or RTU.

- **BH-PROTO-001**: RTU/TCP framing, read-only meter simulator, client/server.
- **BH-PROTO-001B**: bounded TCP stream assembly for partial and batched frames.
- **BH-PROTO-001C**: real host POSIX TCP transport adapter, TCP session recovery
  contract, corrected meter arithmetic and units, energy-monitoring sample
  collector (CLI), loopback meter server, and a runnable fault-injection demo.
- **BH-PROTO-001D**: bounded RTU serial stream assembly (t1.5/t3.5 framing,
  CRC/length/oversize/inter-character validation, recovery, injectable clock),
  host POSIX serial transport adapter (termios, partial I/O, bounded timeouts,
  reopen/recovery), PTY-based serial meter server and serial energy demo/tests,
  TCP/RTU transport selection in the energy monitor, RTU interoperability tests
  and host benchmarks.

The freestanding protocol library remains free of OS, socket, serial-device,
network-driver and scheduler dependencies. All POSIX socket/serial code and PTY
helpers live outside it under `core/stacks/modbus/host/` and are compiled only
into host tests and examples. The portable library does not depend on Linux.

## Location

- Public headers:
  - `core/stacks/include/bharat/stacks/modbus/modbus.h`
  - `core/stacks/include/bharat/stacks/modbus/energy_monitor.h`
- Freestanding library (`bharatos_stack_modbus`):
  - `core/stacks/modbus/modbus_crc.c`
  - `core/stacks/modbus/modbus_frame.c`
  - `core/stacks/modbus/modbus_stream.c`
  - `core/stacks/modbus/modbus_rtu_stream.c` — bounded RTU stream assembler
  - `core/stacks/modbus/modbus_server.c`
  - `core/stacks/modbus/modbus_client.c`
  - `core/stacks/modbus/energy_monitor.c`
- Host-only POSIX components (not in the freestanding library):
  - `core/stacks/modbus/host/modbus_tcp_posix.{h,c}` — TCP transport adapter and loopback listener
  - `core/stacks/modbus/host/modbus_meter_server_posix.{h,c}` — loopback read-only meter server with fault injection
  - `core/stacks/modbus/host/modbus_serial_posix.{h,c}` — POSIX serial transport adapter and PTY helper
  - `core/stacks/modbus/host/modbus_meter_serial_server_posix.{h,c}` — PTY RTU read-only meter server with fault injection
- Host tests:
  - `quality/tests/host/protocols/modbus/test_modbus.c` (existing, extended)
  - `quality/tests/host/protocols/modbus/test_energy_monitor.c`
  - `quality/tests/host/protocols/modbus/test_modbus_transport.c`
  - `quality/tests/host/protocols/modbus/test_modbus_rtu.c` — deterministic RTU stream/client tests
  - `quality/tests/host/protocols/modbus/test_modbus_serial.c` — real PTY serial tests
  - `quality/tests/host/protocols/modbus/run_host_tests.sh`
- Example / demonstration:
  - `core/stacks/modbus/examples/energy_monitor/modbus_energy_monitor.c` — collector CLI (TCP/RTU)
  - `core/stacks/modbus/examples/energy_monitor/modbus_energy_demo.c` — TCP fault-injection demo and `serve` mode
  - `core/stacks/modbus/examples/energy_monitor/modbus_serial_demo.c` — PTY serial meter demo and serial `serve` mode
  - `core/stacks/modbus/examples/energy_monitor/bench_modbus.c` — host latency/CPU/memory benchmark
  - `core/stacks/modbus/examples/energy_monitor/build.sh`, `run_demo.sh`, `run_serial_demo.sh`, `test_interop.py`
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
| Bounded RTU stream assembly (t1.5/t3.5, CRC, oversize, recovery) | Implemented and host-tested | `modbus_rtu_stream.c`, deterministic `test_modbus_rtu` |
| Host POSIX serial transport + PTY meter server | Implemented and host-tested (PTY only) | `modbus_serial_posix.{h,c}`, `modbus_meter_serial_server_posix.{h,c}`, `test_modbus_serial` |
| Energy monitoring over TCP or RTU | Implemented and host-tested | `bh_energy_monitor_init_ex`, TCP regression + PTY RTU tests |
| Independent RTU interoperability | Verified on host PTY | Python stdlib RTU server/client with hand-built CRC-16 frames |
| Native Bharat runtime qualification | NOT RUN | No kernel/UART/driver/netstack transport adapter; no QEMU/on-target Modbus run |
| Physical RS-485 device qualification | NOT RUN | No RS-485 transceiver, direction control or physical meter tested |
| Industry pack qualification | Blocked | `delivery/packs/components.yaml` context only; pack qualification is separate |

Three qualification levels are deliberately kept separate:

1. **Host transport interoperability** — verified on Linux loopback TCP
   sockets and on Linux pseudo-terminals (PTY byte streams), Bharat-to-Bharat
   and independent Python client/server, with hand-built RTU CRC-16 frames.
   **PTY testing does not validate RS-485 electrical behaviour or hardware
   half-duplex direction control.**
2. **Native Bharat runtime qualification** — NOT RUN. The host POSIX adapters
   are not the Bharat runtime transports.
3. **Physical device qualification** — NOT RUN. No real meter, RS-485
   transceiver, bias/termination or serial/TCP plant hardware was used.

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

## Modbus RTU Stream Assembly and Serial Transport (`BH-PROTO-001D`)

### Timing rules and serial configurations

The portable stream uses the Modbus Serial Line specification rules:

- For `baud_rate > 19200`: fixed `t1.5 = 750 us`, `t3.5 = 1750 us`.
- For `baud_rate <= 19200`: `char_bits = 1 start + 8 data + parity (0/1) + stop bits (1/2)`;
  `t1.5 = ceil(1.5e9 * char_bits / baud)` ns and `t3.5 = ceil(3.5e9 * char_bits / baud)` ns.
- Validated ranges: baud `1..10000000`, parity `none|odd|even`, stop bits `1|2`.
  Invalid configurations return `BH_MODBUS_ERR_INVALID_ARG` (fail closed).

| Configuration | `char_bits` | `t1.5` | `t3.5` |
|---|---|---|---|
| 9600 8N1 | 10 | 1562500 ns | 3645834 ns |
| 9600 8E2 | 12 | 1875000 ns | 4375000 ns |
| 19200 8O1 | 11 | 859375 ns | 2005209 ns |
| 115200 8N1 | 10 | 750000 ns (fixed) | 1750000 ns (fixed) |
| 10000000 8E2 | 12 | 750000 ns (fixed) | 1750000 ns (fixed) |

### Portable RTU stream assembler

![RTU stream data flow](modbus-tcp-stream-assembler.svg)

```mermaid
flowchart LR
    B["Serial transport fragments<br/>1..N bytes per recv"] --> F["bh_modbus_rtu_stream_feed()<br/>gap check + bounded 256-byte buffer"]
    F -->|"gap > t1.5, < t3.5"| T["Reject partial (BAD_FRAME)<br/>timing_errors++"]
    F -->|"exceeds 256 bytes"| O["Reject oversize (BAD_LENGTH)<br/>discard until t3.5 silence"]
    F --> A["bh_modbus_rtu_stream_advance()<br/>silence >= t3.5"]
    A --> D["bh_modbus_rtu_decode()<br/>CRC-16 + length validation"]
    D --> E["Bounded event queue (4)<br/>OK or error event"]
    E --> N["bh_modbus_rtu_stream_next()"]
```

The assembler is transport-independent and uses only an injected monotonic
clock (`now_ns` passed to `feed`/`advance`):

- `bh_modbus_rtu_stream_init/reset`: clear buffered bytes, events and counters.
- `bh_modbus_rtu_stream_feed(stream, data, len, now_ns)`: append bytes. A gap
  `> t1.5` (and `< t3.5`) between characters rejects the partial frame with
  `BH_MODBUS_ERR_BAD_FRAME` (`timing_errors`). A gap `>= t3.5` finalizes the
  previous frame before starting a new one, so back-to-back frames work. More
  than 256 bytes rejects the frame as oversized (`oversized_errors`) and ignores
  bytes until the next `t3.5` silent interval.
- `bh_modbus_rtu_stream_advance(stream, now_ns)`: finalize at `t3.5` silence.
  Runs `bh_modbus_rtu_decode()`: length < 4 or > 256 -> `BAD_LENGTH`,
  bad CRC -> `BAD_CRC`, otherwise `BH_MODBUS_OK` with unit and PDU.
- `bh_modbus_rtu_stream_next`: pops one event from a fixed 4-entry queue. When
  full, new events are dropped and counted (`events_dropped`).
- Errors are queued as events, not latched: noise, truncated, CRC or timing
  errors do not block later valid frames on the same line.
- Clock regression (`now_ns < last_byte_ns`) is counted (`clock_errors`) and does
  not finalize frames; elapsed arithmetic never wraps.
- Fixed storage only: 256-byte frame buffer and 4 event slots. No dynamic
  allocation, no busy-wait, no spin loops.

### Client integration and backward compatibility

`bh_modbus_client_init_ex(client, mode, transport, timeout_ns, rtu_config)`
selects the bounded RTU stream path when `mode == RTU` and `rtu_config != NULL`.
`bh_modbus_client_init()` and `rtu_config == NULL` keep the legacy RTU behavior
(one complete ADU per `recv`) for existing callers; TCP ignores `rtu_config`.
The stream client waits on the serial transport bounded by both the transaction
deadline and the frame's `last_byte + t3.5` deadline, then finalizes the frame
via `advance()`. Per-exchange stale partial bytes/events are discarded without
clearing statistics; RTU line errors return the rejection status and the next
request recovers on the same open line.

### Host POSIX serial transport (`core/stacks/modbus/host/modbus_serial_posix.{h,c}`)

- Opens the device non-blocking (`O_RDWR | O_NOCTTY | O_NONBLOCK`), configures
  raw 8-bit termios with configured parity (`PARENB`/`PARODD`), stop bits
  (`CSTOPB`), no flow control, `VMIN=0`, `VTIME=0`, and standard baud rates
  (`1200` through `4000000` where supported by the host). Unsupported rates fail
  closed with `BH_MODBUS_SERIAL_ERR_BAUD_UNSUPPORTED`.
- Partial writes loop with `poll(POLLOUT)` and partial reads loop with
  `poll(POLLIN)`, both bounded by the transaction deadline and handling `EINTR`.
- Send timeout closes the descriptor (line state ambiguous); the next request
  reopens with bounded `max_open_attempts` and `reopen_delay_ns`.
- Receive timeout (normal between RTU frames) keeps the port open so the next
  poll continues on the same line; it increments `receive_timeouts`.
- EOF/disconnect closes the descriptor, sets `eof`, and reports
  `BH_MODBUS_SERIAL_ERR_EOF`/`DISCONNECTED`.
- `session_invalidate` closes the descriptor; next send/recv reopens with
  bounded attempts. `close()` is idempotent and leaves counters readable.
- `bh_modbus_serial_posix_open_pty()` creates a PTY pair for tests/demos.
- **Limits**: PTY testing validates framing, byte-stream fragmentation, timing
  logic and error/recovery paths only. It does NOT validate RS-485 electrical
  behaviour (A/B levels, biasing, termination, common-mode range, isolation) or
  half-duplex hardware direction control (RTS/DE).

### PTY serial meter server

`bh_modbus_meter_serial_server_t` owns a PTY master, feeds received bytes into
the portable `bh_modbus_rtu_stream_t`, validates CRC/timing, and serves the
existing read-only meter register map via `bh_modbus_server_handle_pdu()` and
`bh_modbus_rtu_encode()`. Requests for other unit IDs are ignored. Fault
injection (applied once at `fault_at_request`): `DROP`, `BAD_CRC`, `TRUNCATE`,
`BAD_UNIT`, `DELAY`, `CHUNKED` (split response writes). The simulator stays
read-only; FC 05/06/15/16 return exception `0x01`.

### Energy monitor transport selection

`bh_energy_monitor_init_ex(monitor, config, transport_kind, rtu_config, transport)`
adds `BH_ENERGY_TRANSPORT_TCP` (default) and `BH_ENERGY_TRANSPORT_RTU`.
`bh_energy_monitor_init()` remains the unchanged TCP entry point, and
`bh_energy_monitor_config_t` layout is unchanged so existing TCP callers stay
binary/source compatible. For RTU, `rtu_config` is required and the monitor
client uses the bounded RTU stream path. Register map, scaling, validation,
stale detection and quality flags are shared across both transports. Default
stale timeout (`3 x poll_interval_ns`) is computed with saturation to avoid
`uint64_t` overflow; backward monotonic clock observations increment
`monitor.clock_errors` and elapsed time clamps to zero.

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

## Energy Monitoring Foundation (`BH-PROTO-001C` / `001D`)

`energy_monitor.h/.c` is transport-independent. `bh_energy_monitor_init()`
(TCP) and `bh_energy_monitor_init_ex()` (TCP or RTU) take any
`bh_modbus_transport_t`; polling, validation, stale handling and counters do not
know about sockets, serial devices or POSIX.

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

# Same collector over Modbus RTU on a serial device / PTY slave
core/stacks/modbus/examples/energy_monitor/build/modbus_energy_monitor \
  --transport rtu --device /dev/pts/N --baud 9600 --parity none \
  --stop-bits 1 --unit 1 --count 3 --interval-ms 1000 \
  --timeout-ms 500 --stale-ms 3000 --reconnect 2 --format csv
```

Options: `--host`, `--port`, `--unit`, `--interval-ms`, `--count` (0 until
signal), `--timeout-ms`, `--stale-ms`, `--reconnect`, `--retry-ms`,
`--format json|csv`, `--transport tcp|rtu`, `--device PATH`, `--baud RATE`,
`--parity none|odd|even`, `--stop-bits 1|2`, `--help`. Exit code: `0` all
samples valid, `1` at least one failure/invalid sample, `2` usage/transport-init
error.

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

# PTY serial energy meter demonstration (JSON or CSV)
bash core/stacks/modbus/examples/energy_monitor/run_serial_demo.sh
bash core/stacks/modbus/examples/energy_monitor/run_serial_demo.sh --format csv

# Host benchmark (latency, idle-wait CPU, recovery, struct sizes)
core/stacks/modbus/examples/energy_monitor/build/bench_modbus --iterations 50

# Independent Python stdlib interoperability tests (TCP + RTU over PTY)
python3 core/stacks/modbus/examples/energy_monitor/test_interop.py
```

`test_interop.py` builds the example binaries if missing. It uses hand-built
MBAP/PDU bytes in Python and does not call Bharat code for framing or decoding:

- Independent Python server -> Bharat client/collector CLI (two valid JSON
  samples, signed temperature `-4.5 degC`, active/apparent power consistent).
- Independent Python client -> Bharat loopback server: FC 04 returns the 10
  expected registers; FC 06 write returns exception `0x86/0x01`; FC 03 confirms
  holding register 0 remains `2300`.

RTU interoperability uses only the Python standard library and a real
pseudo-terminal (`pty.openpty()`):

- Independent Python RTU server -> Bharat RTU collector CLI (`--transport rtu
  --device <PTY slave>`): two valid JSON samples with CRC-16 validated frames,
  signed temperature `-4.5 degC`.
- Independent Python RTU client (hand-built CRC-16 frames on the PTY slave) ->
  Bharat serial `modbus_serial_demo serve`: FC 04 returns the 10 expected
  registers; FC 06 returns exception `0x86/0x01`; FC 03 confirms holding
  register 0 remains `2300`.

These are host loopback socket/PTY interoperability results, not native Bharat
runtime or physical device/RS-485 qualification.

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
| `test_energy_monitor` (conversions, signed temp, overflow, bounds, stale, clock regression, counters) | PASS |
| `test_modbus_transport` (real loopback TCP, 3-byte response fragments, partial send deadline, session recovery, bounded reconnect) | PASS |
| `test_modbus_rtu` (timing rules, byte-by-byte partial, back-to-back, invalid CRC, wrong unit, truncated, oversized+discard, inter-char timing, timeout, recovery, clock edge cases, queue bound, RTU energy monitor) | PASS |
| `test_modbus_serial` (real PTY byte stream, 8E2 115200, 9600 8N1, chunked writes, bad CRC, truncated, wrong unit, dropped reply timeout, delayed reply timeout, stale, reopen, unsupported baud) | PASS |
| Same 5 suites with ASan + UBSan (`--sanitize`) | PASS |
| `run_demo.sh` (7 TCP scenarios) | PASS |
| `run_serial_demo.sh` (PTY RTU: valid, timeout failure, stale, recovery; JSON and CSV) | PASS |
| Independent Python server -> Bharat client (TCP) | PASS (2 valid samples, temp -4.5 C) |
| Independent Python client -> Bharat server (TCP) | PASS (FC04 values, FC06 exception 0x01, read-only intact) |
| Independent Python RTU server (PTY) -> Bharat RTU collector CLI | PASS (CRC-16, 2 valid samples, temp -4.5 C) |
| Independent Python RTU client (PTY) -> Bharat serial server | PASS (CRC-16 FC04, FC06 exception 0x01, FC03 2300 intact) |
| Freestanding compile host GCC (`-ffreestanding -fno-builtin -Os -Wall -Wextra -Werror`) | PASS (all 7 library modules) |
| Freestanding compile 32-bit (`gcc -m32 -ffreestanding`) | PASS (all 7 library modules) |
| ARM64 / ARM32 / RISC-V 64 / RISC-V 32 cross-compile | NOT RUN / BLOCKED — no cross toolchains installed (`aarch64-linux-gnu-gcc`, `arm-linux-gnueabihf-gcc`, `riscv64-linux-gnu-gcc`, `riscv32-unknown-elf-gcc`, `clang` missing) |
| `python3 tools/agents/verify.py --changed-files <changed files>` | Layer References, Display Tiers, UI Assets, Scheduler Ownership PASS; Agent Config FAIL due to 42 pre-existing skill frontmatter issues not in this diff; Syscall ABI SKIPPED (no ABI changes) |
| `python3 tools/abi/syscall_abi.py --check` | PASS (no syscall/ABI changes) |
| Native Bharat runtime / QEMU Modbus run | NOT RUN |
| Physical RS-485 / meter qualification | NOT RUN |

### PTY and TCP fault-injection results (`BH-PROTO-001D`)

| Injected serial fault (PTY) | First poll result | Recovery on same open line |
|---|---|---|
| Bad CRC | `BH_MODBUS_ERR_BAD_CRC` | Second poll valid, no reopen |
| Truncated frame (>= 4 bytes, finalized at t3.5) | `BH_MODBUS_ERR_BAD_CRC` | Second poll valid |
| Truncated frame (< 4 bytes, deterministic stream test) | `BH_MODBUS_ERR_BAD_LENGTH` | Subsequent frame accepted |
| Wrong unit ID in reply | `BH_MODBUS_ERR_BAD_UNIT_ID` | Second poll valid |
| Request ignored (wrong unit / dropped reply) | `BH_MODBUS_ERR_TIMEOUT`; port stays open | Second poll valid |
| Delayed reply past deadline | `BH_MODBUS_ERR_TIMEOUT` | Second poll valid after delay drains |
| Oversized request (> 256 bytes) | Stream rejects as `BAD_LENGTH`, discards until t3.5 | Valid frame after silence accepted |
| Inter-character gap > t1.5 | `BH_MODBUS_ERR_BAD_FRAME`, timing error counted | Valid frame after silence accepted |
| Chunked reply with gaps < t1.5 | Reassembled into one valid frame | — |

### Host benchmark results (`bench_modbus --iterations 50`, x86_64 Linux host)

| Measurement | Result | Notes |
|---|---|---|
| RTU over PTY, 9600 8N1 | 50/50 success, 0 timeout; mean 8852 us, p95 9026 us, max 12009 us | `t3.5 = 3.65 ms`; PTY does not emulate wire time (theoretical 33-byte frame time at 9600 baud = 34.4 ms) |
| RTU over PTY, 115200 8N1 | 50/50 success, 0 timeout; mean 4723 us, p95 5615 us, max 6479 us | fixed `t3.5 = 1.75 ms`; theoretical wire time 2.86 ms |
| TCP loopback (127.0.0.1) | 50/50 success, 0 timeout; mean 92 us, p95 134 us, max 147 us | one persistent connection |
| RTU idle wait (dropped reply, 100 ms deadline) | wait 101.3 ms, process CPU 0 us (< clock resolution; < 0.1% utilization) | client blocks in `poll()`; no busy-wait |
| TCP idle wait (100 ms delayed reply) | wait 101.6 ms, process CPU 0 us (< clock resolution; < 0.1% utilization) | client blocks in `poll()` |
| RTU recovery after dropped reply (20 ms timeout) | timeout then success; total recovery latency 25 ms | same open serial line |
| Success/timeout counts | RTU 50 successes/0 timeouts per rate; TCP 50/0; recovery scenario 1 expected timeout | — |

Software overhead cannot be separated from PTY scheduling noise at microsecond
precision, but is far below the theoretical serial wire time. On a real
9600-baud line the 34.4 ms wire time dominates; the PTY result shows only
`t3.5` timer wait plus software overhead. RTU and TCP numbers are therefore
**not** a like-for-like wire-speed comparison.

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
| `bh_modbus_rtu_stream_t` | 1488 bytes | 256-byte frame buffer + 4 events x 272 bytes + timing/counters |
| `bh_modbus_rtu_event_t` | 272 bytes | status + unit + decoded PDU |
| `bh_modbus_client_t` | 2144 bytes | includes TCP stream and RTU stream/config |
| `bh_modbus_transport_t` | 48 bytes | 6 function pointers + ctx |
| `bh_energy_monitor_t` | 2304 bytes | includes client + last sample + counters |
| `bh_energy_sample_t` | 48 bytes | timestamp, scaled fields, quality/flags |
| `bh_modbus_meter_sim_t` | 96 bytes | 10 input regs, 4 holding regs, bits, map |
| `bh_modbus_posix_t` (host only) | 256 bytes | socket/address/state/counters |
| `bh_modbus_meter_server_t` (host only) | 136 bytes | listener/config/stats |
| `bh_modbus_serial_posix_t` (host only) | 384 bytes | fd/path/config/counters |
| `bh_modbus_serial_meter_server_t` (host only) | 1888 bytes | PTY fd/path/stream/config/stats |

Maximum RTU frame-buffer memory: 256 bytes (`BH_MODBUS_RTU_MAX_ADU`) per
stream; the stream event queue is bounded at `4 x sizeof(bh_modbus_rtu_event_t)`.
The portable library allocates nothing on the heap.

Code size (`cc -Os -ffreestanding -fno-builtin`, x86_64 host, `size` text bytes):

| Module | Text bytes |
|---|---|
| `modbus_crc.o` | 147 |
| `modbus_frame.o` | 903 |
| `modbus_stream.o` | 772 |
| `modbus_rtu_stream.o` | 1782 |
| `modbus_server.o` | 1322 |
| `modbus_client.o` | 2511 |
| `energy_monitor.o` | 1463 |
| **Total freestanding library** | **8900** |

Temporary stack use: `client_exchange()` uses two 260-byte ADU buffers plus
request/response PDUs and stream state; the RTU path adds no heap use. The
meter server uses one stream plus 256-byte receive buffer. The collector CLI
uses no heap allocations of its own; the host demo CLI/benchmark use `pthread`
and the benchmark uses `calloc` for its latency sample array.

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
- The legacy `bh_modbus_client_init()` RTU path still expects one complete ADU
  per `recv`; RTU framing/timing requires `bh_modbus_client_init_ex()` or
  `bh_energy_monitor_init_ex()` with an RTU config.
- The RTU stream event queue is fixed at 4 entries; extreme bursts of invalid
  frames can drop events (`events_dropped` counter), while the frame buffer is
  bounded at 256 bytes.
- RTU frame timing uses the software monotonic clock; with coarse timer
  resolution a `t3.5` wait may complete slightly late, and byte arrival gaps
  caused by host scheduling can be classified as inter-character timing errors.
- A truncated RTU frame of 4 or more bytes has no declared length field and is
  detected as a CRC error; frames shorter than 4 bytes are `BAD_LENGTH`.
- Modbus RTU assumes single-master serial operation and serial-line error/timeout
  recovery per transaction; multi-master or collision behaviour is not modelled.
- PTY testing does not validate RS-485 electrical behaviour (A/B levels,
  biasing, termination, common-mode range, isolation) or half-duplex hardware
  direction control (RTS/DE). Those require physical hardware qualification.
- No UART kernel driver or native Bharat serial transport exists; only the host
  POSIX serial adapter is implemented.
- Corrupt TCP sessions are recovered by reconnect, not by heuristic byte
  resynchronisation.
- An invalid measurement quality still returns `BH_MODBUS_OK` from
  `bh_energy_monitor_poll()` with `sample.valid = false`; callers must check
  validity and quality flags.
- New host tests and the example use isolated scripts. They are not yet wired
  into the repository-wide CMake/Nirmaan test aggregation; that integration is
  intentionally left as a separate shared-build follow-up.

## Native Bharat IPC Transport Adapter (BH-ENERGY-001A)

BH-ENERGY-001A adds a native Bharat transport for an ARM64 QEMU industrial
energy-monitoring demo. `arm64_energy_monitor_headless` runs a meter simulator
and a logger as separate native processes under `rt-supervisor`. They exchange
the same encoded Modbus RTU ADUs that a serial link would carry, but the bytes
travel over IPC. The demo uses `bh_modbus_transport_t`,
`bh_modbus_meter_sim_t`, `bh_modbus_server_handle_pdu`, the portable RTU client
and `bh_energy_monitor_*`; it does not duplicate the Modbus implementation.

- Native transport: `core/lib/energy/energy_native_transport.c`
- Link contract: `core/lib/include/energy_link.h`
- Bounded history: `core/lib/include/energy_log.h`
- Meter simulator: `experience/apps/energy_meter_simulator/`
- Logger: `experience/apps/energy_logger/`
- Supervisor wiring: `core/services/core/rt-supervisor/rt_energy.c`
- Target: `delivery/targets/qemu/arm64_energy_monitor_headless.yaml`
- Architecture and full evidence:
  [Native Energy Monitoring Service](../architecture/services/energy-monitoring.md)

Each IPC message carries one encoded RTU ADU (at most 56 Modbus bytes in the
64-byte RTOS payload). `rt-supervisor` gives the logger endpoint `SEND` to the
meter and endpoint `RECEIVE` for replies; the meter gets the opposite halves.
Both programs check the kernel-authenticated sender pid. The logger's
receive-only capability cannot send. Timeouts use monotonic kernel time, and
the logger sleeps between polls. A control message selects normal, bad-CRC or
dropped-reply behaviour for the next transaction.

This is simulated hardware, not RS-485. QEMU TCG observed 16–19 ms for a
transaction, 379–399 ms for a dropped-reply timeout (200 ms configured
deadline), 7–11 ms recovery, 0.40 % idle host CPU and all 28 boot-contract
markers. The
logger is 38,376 bytes; the simulator 17,160 bytes; linked Modbus plus monitor
text is 16,308 bytes and 8,312 bytes respectively. ARM32 and RISC-V 32 MPU
images need position-independent native images and were not tested; RISC-V 64
and x86_64 MMU-Lite targets exist but the energy demo was not built or run for
them. Physical RS-485, a real UART driver and a physical meter remain NOT RUN.

## Remaining Native Serial Transport Requirements (Physical Hardware)

A physical native serial adapter is still a future task. It must:

1. Implement `bh_modbus_transport_t` using Bharat native mechanisms (endpoints,
   netmgr/driver interface, UART/serial driver contracts) without importing host
   POSIX socket/serial code into the freestanding library.
2. Provide both deadline-bounded send (`send_deadline`) and
   `session_invalidate`, or fail closed with `BH_MODBUS_ERR_SESSION_FAULT`.
3. Use monotonic Bharat time (`bh_ktime_now()` or equivalent) with enough
   resolution to measure `t1.5`/`t3.5` character timing, and never use
   spin-count waits.
4. Keep all buffers bounded and avoid dynamic allocation in the protocol path.
5. Map transport errors to `BH_MODBUS_ERR_TIMEOUT` / `TRANSPORT` and maintain
   the same reconnect/invalidate contract.
6. Be capability-mediated, fail closed, and never expose an unauthenticated
   Modbus server on external interfaces.
7. Drive the portable `bh_modbus_rtu_stream_t` with serial RX callbacks and
   monotonic timestamps; do not duplicate RTU framing in a driver.
8. For RS-485 half-duplex, provide an explicit transmit-enable/direction
   control mechanism in the driver and configuration; direction switching must
   be complete before/after the frame per transceiver timing requirements.
9. Be qualified with host/QEMU tests and on-target markers before claiming
   native runtime qualification.

## Physical RS-485 Hardware Verification Requirements

Before any physical RS-485 claim, verify on real hardware:

1. Transceiver A/B differential levels, biasing, termination and common-mode
   range for the chosen baud rate and cable length.
2. Half-duplex direction control (RTS/DE/RE) timing so the first and last
   character are not corrupted; driver turnaround delay between request and
   response.
3. `t1.5`/`t3.5` timing with the actual UART FIFO, interrupt latency and driver
   buffering; confirm that USB-serial/FTDI latency or buffering does not merge
   or split frames incorrectly.
4. Framing/parity/stop-bit generation for each supported serial configuration
   (for example 9600 8N1 and 19200 8E2) and behaviour on parity/framing errors.
5. Electromagnetic compatibility and isolation on the target installation.
6. Physical meter interoperability (read-only FC 04, exceptions, timeout and
   recovery after cable disconnect/reconnect) with recorded evidence.
7. No claim of RS-485 qualification from PTY tests. Record PTY, host loopback,
   native runtime/QEMU and physical hardware evidence separately.

## Integration Note

This change modifies only `core/stacks/modbus/**`,
`core/stacks/include/bharat/stacks/modbus/**`,
`quality/tests/host/protocols/modbus/**`, and `docs/protocols/modbus.md`.
It does not modify `core/kernel/`, `core/arch/`, `core/hal/`,
`core/personalities/`, `core/lib/bharatlibc/`, scheduler/process/VM/TLB/COW
code, the native syscall ABI, Linux benchmarks, network drivers, UART drivers
or the existing TCP/IP stack, shared industry pack configuration, global CI
workflows, `interface/contracts/implementation_maturity.json`, or shared CMake
files outside the two source lists updated to add `modbus_rtu_stream.c`:
`core/stacks/modbus/CMakeLists.txt` (library) and the existing `test_modbus`
target in `quality/tests/host/CMakeLists.txt` (required so the shared host
test build links the new portable source).
Flipping `protocols.modbus.exists` in `delivery/packs/components.yaml` and
wiring new tests into shared CMake/Nirmaan remain separate follow-ups.
