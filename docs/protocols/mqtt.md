---
title: "MQTT 3.1.1 Protocol Stack (`BH-IND-003A`)"
status: Draft
owner: Documentation Working Group
last_updated: 2026-12-29
tags:
  - docs
  - protocols
  - mqtt
  - industrial
see_also:
  - modbus.md
  - ../../roadmap/industries/industrial.md
---

# MQTT 3.1.1 Protocol Stack (`BH-IND-003A`)

Portable, freestanding, memory-bounded MQTT 3.1.1 codec and byte-stream
assembler for Bharat-OS. This is a standalone protocol-library foundation, not
a native networking service, MQTT client daemon, or MQTT broker.

The protocol authority is the OASIS MQTT Version 3.1.1 specification.

## Location

- Public header: `core/stacks/include/bharat/stacks/mqtt/mqtt.h`
- Freestanding library (`bharatos_stack_mqtt`):
  - `core/stacks/mqtt/mqtt_codec.c`
  - `core/stacks/mqtt/mqtt_stream.c`
  - `core/stacks/mqtt/CMakeLists.txt`
- Host tests (isolated runner, shared host CMake untouched):
  - `quality/tests/host/protocols/mqtt/test_mqtt_codec.c`
  - `quality/tests/host/protocols/mqtt/test_mqtt_stream.c`
  - `quality/tests/host/protocols/mqtt/run_host_tests.sh`
- Host-only telemetry demonstration (POSIX sockets stay in the example):
  - `core/stacks/mqtt/examples/telemetry_demo/mqtt_energy_telemetry_demo.c`
  - `core/stacks/mqtt/examples/telemetry_demo/run_telemetry_demo.py`
- CMake registration: `core/stacks/CMakeLists.txt` adds `mqtt`.

## Qualification Status

Host qualification and native Bharat-OS support are deliberately separate.

| Level | Status | Evidence or gap |
|---|---|---|
| Portable codec (C11 freestanding) | Implemented and host-tested | GCC 13.3 host tests, freestanding compile |
| Bounded stream assembler | Implemented and host-tested | Fragmentation, combined packets, bounds, recovery |
| Host-only telemetry demonstration | Implemented and host-verified | Loopback Python MQTT fixture receives 3 PUBLISH packets |
| Native Bharat-OS runtime / QEMU | NOT RUN | No native transport, netstack integration or target includes MQTT |
| Cross-architecture compile (ARM64/ARM32/RISC-V/x86_64) | NOT RUN / BLOCKED | No cross toolchains installed in the host test environment |
| Public or third-party MQTT broker interoperability | NOT RUN | Only the local loopback host fixture was used |
| Physical hardware / devices | NOT APPLICABLE yet | The library has no device transport |
| Industry pack qualification | Not changed | `delivery/packs/components.yaml` keeps `mqtt.exists: false`; no pack resolver change |

## Supported MQTT 3.1.1 Subset

| Feature | Direction | Status |
|---|---|---|
| Fixed header parsing and flag validation | Both | Supported |
| Remaining Length 1..4 byte encoding/decoding | Both | Supported |
| CONNECT encoding | Client to server | Supported, clean session only |
| CONNACK decoding | Server to client | Supported, return codes 0..5 |
| PUBLISH QoS 0 encoding/decoding | Both | Supported, RETAIN allowed, DUP must be 0 |
| PINGREQ encoding | Client to server | Supported |
| PINGRESP decoding | Server to client | Supported |
| DISCONNECT encoding | Client to server | Supported |
| Transport-independent byte-stream assembly | Incoming bytes | Supported |
| QoS 1 and QoS 2 PUBLISH | Both | Rejected with `BH_MQTT_ERR_UNSUPPORTED_QOS` |
| PUBACK, PUBREC, PUBREL, PUBCOMP, SUBSCRIBE, SUBACK, UNSUBSCRIBE, UNSUBACK | Both | Rejected with `BH_MQTT_ERR_UNSUPPORTED_PACKET` |
| Persistent sessions (`clean_session = false`) | Client | Rejected with `BH_MQTT_ERR_UNSUPPORTED_FEATURE` |
| Will, username, password, TLS, MQTT 5 | Both | Not implemented; rejected or not accepted |
| CONNECT decoding / server-side codec | - | Not implemented |
| Packet identifier handling | - | Not needed for QoS 0 |
| Wildcard topic filters and subscriptions | - | Not implemented; PUBLISH topic names reject `+` and `#` |

