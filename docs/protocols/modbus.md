---
title: "Modbus Protocol Library (`BH-PROTO-001` / `BH-PROTO-001B`)"
status: Draft
owner: Documentation Working Group
last_updated: 2026-12-28
tags:
  - docs
  - protocols
  - modbus
  - industrial
see_also:
  - README.md
---

# Modbus Protocol Library (`BH-PROTO-001` / `BH-PROTO-001B`)

Portable, freestanding C implementation of Modbus RTU and Modbus TCP (MBAP)
framing, register maps, exception handling, a transport-independent client with
monotonic-clock timeouts, and a bounded Modbus TCP stream assembler.

`BH-PROTO-001B` hardens the TCP transport boundary: real TCP transports can
deliver a partial MBAP header, split the function code and payload across
reads, or deliver several complete frames in one read. The existing client
previously required each `recv` callback to return one complete Modbus frame.
The new stream assembler closes that gap without a second Modbus stack, without
dynamic allocation, and without kernel, driver, network or scheduler
dependencies.

## Location

- Public header: `core/stacks/include/bharat/stacks/modbus/modbus.h`
- Library: `core/stacks/modbus/` (`bharatos_stack_modbus`)
  - `modbus_crc.c`, `modbus_frame.c`, `modbus_stream.c`,
    `modbus_server.c`, `modbus_client.c`
- Host tests: `quality/tests/host/protocols/modbus/test_modbus.c`
  (`host_test_modbus`)
- Design diagram: [`modbus-tcp-stream-assembler.svg`](modbus-tcp-stream-assembler.svg)

## Status

| Capability | Status | Evidence or gap |
|---|---|---|
| Modbus TCP frame encoding and decoding | Implemented | Host tests: `test_tcp_mbap_and_malformed` |
| Read coils and registers | Implemented | Host tests: `test_client_end_to_end` (RTU and TCP) |
| Simulated power meter | Implemented | `bh_modbus_meter_sim_init()`, host tests |
| Transport-independent client | Implemented | `bh_modbus_transport_t`, complete-frame and fragmented TCP loopback tests |
| Basic timeout and malformed-packet tests | Implemented | Host tests: monotonic-clock timeout, drops, bad CRC/tx/unit/proto/length |
| Fragmented TCP stream handling | Implemented and host-tested | `bh_modbus_tcp_stream_*`; TCP client reads a 25-byte meter response as five 5-byte fragments |
| Multiple frames received together | Implemented and host-tested | Stream test feeds two complete ADUs in one buffer and drains both |
| Real transport interoperability | Not established by a real socket test | Host loopback transport only; no POSIX socket or driver transport is added here |
| Native Bharat runtime qualification | Pending | No QEMU or on-target Modbus run is part of this change |
| Industry pack qualification | Blocked | `delivery/packs/components.yaml` context only; pack qualification is a separate change |

## Engineering Guarantees

- **Zero dynamic allocation**: callers supply register maps, buffers, client
  state and stream state.
- **Freestanding / portable**: `<stdint.h>`, `<stdbool.h>`, `<stddef.h>` only;
  32-bit and 64-bit safe; explicit big-endian payload and little-endian RTU
  CRC-16 helpers.
- **Fail closed**: strict bounds and overflow checks (`start + qty`), exact MBAP
  `length` matching, `protocol_id == 0`, CRC-16 validation, and unit/transaction
  ID matching.
- **Monotonic deadlines**: timeouts use injected `now_ns(ctx)` (never spin-count
  loops).
- **Bounded buffers**: the TCP stream assembler has a fixed internal buffer of
  `BH_MODBUS_TCP_STREAM_BUF_CAP` (520 bytes = two maximum-size TCP ADUs). It
  never allocates and never grows.
- **Read-only default demo**: `bh_modbus_meter_sim_init()` simulates a
  power/environment meter with `read_only = true`, returning Modbus exception
  `0x01` (`ILLEGAL_FUNCTION`) on write attempts.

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

- `length` counts `unit + function + PDU data`. Minimum is `2` (unit + function,
  total ADU `8` bytes). Maximum is `254` (total ADU `260` bytes:
  `BH_MODBUS_TCP_MAX_ADU`).
- `transaction_id` is echoed by the server and checked by the client.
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