### Protocol Limits and Validation

- Maximum Remaining Length: `268435455` (`0x0FFFFFFF`), 4 encoded bytes.
- Maximum protocol packet size (header + body): `268435460` bytes.
- The stream parser has a caller-configured `max_packet_size` (must be at
  least 5 and no larger than the caller buffer). A declared length above the
  configured maximum is rejected from the header, before the body arrives.
- MQTT strings (topic names, client identifier) are limited to 65535 bytes by
  the wire format.
- Client identifiers must be 1..23 ASCII bytes from `[0-9A-Za-z]`. This is the
  mandatory server-acceptance set from MQTT 3.1.1 section 3.1.3.1.
- Topic names must be non-empty UTF-8 without U+0000, malformed/overlong
  encodings, surrogate code points, or `+`/`#` wildcards. Payload bytes are
  arbitrary and may contain `0x00`.
- The encoder rejects unsupported clean-session/will/username/password
  combinations instead of silently dropping them.
- Reserved fixed-header flags, reserved CONNACK acknowledge bits, return codes
  above 5, and `session_present = 1` with a non-accepted CONNACK return code
  are rejected as malformed.

## Error Behavior

All functions return `bh_mqtt_status_t`. `BH_MQTT_OK` is success and
`BH_MQTT_NEED_MORE` means a complete fixed header or packet has not arrived yet.
All error codes are negative and explicit:

| Status | Meaning |
|---|---|
| `BH_MQTT_ERR_INVALID_ARG` | NULL pointer, zero capacity, or invalid configuration |
| `BH_MQTT_ERR_BUFFER_TOO_SMALL` | Caller output buffer too small, or stream feed did not fit |
| `BH_MQTT_ERR_BAD_FRAME` | Invalid packet type/flags, wrong type for decoder, impossible length, trailing bytes |
| `BH_MQTT_ERR_BAD_REMAINING_LENGTH` | More than 4 bytes, continuation on byte 4, or non-minimal encoding |
| `BH_MQTT_ERR_PACKET_TOO_LARGE` | Packet total exceeds configured `max_packet_size` |
| `BH_MQTT_ERR_TRUNCATED` | Complete-buffer decoder received less than the declared packet |
| `BH_MQTT_ERR_BAD_UTF8` | Ill-formed UTF-8, U+0000 in a string, overlong or surrogate encoding |
| `BH_MQTT_ERR_INVALID_TOPIC` | Empty, oversized, or wildcard topic name |
| `BH_MQTT_ERR_INVALID_CLIENT_ID` | Client ID not 1..23 ASCII alphanumeric bytes |
| `BH_MQTT_ERR_UNSUPPORTED_PACKET` | Valid MQTT packet type outside this subset |
| `BH_MQTT_ERR_UNSUPPORTED_QOS` | PUBLISH with QoS 1 or 2 |
| `BH_MQTT_ERR_UNSUPPORTED_FEATURE` | Persistent session or other unsupported CONNECT option |
| `BH_MQTT_ERR_STREAM_FAULT` | Stream fault is latched; call `bh_mqtt_stream_reset()` |
| `BH_MQTT_ERR_OVERFLOW` | Encode length exceeds the MQTT protocol maximum |

## Public C API

All functions are declared in
`core/stacks/include/bharat/stacks/mqtt/mqtt.h`.

### Remaining Length and Fixed Header

```c
bh_mqtt_status_t bh_mqtt_remaining_length_encode(uint32_t value,
                                                  uint8_t out[4],
                                                  size_t *out_len);
bh_mqtt_status_t bh_mqtt_remaining_length_decode(const uint8_t *data,
                                                  size_t len,
                                                  uint32_t *out_value,
                                                  size_t *out_bytes);
bh_mqtt_status_t bh_mqtt_fixed_header_decode(const uint8_t *data,
                                              size_t len,
                                              size_t max_packet_size,
                                              bh_mqtt_fixed_header_t *out_header);
```

`bh_mqtt_fixed_header_decode()` validates packet type, fixed flags, Remaining
Length and the configured maximum packet size. It returns `BH_MQTT_NEED_MORE`
until the Remaining Length field is complete.

### Packet Codecs

```c
bh_mqtt_status_t bh_mqtt_encode_connect(const bh_mqtt_connect_t *connect,
                                         uint8_t *out, size_t out_cap,
                                         size_t *out_len);
bh_mqtt_status_t bh_mqtt_decode_connack(const uint8_t *packet, size_t len,
                                         bh_mqtt_connack_t *out);
bh_mqtt_status_t bh_mqtt_encode_publish_qos0(const bh_mqtt_publish_t *publish,
                                              uint8_t *out, size_t out_cap,
                                              size_t *out_len);
bh_mqtt_status_t bh_mqtt_decode_publish_qos0(const uint8_t *packet, size_t len,
                                              bh_mqtt_publish_t *out);
bh_mqtt_status_t bh_mqtt_encode_pingreq(uint8_t *out, size_t out_cap,
                                         size_t *out_len);
bh_mqtt_status_t bh_mqtt_decode_pingresp(const uint8_t *packet, size_t len);
bh_mqtt_status_t bh_mqtt_encode_disconnect(uint8_t *out, size_t out_cap,
                                            size_t *out_len);
```

Decoders require one exact complete packet and return views into the caller's
input buffer. They do not copy payloads and do not allocate.

### Stream Assembler

```c
bh_mqtt_status_t bh_mqtt_stream_init(bh_mqtt_stream_t *stream,
                                      uint8_t *buffer, size_t buffer_cap,
                                      size_t max_packet_size);
bh_mqtt_status_t bh_mqtt_stream_reset(bh_mqtt_stream_t *stream);
bh_mqtt_status_t bh_mqtt_stream_feed(bh_mqtt_stream_t *stream,
                                      const uint8_t *data, size_t len,
                                      size_t *consumed);
bh_mqtt_status_t bh_mqtt_stream_next(bh_mqtt_stream_t *stream,
                                      bh_mqtt_stream_packet_t *out_packet);
```

Stream behavior:

- Partial fixed headers and fragmented Remaining Length fields wait for more
  bytes (`BH_MQTT_NEED_MORE`).
- Packets split at any byte boundary are reassembled in the caller buffer.
- Multiple packets arriving together are returned one at a time by `next()`.
- `feed()` reports accepted input bytes in `*consumed`. If the buffer cannot
  take all bytes, it returns `BH_MQTT_ERR_BUFFER_TOO_SMALL`; the caller drains
  complete packets and feeds the remainder.
- A framing error (bad type/flags, malformed Remaining Length, packet above
  `max_packet_size`, unsupported type/QoS, or impossible fixed packet length)
  discards buffered bytes, latches the error in `stream->fault`, and returns it.
  Later calls return `BH_MQTT_ERR_STREAM_FAULT` until `reset()`.
- `reset()` clears buffered bytes, counters and any latched fault. Valid packets
  after reset are accepted again.
- The packet view returned by `next()` points into the stream buffer and stays
  valid until the next `feed()`, `next()` or `reset()` call.
- The parser never trusts a remote length for allocation: the only storage is
  the caller-provided buffer, and the configured maximum is checked at the
  fixed header.

## Buffer Ownership and Memory Requirements

- The portable library has no `malloc`/`free`, no POSIX calls, no OS
  dependency and no global mutable state. It uses only `<stdint.h>`,
  `<stdbool.h>` and `<stddef.h>`.
- Callers own all encode/decode buffers, the stream state and the stream byte
  buffer. `bh_mqtt_stream_init()` borrows the buffer until reset/re-init.
- Decoded PUBLISH/CONNACK/stream views borrow pointers from the input/stream
  buffer; they remain valid only while that buffer is unchanged.
- Encoders are synchronous and bounded by the caller's `out_cap`; they do not
  allocate or retain pointers.
- The stream buffer capacity must be at least `max_packet_size` and at least 5
  bytes. A typical embedded profile uses a 256 or 512 byte buffer.

Measured object sizes on the x86_64 host GCC (C11):

| Type | Size (bytes) |
|---|---|
| `bh_mqtt_fixed_header_t` | 24 |
| `bh_mqtt_connect_t` | 24 |
| `bh_mqtt_connack_t` | 2 |
| `bh_mqtt_publish_t` | 40 |
| `bh_mqtt_stream_packet_t` | 40 |
| `bh_mqtt_stream_t` (excluding caller buffer) | 72 |

Parser storage for a 512-byte buffer is therefore 72 + 512 = 584 bytes of
caller-owned storage. No heap is used.

## Host Commands

The host test runner and demo run on Linux, macOS, and WSL2. Run from the
repository root. On Windows, use WSL; the portable C sources can also be
compiled by a C11 Windows compiler, but the shell runner itself requires bash.
`core/stacks/CMakeLists.txt` registers `bharatos_stack_mqtt` with the same
freestanding convention as the Modbus and SCPI stacks.