```mermaid
sequenceDiagram
    participant C as Modbus TCP client
    participant L as TCP loopback transport
    participant S as Bounded stream assembler
    participant M as Meter simulator
    C->>L: send FC 04 request (unit 1, 8 input regs)
    L->>M: decode request, handle PDU
    M-->>L: 8 input registers (V, I, P, PF, freq, temp, status, energy)
    L-->>S: fragment 1 (5 bytes: partial MBAP header)
    S-->>C: BH_MODBUS_NEED_MORE
    L-->>S: fragment 2 (5 bytes)
    S-->>C: BH_MODBUS_NEED_MORE
    L-->>S: fragment 3 (5 bytes)
    S-->>C: BH_MODBUS_NEED_MORE
    L-->>S: fragment 4 (5 bytes)
    S-->>C: BH_MODBUS_NEED_MORE
    L-->>S: fragment 5 (complete 25-byte ADU)
    S->>S: bh_modbus_tcp_decode() validates MBAP + length
    S-->>C: BH_MODBUS_OK + header + PDU
    C-->>M: caller reads V_dV, I_mA, P_W, PF, freq, temp
```

### Stream state

```c
typedef struct {
    uint8_t  buf[BH_MODBUS_TCP_STREAM_BUF_CAP]; /* fixed 520 bytes */
    size_t   head;                 /* first unconsumed byte */
    size_t   tail;                 /* byte after last buffered byte */
    uint32_t frames_emitted;       /* valid frames returned */
    uint32_t frames_rejected;      /* latched framing faults */
    bh_modbus_status_t fault;      /* BH_MODBUS_OK or latched error */
} bh_modbus_tcp_stream_t;
```

All state is caller-owned. The stream uses `head` and `tail` indexes instead of
shifting the buffer for every byte or every frame. Compaction runs at most once
per `feed` call, and only when the free space at the end is too small.

### API contract

| Function | Behaviour |
|---|---|
| `bh_modbus_tcp_stream_init(stream)` | Clears buffer, counters and fault. Returns `BH_MODBUS_ERR_INVALID_ARG` on `NULL`. |
| `bh_modbus_tcp_stream_reset(stream)` | Re-initialises the stream. This is the explicit recovery path after a latched fault. |
| `bh_modbus_tcp_stream_feed(stream, data, len)` | Appends `len` bytes without consuming any buffered bytes. `len == 0` is a no-op. If the fragment does not fit, returns `BH_MODBUS_ERR_BUFFER_TOO_SMALL` and leaves the stream unchanged: drain frames with `next` first or pass a smaller fragment. If faulted, returns `BH_MODBUS_ERR_STREAM_FAULT`. |
| `bh_modbus_tcp_stream_next(stream, hdr, pdu)` | Returns `BH_MODBUS_OK` with one decoded frame and consumes it. Returns `BH_MODBUS_NEED_MORE` while fewer than 6 MBAP prefix bytes are buffered, or while the declared frame is incomplete. Validates `protocol_id == 0` and `2 <= length <= 254` as soon as 6 bytes are buffered, before the rest of the payload arrives. Reuses `bh_modbus_tcp_decode()` to validate and decode the complete ADU. |

### Rejection and recovery contract

- `protocol_id != 0` → `BH_MODBUS_ERR_BAD_PROTO_ID`, latched immediately after
  6 header bytes. No payload wait.
- `length < 2` or `6 + length > 260` → `BH_MODBUS_ERR_BAD_LENGTH`, latched
  immediately after 6 header bytes. This rejects zero, one-byte, oversized and
  impossible (`0xFFFF`) declared lengths before allocation of a frame.
- A decode failure on a complete candidate frame latches the decoder error.
- On any latch, buffered bytes are discarded, `frames_rejected` increments, and
  both `feed` and `next` return `BH_MODBUS_ERR_STREAM_FAULT` until
  `bh_modbus_tcp_stream_reset()` is called. The assembler does not guess a
  resynchronisation point in a corrupt byte stream.
- Incomplete data is never counted as a frame and never causes a fault.

### Complexity and bounds

- `feed`: `O(len)` copy; at most one `O(buffered)` compaction per call.
- `next`: `O(frame length)` to decode one admitted frame.
- Memory: fixed `520` bytes inside `bh_modbus_tcp_stream_t`; no heap, no stack
  scratch buffers larger than caller-owned objects.
- Dependencies: only the existing Modbus framing code and `<stdint.h>`,
  `<stdbool.h>`, `<stddef.h>`. No OS, socket, driver, HAL or scheduler calls.

### Integration with the existing client

`bh_modbus_client_t` embeds one `bh_modbus_tcp_stream_t`. For TCP mode,
`client_exchange()` resets the stream at the start of each request/response
exchange, then loops:

1. `transport.recv(ctx, ..., deadline_ns)` for the next fragment.
2. `bh_modbus_tcp_stream_feed()` with the received bytes.
3. `bh_modbus_tcp_stream_next()` until it returns `BH_MODBUS_OK`.

Complete-frame transports keep working unchanged: one `recv` supplies one
complete frame and the loop ends on the first `next`. The RTU path is unchanged
and still expects one complete RTU ADU per `recv`. Because the client allows one
outstanding request, the per-exchange reset discards any stale trailing bytes
from an earlier response. A framing fault from the assembler (for example
`BH_MODBUS_ERR_BAD_PROTO_ID`) is returned to the caller; the next exchange
starts from a clean stream.

## Industrial Meter Demonstration

`bh_modbus_meter_sim_t` models a read-only power and environmental meter. The
host test drives it through the transport-independent client, including the
fragmented TCP transport case.

| Map | Register | Meaning |
|---|---|---|
| Input (FC 04) | 0 | Voltage, deci-volts (`V_dV`) |
| Input (FC 04) | 1 | Current, milli-amps (`I_mA`) |
| Input (FC 04) | 2 | Active power, watts (`P_W`) |
| Input (FC 04) | 3 | Power factor, centi-units (`PF_c`, 98 = 0.98) |
| Input (FC 04) | 4 | Frequency, centi-hertz (`Freq_cHz`) |
| Input (FC 04) | 5 | Temperature, deci-degrees C (`Temp_dC`) |
| Input (FC 04) | 6 | Status bits (`0x0001` = OK) |
| Input (FC 04) | 7 | Cumulative energy, kWh |
| Holding (FC 03) | 0..3 | Rated V, rated I, poll ms, unit mode (read-only) |
| Discrete (FC 02) | bit 0..2 | mains_ok, overtemp, alarm |
| Coils (FC 01) | bit 0..7 | reserved, read-only |

Demonstration values used by the host test (`bh_modbus_meter_sim_init(2310,
5000, 4998, 285)`):

- 230.0 V nominal class reading, 5.000 A, 499.8 Hz, 28.5 °C.
- Active power `P_W = V_dV * I_mA / 10000 = 1155 W` (231.0 V × 5.0 A).
- Write attempts (FC 05, 06, 15, 16) return exception `0x01`
  (`ILLEGAL_FUNCTION`) because the demo map is read-only.

The fragmented TCP test sends the 25-byte FC 04 response for all 8 input
registers as five 5-byte fragments. The client reassembles it with the bounded
stream assembler and verifies voltage, current, power, frequency and
temperature. A malformed response with a non-zero protocol ID returns
`BH_MODBUS_ERR_BAD_PROTO_ID`; the next exchange resets the stream and succeeds.

## Host Test Command

```bash
gcc -std=c11 -Wall -Wextra -Werror -UNDEBUG -Icore/stacks/include \
  quality/tests/host/protocols/modbus/test_modbus.c \
  core/stacks/modbus/modbus_crc.c \
  core/stacks/modbus/modbus_frame.c \
  core/stacks/modbus/modbus_stream.c \
  core/stacks/modbus/modbus_server.c \
  core/stacks/modbus/modbus_client.c \
  -o /tmp/test_modbus && /tmp/test_modbus
```

The same test is registered in CMake as `test_modbus` / `host_test_modbus`
(labels `protocol;modbus;industrial`).

## Known Limitations

- Real socket, TCP driver and native Bharat runtime interoperability are not
  tested in this change. The TCP stream tests use an in-memory loopback
  transport that deliberately fragments responses.
- The assembler covers Modbus TCP streams. Modbus RTU framing still expects a
  complete ADU from the transport; RTU inter-frame timing is not modelled here.
- One client request is outstanding at a time. Pipelined or multi-request TCP
  sessions would need a caller-owned queue of streams or frames.
- The stream buffer capacity is a compile-time constant of 520 bytes (two
  maximum ADUs). A transport fragment larger than this must be split by the
  caller.
- Corrupt streams latch a fault instead of attempting heuristic resync.
- `delivery/packs/components.yaml` and industry pack qualification are context
  only and are not changed by this task.

## Integration Note

Does not modify `core/kernel/`, `core/hal/`, `core/services/netstack/`,
`core/services/sensor_hub/`, `core/drivers/`, or GUI components. Flipping
`protocols.modbus.exists` in `delivery/packs/components.yaml` is left as a
separate pack update after merge.