```bash
# Isolated host protocol tests (codec + stream parser + randomized malformed input)
bash quality/tests/host/protocols/mqtt/run_host_tests.sh

# Same tests with ASan and UBSan
bash quality/tests/host/protocols/mqtt/run_host_tests.sh --sanitize

# Host-only loopback telemetry demonstration (builds the example if needed)
python3 core/stacks/mqtt/examples/telemetry_demo/run_telemetry_demo.py
# Or choose the number of simulated samples (1..100)
python3 core/stacks/mqtt/examples/telemetry_demo/run_telemetry_demo.py 5

# Manual build of the host demo against the portable library
cc -std=c11 -O2 -Wall -Wextra -Werror -Icore/stacks/include \
  core/stacks/mqtt/mqtt_codec.c core/stacks/mqtt/mqtt_stream.c \
  core/stacks/mqtt/examples/telemetry_demo/mqtt_energy_telemetry_demo.c \
  -o /tmp/mqtt_energy_telemetry_demo
/tmp/mqtt_energy_telemetry_demo --port 1883 --count 3
```

The manual demo connects only to `127.0.0.1`, so it does not reach an external
network. A local broker on that loopback port can be used if the operator has
one; otherwise `run_telemetry_demo.py` starts the repository's own loopback
fixture. It is a test fixture, not a production broker.

## Host Test Results

Environment: Linux x86_64, GCC 13.3.0, Python 3.12.3.

| Check | Exact command | Observed result |
|---|---|---|
| Codec + stream host tests | `CC=gcc bash quality/tests/host/protocols/mqtt/run_host_tests.sh` | PASS (2/2 binaries) |
| Same with ASan + UBSan | `CC=gcc bash quality/tests/host/protocols/mqtt/run_host_tests.sh --sanitize` | PASS (2/2 binaries) |
| Host telemetry fixture | `CC=gcc python3 core/stacks/mqtt/examples/telemetry_demo/run_telemetry_demo.py 3` | PASS (3 synthetic PUBLISH packets received) |
| Freestanding compile host GCC | `gcc -std=c11 -Os -ffreestanding -fno-builtin -Wall -Wextra -Werror -Icore/stacks/include -c ...` | PASS (both modules, data/BSS 0) |
| Cross-compile ARM64/ARM32/RISC-V/x86_64 non-host | - | NOT RUN / BLOCKED (no cross toolchains installed) |
| Native Bharat-OS runtime / QEMU boot | - | NOT RUN (no native transport or target includes MQTT) |
| Full repository five-target QEMU matrix | - | NOT RUN for this host-only protocol foundation |
| Public broker interoperability | - | NOT RUN (only local loopback fixture used) |

Covered test cases:

- Known-good MQTT 3.1.1 packet vectors for CONNECT, CONNACK, QoS 0 PUBLISH
  (normal, RETAIN, empty payload, binary embedded-null payload), PINGREQ,
  PINGRESP and DISCONNECT.
- Remaining Length boundaries from 0 through 268435455, plus 5-byte and
  non-minimal malformed encodings.
- CONNECT validation: invalid client IDs, 24-byte client ID, unsupported
  persistent session, exact output capacity.
- CONNACK validation: accepted/rejected codes 0..5, reserved bits, invalid
  header flags, wrong length, truncation, trailing bytes.
- PUBLISH validation: invalid UTF-8, wildcards, empty/oversized topic,
  truncated topic, QoS 1/2 rejection, DUP with QoS 0, length overflow.
- Stream fragmentation at every byte boundary for every supported packet type,
  fragmented Remaining Length, multiple combined packets, arbitrary chunks,
  buffer-capacity exhaustion and partial-fit consumed-byte reporting, guard-byte
  checks around caller storage, malformed framing, oversized declared lengths,
  unsupported types/QoS, latched faults, reset and recovery.
- Bounded deterministic randomized malformed input (5000 iterations across
  random chunking and guard bytes) plus 500 randomized valid PUBLISH round-trips.
- ASan and UBSan runs of both test binaries.

### Host Telemetry Demonstration

`mqtt_energy_telemetry_demo` connects to a loopback-only fixture with client ID
`bhmeterm01`, sends a clean-session CONNECT, receives CONNACK, sends synthetic
energy-meter PUBLISH packets on topic `bharat/energy/meter01/telemetry`, checks
PINGRESP, and sends DISCONNECT. The fixture uses its own independent Python
MQTT parser and checks the topic, simulated marker and telemetry fields.

The payload is clearly labelled as simulated and includes source, sample index,
voltage, current, active/apparent power, power factor, frequency, and
temperature:

```json
{"simulated":true,"source":"synthetic_meter","sample":1,"voltage_v":231.0,"current_a":5.000,"active_power_w":1131,"apparent_power_va":1155,"power_factor":0.98,"frequency_hz":49.98,"temperature_c":28.5}
```

Observations from the passing run: `DEMO: CONNECTED`, three `DEMO: PUBLISHED`
lines (201 payload bytes each), `DEMO: PINGRESP`, `DEMO: DISCONNECT`, and
`PASS: host MQTT fixture received 3 PUBLISH packets on
bharat/energy/meter01/telemetry from client bhmeterm01 (synthetic telemetry)`.

This is simulated host telemetry, not a measurement from physical hardware and
not a native Bharat-OS network connection.

## Memory and Code Footprint

Measured on the x86_64 host with GCC 13.3.0:
`gcc -std=c11 -Os -ffreestanding -fno-builtin -Wall -Wextra -Werror`.

| Object | Text (bytes) | Data (bytes) | BSS (bytes) |
|---|---|---|---|
| `mqtt_codec.o` | 2854 | 0 | 0 |
| `mqtt_stream.o` | 911 | 0 | 0 |
| **Total library** | **3765** | **0** | **0** |

The library has no writable static data. Stack use is bounded by fixed local
objects: one fixed-header struct and small Remaining Length/byte temporaries
per call; no recursion and no variable-length arrays are used. Callers supply
the stream buffer and packet output buffers.

## Known Limitations

- Only the MQTT 3.1.1 subset listed above is implemented. QoS 1/2, subscriptions,
  persistent sessions, will, authentication, TLS, and MQTT 5 are out of scope.
- No native Bharat-OS networking integration or transport exists yet. The
  codec is a protocol foundation only; this PR does not claim native runtime
  qualification.
- The host telemetry example uses POSIX loopback sockets outside the portable
  library. It is not a network service and is not compiled into any target.
- The host fixture is a minimal single-connection test peer, not an
  interoperable or hardened broker. Public broker interoperability remains
  future qualification work.
- CONNECT decoding and server-side CONNACK encoding are not provided; this
  subset is aimed at a client-side industrial telemetry sender and its
  response parser.
- Client identifiers are restricted to the MQTT 3.1.1 mandatory
  1..23-character ASCII alphanumeric set; longer or non-ASCII client IDs that
  some brokers accept are rejected deliberately.
- `delivery/packs/components.yaml` still reports `mqtt.exists: false`, and no
  pack resolver or target entry was changed, so an incomplete native MQTT
  gateway is not advertised as supported.
- Cross-architecture compilation and the five-target QEMU matrix were not run
  in this environment (no cross toolchains installed). The code is portable
  freestanding C11 with no architecture-specific code.

## Future Native Networking Integration

The codec and stream parser are transport-independent. A future native MQTT
client service (`BH-IND-003B` and later work) should:

1. Drive `bh_mqtt_stream_t` from a native networking transport (TCP over the
   Bharat netstack) without adding socket or driver dependencies to the
   portable library.
2. Use monotonic Bharat time for connect, keep-alive and packet deadlines; no
   spin-count waits.
3. Keep capabilities, endpoint IPC and netstack service wiring in a separate
   userland service layer, with bounded buffers and no heap in the protocol
   path.
4. Add native runtime/QEMU markers and evidence before any native MQTT
   qualification claim, and qualify a real broker separately from the host
   fixture.
5. Keep the pack component `exists: false` until a native gateway has proof
   markers and target integration.

## Integration Note

This change adds only `core/stacks/mqtt/**`,
`core/stacks/include/bharat/stacks/mqtt/**`,
`quality/tests/host/protocols/mqtt/**`, `docs/protocols/mqtt.md`, the
`add_subdirectory(mqtt)` line in `core/stacks/CMakeLists.txt`, and the
industrial roadmap cross-link. It does not modify `core/kernel/`, `core/arch/`,
`core/hal/`, scheduler/process/VM/TLB/capability code, syscall ABI, existing
Modbus code, target YAML, Nirmaan, ELF footprint tooling, embedded linker
scripts, GUI/personality implementations, pack resolution, or shared host
CMake files.
