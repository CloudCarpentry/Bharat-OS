---
title: "MQTT 3.1.1 Protocol Stack (`BH-IND-003A`, `BH-IND-003B`, `BH-IND-003C`)"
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

# MQTT 3.1.1 Protocol Stack (`BH-IND-003A`, `BH-IND-003B`, `BH-IND-003C`)

Portable, freestanding, memory-bounded MQTT 3.1.1 protocol library for
Bharat-OS. `BH-IND-003A` provides the codec and byte-stream assembler.
`BH-IND-003B` adds a bounded, transport-independent client state machine with
QoS 1 publishing and PUBACK tracking. `BH-IND-003C` adds bounded MQTT 3.1.1
topic subscriptions, unsubscribe handling and incoming QoS 0/1 message
dispatch.

This is a standalone protocol library, not a native networking service, MQTT
client daemon, or MQTT broker. The protocol authority is the OASIS MQTT
Version 3.1.1 specification.

## Location

- Public headers:
  - `core/stacks/include/bharat/stacks/mqtt/mqtt.h` (codec and stream parser)
  - `core/stacks/include/bharat/stacks/mqtt/mqtt_client.h` (client state machine)
- Freestanding library (`bharatos_stack_mqtt`):
  - `core/stacks/mqtt/mqtt_codec.c`
  - `core/stacks/mqtt/mqtt_stream.c`
  - `core/stacks/mqtt/mqtt_client.c`
  - `core/stacks/mqtt/CMakeLists.txt`
- Host tests (isolated runner, shared host CMake untouched):
  - `quality/tests/host/protocols/mqtt/test_mqtt_codec.c`
  - `quality/tests/host/protocols/mqtt/test_mqtt_stream.c`
  - `quality/tests/host/protocols/mqtt/test_mqtt_client.c`
  - `quality/tests/host/protocols/mqtt/run_host_tests.sh`
- Host-only telemetry demonstration (POSIX sockets stay in the example):
  - `core/stacks/mqtt/examples/telemetry_demo/mqtt_energy_telemetry_demo.c`
  - `core/stacks/mqtt/examples/telemetry_demo/run_telemetry_demo.py`
- CMake registration: `core/stacks/CMakeLists.txt` adds `mqtt`.

## Qualification Status

Host qualification and native Bharat-OS support are deliberately separate.

| Level | Status | Evidence or gap |
|---|---|---|
| Portable codec and bounded stream (C11 freestanding) | Implemented and host-tested | GCC 13.3 host tests, freestanding compile |
| Client state machine and QoS 1 publishing | Implemented and host-tested | Lifecycle, PUBACK, keepalive, reconnect, partial writes, isolation |
| Subscriptions, wildcard filters and incoming QoS 0/1 dispatch | Implemented and host-tested | SUBSCRIBE/SUBACK, UNSUBSCRIBE/UNSUBACK, callbacks, at-least-once QoS 1, backpressure |
| Host-only telemetry demonstration | Implemented and host-verified | Loopback fixture receives telemetry, injects simulated QoS 1 config, verifies SUBACK, config PUBACK, UNSUBACK and DISCONNECT |
| Native Bharat-OS runtime / QEMU | NOT RUN | No native transport, netstack integration or target includes MQTT |
| Cross-architecture compile (ARM64/ARM32/RISC-V/x86_64) | NOT RUN / BLOCKED | No cross toolchains installed in the host test environment |
| Public or third-party MQTT broker interoperability | NOT RUN | No broker is installed; only the local loopback host fixture was used |
| Physical hardware / devices | NOT APPLICABLE yet | The library has no device transport |
| Industry pack qualification | Not changed | `delivery/packs/components.yaml` keeps `mqtt.exists: false`; no pack resolver change |

## Native Transport Readiness (`BH-NET-STREAM-001`)

The native TCP socket IPC contract now provides non-blocking connection
progress (`AGAIN`/`OK`/`REFUSED`/`TIMEOUT`/`RESET`/`STATE`), explicit send
backpressure, receive-window flow control without silent drops, buffered data
before orderly EOF, and bounded 256-byte IPC payloads. The MQTT callback-to-
netstack mapping and remaining prerequisites are documented in
[`docs/reviews/BH-NET-STREAM-001.md`](../reviews/BH-NET-STREAM-001.md).

Follow-up `BH-NET-RUNTIME-001A` adds host-tested authenticated envelope
dispatch, a profile-aware compact control-plane draft, bounded transfer slots,
startup identity checks, a bounded event loop with timer waits, and deferred
loopback stream tests. See
[`docs/reviews/BH-NET-RUNTIME-001A.md`](../reviews/BH-NET-RUNTIME-001A.md).
Native Bharat-OS MQTT integration remains **NOT RUN / BLOCKED** because native
QEMU service startup and authenticated kernel IPC have not run, the production
capability authority resolver and shared-memory transfer adapter are not wired,
and the virtio-net driver path is still stubbed. Do not report POSIX-socket host
demonstrations, host transport fixtures, or direct host-handler tests as native
MQTT execution.

## Supported MQTT 3.1.1 Subset

| Feature | Direction | Status |
|---|---|---|
| Fixed header parsing and flag validation | Both | Supported |
| Remaining Length 1..4 byte encoding/decoding | Both | Supported |
| CONNECT encoding | Client to server | Supported, clean session only |
| CONNACK decoding | Server to client | Supported, return codes 0..5 |
| PUBLISH QoS 0 encoding/decoding | Both | Supported, RETAIN allowed, DUP must be 0 |
| PUBLISH QoS 1 encoding | Client to server | Supported, non-zero packet ID, DUP and RETAIN flags |
| PUBACK decoding and client-side PUBACK encoding | Both | Supported, exact 4-byte packet, non-zero packet ID |
| SUBSCRIBE encoding and SUBACK decoding | Client to server | Supported for one topic filter per SUBSCRIBE, requested QoS 0/1, return codes 0/1/2/0x80 |
| UNSUBSCRIBE encoding and UNSUBACK decoding | Client to server | Supported for one topic filter per UNSUBSCRIBE |
| Incoming QoS 0/1 PUBLISH decoding | Server to client | Supported; DUP and RETAIN flags preserved |
| Topic-filter validation and wildcards | Client | Supported; `+` single-level and `#` multi-level rules validated separately from PUBLISH topic names |
| PINGREQ encoding and PINGRESP decoding | Both | Supported |
| DISCONNECT encoding | Client to server | Supported |
| Transport-independent byte-stream assembly | Incoming bytes | Supported, server and client modes |
| Client lifecycle, keepalive, bounded reconnect | Client | Supported |
| Bounded pending QoS 1 tracking and delivery outcomes | Client | Supported |
| Bounded subscription registry and incoming message dispatch | Client | Supported; max 4 entries per client, max 64-byte stored filter |
| QoS 2 PUBLISH and QoS 1/2 handshake beyond PUBACK | Both | Not implemented; rejected explicitly with `BH_MQTT_ERR_UNSUPPORTED_QOS` |
| PUBREC, PUBREL, PUBCOMP | Both | Rejected with `BH_MQTT_ERR_UNSUPPORTED_PACKET` |
| Persistent sessions (`clean_session = false`) | Client | Rejected with `BH_MQTT_ERR_UNSUPPORTED_FEATURE`; clean-session subscriptions are invalidated on connection end |
| Will, username, password, TLS, authentication, MQTT 5 | Both | Not implemented; rejected or not accepted |
| CONNECT decoding / server-side codec | - | Not implemented |

### Protocol Limits and Validation

- Maximum Remaining Length: `268435455` (`0x0FFFFFFF`), 4 encoded bytes.
- Maximum protocol packet size (header + body): `268435460` bytes.
- The stream parser has a caller-configured `max_packet_size` (at least 5 and
  no larger than the caller buffer). A declared length above the configured
  maximum is rejected from the header, before the body arrives.
- MQTT strings (topic names, client identifiers) are limited to 65535 bytes by
  the wire format.
- Client identifiers must be 1..23 ASCII bytes from `[0-9A-Za-z]`. This is the
  mandatory server-acceptance set from MQTT 3.1.1 section 3.1.3.1.
- Topic names (PUBLISH) must be non-empty UTF-8 without U+0000, malformed/
  overlong encodings, surrogate code points, or `+`/`#` wildcards. Payload
  bytes are arbitrary and may contain `0x00`.
- Topic filters (SUBSCRIBE/UNSUBSCRIBE) must be non-empty valid UTF-8. `+` must
  occupy a complete level (`+`, `a/+/b`, `+/+`) and `#` must be the last level
  on its own (`#`, `a/#`). Filters such as `a+`, `a/+b`, `a/#/b`, `a#` and
  `#/a` are rejected with `BH_MQTT_ERR_INVALID_TOPIC`; malformed UTF-8 returns
  `BH_MQTT_ERR_BAD_UTF8`. Topic-name validation and topic-filter validation
  are separate functions.
- Packet identifiers are 1..65535. The client allocator skips `0`, wraps from
  `65535` to `1`, and skips identifiers held by live pending QoS 1 slots and
  pending SUBSCRIBE/UNSUBSCRIBE transactions. Server-originated incoming
  PUBLISH packet identifiers are echoed in PUBACK without using the
  client-originated identifier space.
- CONNECT requests a clean session (`clean session = 1`). CONNACK with
  `session_present = 1` is rejected as malformed for this clean-session client.
- Reserved fixed-header flags, reserved CONNACK acknowledge bits, return codes
  above 5, `session_present = 1` with a non-accepted CONNACK return code, zero
  PUBACK/SUBACK/UNSUBACK packet identifiers, invalid SUBACK return codes,
  zero QoS 1 PUBLISH packet identifiers and trailing bytes are rejected as
  malformed.
- SUBSCRIBE and UNSUBSCRIBE fixed-header flags must be `0x02`; SUBACK and
  UNSUBACK flags must be `0x00`. The client sends one topic filter per
  SUBSCRIBE, so a SUBACK must contain exactly one return code; extra return
  codes are treated as `BH_MQTT_ERR_UNEXPECTED_SUBACK`.
- The client accepts only CONNACK, PUBACK, SUBACK, UNSUBACK, PINGRESP and
  incoming QoS 0/1 PUBLISH from the server stream. Incoming QoS 2 PUBLISH is
  rejected with `BH_MQTT_ERR_UNSUPPORTED_QOS`; other server packets or protocol
  sequence errors fault the client.

## Error Behavior

All functions return `bh_mqtt_status_t`. `BH_MQTT_OK` is success and
`BH_MQTT_NEED_MORE` means a complete fixed header or packet has not arrived yet.
All error codes are negative and explicit:

| Status | Meaning |
|---|---|
| `BH_MQTT_ERR_INVALID_ARG` | NULL pointer, zero capacity, or invalid configuration |
| `BH_MQTT_ERR_BUFFER_TOO_SMALL` | Caller output buffer too small, or stream/client buffer full |
| `BH_MQTT_ERR_BAD_FRAME` | Invalid packet type/flags, wrong type for decoder, impossible length, trailing bytes |
| `BH_MQTT_ERR_BAD_REMAINING_LENGTH` | More than 4 bytes, continuation on byte 4, or non-minimal encoding |
| `BH_MQTT_ERR_PACKET_TOO_LARGE` | Packet total exceeds configured `max_packet_size` |
| `BH_MQTT_ERR_TRUNCATED` | Complete-buffer decoder received less than the declared packet |
| `BH_MQTT_ERR_BAD_UTF8` | Ill-formed UTF-8, U+0000 in a string, overlong or surrogate encoding |
| `BH_MQTT_ERR_INVALID_TOPIC` | Empty, oversized, invalid wildcard placement or wildcard topic name where a topic name is required |
| `BH_MQTT_ERR_INVALID_CLIENT_ID` | Client ID not 1..23 ASCII alphanumeric bytes |
| `BH_MQTT_ERR_UNSUPPORTED_PACKET` | Valid MQTT packet type outside this subset |
| `BH_MQTT_ERR_UNSUPPORTED_QOS` | PUBLISH with an unsupported QoS |
| `BH_MQTT_ERR_UNSUPPORTED_FEATURE` | Persistent session or other unsupported CONNECT option |
| `BH_MQTT_ERR_STREAM_FAULT` | Stream fault is latched; call `bh_mqtt_stream_reset()` |
| `BH_MQTT_ERR_OVERFLOW` | Encode length exceeds the MQTT protocol maximum |
| `BH_MQTT_ERR_EXHAUSTED` | All pending QoS 1 slots are in use |
| `BH_MQTT_ERR_UNEXPECTED_PUBACK` | Duplicate, unknown or stray PUBACK |
| `BH_MQTT_ERR_CONNACK_REJECTED` | Server refused the connection |
| `BH_MQTT_ERR_TIMEOUT` | Connect or PINGRESP deadline expired |
| `BH_MQTT_ERR_TRANSPORT` | Transport closed or failed |
| `BH_MQTT_ERR_INVALID_STATE` | Operation not allowed in the current client state |
| `BH_MQTT_ERR_UNEXPECTED_PACKET` | Packet not expected in the current client state |
| `BH_MQTT_ERR_NOT_FOUND` | Packet identifier or subscription filter is not tracked |
| `BH_MQTT_ERR_UNEXPECTED_SUBACK` | Duplicate, unknown, stray or multi-code SUBACK for a single-filter SUBSCRIBE |
| `BH_MQTT_ERR_UNEXPECTED_UNSUBACK` | Duplicate, unknown or stray UNSUBACK |

## Public C API

### Codec and Stream (`mqtt.h`)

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
bh_mqtt_status_t bh_mqtt_encode_publish_qos1(const bh_mqtt_publish_t *publish,
                                              uint16_t packet_id, bool dup,
                                              uint8_t *out, size_t out_cap,
                                              size_t *out_len);
bh_mqtt_status_t bh_mqtt_decode_puback(const uint8_t *packet, size_t len,
                                        uint16_t *out_packet_id);
bh_mqtt_status_t bh_mqtt_encode_puback(uint16_t packet_id,
                                        uint8_t *out, size_t out_cap,
                                        size_t *out_len);
bh_mqtt_status_t bh_mqtt_decode_publish(const uint8_t *packet, size_t len,
                                         bh_mqtt_incoming_publish_t *out);
bh_mqtt_status_t bh_mqtt_validate_topic_filter(const char *filter, size_t len);
bh_mqtt_status_t bh_mqtt_encode_subscribe(const char *filter, size_t filter_len,
                                           uint8_t requested_qos,
                                           uint16_t packet_id,
                                           uint8_t *out, size_t out_cap,
                                           size_t *out_len);
bh_mqtt_status_t bh_mqtt_decode_suback(const uint8_t *packet, size_t len,
                                        uint16_t *out_packet_id,
                                        uint8_t *out_codes, size_t codes_cap,
                                        size_t *out_code_count);
bh_mqtt_status_t bh_mqtt_encode_unsubscribe(const char *filter,
                                             size_t filter_len,
                                             uint16_t packet_id,
                                             uint8_t *out, size_t out_cap,
                                             size_t *out_len);
bh_mqtt_status_t bh_mqtt_decode_unsuback(const uint8_t *packet, size_t len,
                                          uint16_t *out_packet_id);
bh_mqtt_status_t bh_mqtt_encode_pingreq(uint8_t *out, size_t out_cap,
                                         size_t *out_len);
bh_mqtt_status_t bh_mqtt_decode_pingresp(const uint8_t *packet, size_t len);
bh_mqtt_status_t bh_mqtt_encode_disconnect(uint8_t *out, size_t out_cap,
                                            size_t *out_len);

bh_mqtt_status_t bh_mqtt_stream_init(bh_mqtt_stream_t *stream,
                                      uint8_t *buffer, size_t buffer_cap,
                                      size_t max_packet_size);
bh_mqtt_status_t bh_mqtt_stream_init_mode(bh_mqtt_stream_t *stream,
                                           uint8_t *buffer, size_t buffer_cap,
                                           size_t max_packet_size,
                                           bh_mqtt_stream_mode_t mode);
bh_mqtt_status_t bh_mqtt_stream_reset(bh_mqtt_stream_t *stream);
bh_mqtt_status_t bh_mqtt_stream_feed(bh_mqtt_stream_t *stream,
                                      const uint8_t *data, size_t len,
                                      size_t *consumed);
bh_mqtt_status_t bh_mqtt_stream_next(bh_mqtt_stream_t *stream,
                                      bh_mqtt_stream_packet_t *out_packet);
bh_mqtt_status_t bh_mqtt_stream_peek(bh_mqtt_stream_t *stream,
                                      bh_mqtt_stream_packet_t *out_packet);
bh_mqtt_status_t bh_mqtt_stream_consume(bh_mqtt_stream_t *stream,
                                         const bh_mqtt_stream_packet_t *packet);
```

`bh_mqtt_fixed_header_decode()` validates packet type, fixed flags, Remaining
Length and the configured maximum packet size. It returns `BH_MQTT_NEED_MORE`
until the Remaining Length field is complete.

`bh_mqtt_encode_publish_qos1()` writes a complete QoS 1 PUBLISH with a non-zero
packet identifier. `bh_mqtt_decode_puback()` requires one exact 4-byte PUBACK
with a non-zero packet identifier. `bh_mqtt_encode_puback()` writes the
client-side acknowledgment for an accepted incoming QoS 1 message.
`bh_mqtt_decode_publish()` decodes an incoming QoS 0 or QoS 1 PUBLISH into
`bh_mqtt_incoming_publish_t` and rejects QoS 2 explicitly. Decoders return
views into the caller's input buffer and never allocate.

`bh_mqtt_validate_topic_filter()` implements MQTT 3.1.1 topic-filter rules,
including `+` and `#` wildcard placement. `bh_mqtt_encode_subscribe()` writes
one QoS 0/1 subscription with a non-zero packet identifier;
`bh_mqtt_decode_suback()` validates return codes (`0x00`, `0x01`, `0x02`,
`0x80`) and reports the packet identifier plus code list. `bh_mqtt_encode_unsubscribe()`
and `bh_mqtt_decode_unsuback()` cover one filter per UNSUBSCRIBE.

Stream behavior:

- Partial fixed headers and fragmented Remaining Length fields wait for more
  bytes (`BH_MQTT_NEED_MORE`).
- Packets split at any byte boundary are reassembled in the caller buffer.
- Multiple packets arriving together are returned one at a time by `next()`.
- `feed()` reports accepted input bytes in `*consumed`. If the buffer cannot
  take all bytes, it returns `BH_MQTT_ERR_BUFFER_TOO_SMALL`; the caller drains
  complete packets and feeds the remainder.
- A framing error discards buffered bytes, latches the error in
  `stream->fault`, and returns it. Later calls return
  `BH_MQTT_ERR_STREAM_FAULT` until `reset()`.
- `bh_mqtt_stream_init()` selects `BH_MQTT_STREAM_MODE_SERVER` (the original
  BH-IND-003A subset). `bh_mqtt_stream_init_mode(..., BH_MQTT_STREAM_MODE_CLIENT)`
  accepts CONNACK, PUBACK, SUBACK, UNSUBACK, PINGRESP and incoming QoS 0/1
  PUBLISH for the client state machine; QoS 2 PUBLISH is rejected with
  `BH_MQTT_ERR_UNSUPPORTED_QOS`.
- `peek()` returns a packet without consuming it and `consume()` advances the
  stream past the most recently peeked packet; `next()` is equivalent to
  `peek()` followed by `consume()`. The client uses this to hold one unconsumed
  incoming message in the bounded stream buffer when application receive
  capacity is temporarily unavailable.
- The packet view returned by `next()`/`peek()` points into the stream buffer
  and stays valid until the next `feed()`, `next()`, `consume()` or `reset()`
  call.
- The parser never trusts a remote length for allocation: the only storage is
  the caller-provided buffer, and the configured maximum is checked at the
  fixed header.

### Client State Machine (`mqtt_client.h`)

```c
typedef enum {
    BH_MQTT_CLIENT_DISCONNECTED = 0,
    BH_MQTT_CLIENT_CONNECTING = 1,
    BH_MQTT_CLIENT_CONNECTED = 2,
    BH_MQTT_CLIENT_DISCONNECTING = 3,
    BH_MQTT_CLIENT_FAULTED = 4
} bh_mqtt_client_state_t;

typedef enum {
    BH_MQTT_DELIVERY_PENDING = 0,
    BH_MQTT_DELIVERY_ACKNOWLEDGED = 1,
    BH_MQTT_DELIVERY_FAILED = 2,
    BH_MQTT_DELIVERY_UNCERTAIN = 3
} bh_mqtt_delivery_state_t;

typedef enum {
    BH_MQTT_SUBSCRIPTION_PENDING = 0,
    BH_MQTT_SUBSCRIPTION_ACTIVE = 1,
    BH_MQTT_SUBSCRIPTION_REJECTED = 2,
    BH_MQTT_SUBSCRIPTION_UNSUBSCRIBING = 3,
    BH_MQTT_SUBSCRIPTION_INTERRUPTED = 4,
    BH_MQTT_SUBSCRIPTION_STALE = 5
} bh_mqtt_subscription_state_t;

typedef enum {
    BH_MQTT_RX_ACCEPTED = 0,
    BH_MQTT_RX_NO_CAPACITY = 1,
    BH_MQTT_RX_REJECTED = 2
} bh_mqtt_rx_result_t;

typedef bh_mqtt_rx_result_t (*bh_mqtt_message_cb_t)(void *ctx,
                                                    const bh_mqtt_rx_message_t *msg);

bh_mqtt_status_t bh_mqtt_client_init(bh_mqtt_client_t *client,
                                      const bh_mqtt_client_config_t *config);
bh_mqtt_status_t bh_mqtt_client_reset(bh_mqtt_client_t *client);
bh_mqtt_status_t bh_mqtt_client_start(bh_mqtt_client_t *client);
bh_mqtt_status_t bh_mqtt_client_step(bh_mqtt_client_t *client);
bh_mqtt_status_t bh_mqtt_client_disconnect(bh_mqtt_client_t *client);
bh_mqtt_status_t bh_mqtt_client_publish_qos0(bh_mqtt_client_t *client,
                                              const bh_mqtt_publish_t *publish);
bh_mqtt_status_t bh_mqtt_client_publish_qos1(bh_mqtt_client_t *client,
                                              const bh_mqtt_publish_t *publish,
                                              uint16_t *out_packet_id);

bh_mqtt_status_t bh_mqtt_client_subscribe(bh_mqtt_client_t *client,
                                           const char *filter, size_t filter_len,
                                           uint8_t requested_qos,
                                           uint16_t *out_packet_id);
bh_mqtt_status_t bh_mqtt_client_unsubscribe(bh_mqtt_client_t *client,
                                             const char *filter, size_t filter_len,
                                             uint16_t *out_packet_id);
bh_mqtt_status_t bh_mqtt_client_subscription_state(const bh_mqtt_client_t *client,
                                                    const char *filter,
                                                    size_t filter_len,
                                                    bh_mqtt_subscription_state_t *out_state,
                                                    uint8_t *out_granted_qos);
bh_mqtt_status_t bh_mqtt_client_subscription_clear(bh_mqtt_client_t *client,
                                                    const char *filter,
                                                    size_t filter_len);
bh_mqtt_status_t bh_mqtt_client_subscription_counts(const bh_mqtt_client_t *client,
                                                     uint16_t *out_active,
                                                     uint16_t *out_pending,
                                                     uint16_t *out_rejected,
                                                     uint16_t *out_interrupted,
                                                     uint16_t *out_stale);

bh_mqtt_status_t bh_mqtt_client_delivery_state(const bh_mqtt_client_t *client,
                                                uint16_t packet_id,
                                                bh_mqtt_delivery_state_t *out_state);
bh_mqtt_status_t bh_mqtt_client_delivery_release(bh_mqtt_client_t *client,
                                                  uint16_t packet_id);
bh_mqtt_status_t bh_mqtt_client_delivery_counts(const bh_mqtt_client_t *client,
                                                 uint16_t *out_pending,
                                                 uint16_t *out_acknowledged,
                                                 uint16_t *out_failed,
                                                 uint16_t *out_uncertain);
bh_mqtt_client_state_t bh_mqtt_client_get_state(const bh_mqtt_client_t *client);
bh_mqtt_status_t bh_mqtt_client_get_last_error(const bh_mqtt_client_t *client);
```

`bh_mqtt_client_config_t` holds the transport callbacks, client identifier,
keepalive and timeout values, reconnect policy, pending capacity, subscription
capacity, application message callback/context, packet limit and caller-owned
RX/TX buffers. `bh_mqtt_client_init()` copies the callbacks, client ID and
limits; the RX/TX buffers remain caller-owned and are borrowed until
reset/re-init. `max_subscriptions` is 0 (disabled) to
`BH_MQTT_CLIENT_MAX_SUBSCRIPTIONS` (4); stored filters are copied into a fixed
64-byte buffer per entry (`BH_MQTT_SUBSCRIPTION_FILTER_MAX`).

#### Transport Callbacks

The caller supplies one `bh_mqtt_transport_t`:

| Callback | Contract |
|---|---|
| `connect(ctx)` | Non-blocking open. `OK` connected, `WOULD_BLOCK` in progress, `CLOSED`/`ERROR` failed. |
| `close(ctx)` | Closes the transport. The client calls it when it considers the transport open. May be NULL. |
| `write(ctx, data, len, written)` | Accepts 0..len bytes. A short write, `WOULD_BLOCK`, or `OK` with 0 bytes means backpressure; the client retries on a later step. |
| `read(ctx, data, cap, read_len)` | Accepts 0..cap bytes. `WOULD_BLOCK` with 0 bytes means no data now. |
| `now_ms(ctx)` | Monotonic milliseconds. The client calls it once per step and in `start()`. |

The library performs no blocking waits and no internal thread creation. The
application schedules `bh_mqtt_client_step()` from its own event loop or timer.

#### Lifecycle and Session Rules

- `DISCONNECTED`: no connection. `start()` enters `CONNECTING` and resets the
  reconnect attempt counter.
- `CONNECTING`: the transport connects, CONNECT is queued and flushed, and the
  client waits for CONNACK until `connect_timeout_ms` expires.
- `CONNECTED`: the handshake succeeded. QoS 0/1 publishing, PUBACK handling and
  keepalive are active.
- `DISCONNECTING`: DISCONNECT was queued after bytes already in the TX buffer.
  The client flushes the buffer, closes the transport and returns to
  `DISCONNECTED`.
- `FAULTED`: a protocol violation, malformed packet, or connection loss with no
  reconnect attempts left. `last_error` holds the cause. `reset()` or `start()`
  returns to a usable state.

Keepalive:

- With `keep_alive_s > 0`, the client queues PINGREQ when no TX progress has
  occurred for `keep_alive_s * 1000` ms. The PINGRESP timeout is
  `pingresp_timeout_ms`; a missing PINGRESP loses the connection with
  `BH_MQTT_ERR_TIMEOUT`.
- Only one PINGREQ is outstanding at a time. An unsolicited PINGRESP faults the
  client.
- `keep_alive_s = 0` disables keepalive.

Reconnect policy:

- `max_reconnect_attempts = 0` disables automatic reconnect.
- With a non-zero limit, a transport loss, connect timeout, PINGRESP timeout or
  rejected CONNACK schedules a reconnect in `DISCONNECTED` after a bounded
  backoff starting at `reconnect_initial_ms` and doubling up to
  `reconnect_max_ms`. The attempt counter resets on an accepted CONNACK.
- When the attempt limit is reached, the client enters `FAULTED`.
- Protocol violations (malformed frames, unexpected packets, unexpected
  PUBACK) go directly to `FAULTED` without automatic reconnect.

Delivery outcomes (clean session):

| Outcome | Meaning |
|---|---|
| `BH_MQTT_DELIVERY_PENDING` | Queued in the TX buffer or transmitted and waiting for PUBACK. |
| `BH_MQTT_DELIVERY_ACKNOWLEDGED` | Matching PUBACK was received. |
| `BH_MQTT_DELIVERY_FAILED` | Connection ended before the complete PUBLISH was handed to the transport. |
| `BH_MQTT_DELIVERY_UNCERTAIN` | The complete PUBLISH was handed to the transport, but no PUBACK arrived before connection loss. |

Because the client always requests a clean session, it does not replay pending
QoS 1 messages after a lost connection. Fully transmitted messages without
PUBACK become `UNCERTAIN`; messages not fully transmitted become `FAILED`. The
application decides whether to retry. Terminal entries stay in their slots until
`bh_mqtt_client_delivery_release()` is called, so packet identifiers are not
reused while an outcome is unreleased.

Subscriptions and resubscription:

- `subscribe()` validates the topic filter, requires `CONNECTED`, copies the
  filter into the bounded registry and queues one SUBSCRIBE with a shared
  client-originated packet identifier. The entry starts as
  `BH_MQTT_SUBSCRIPTION_PENDING` and becomes `ACTIVE` only after a SUBACK grants
  QoS 0/1 no higher than requested.
- A SUBACK return code `0x80` marks the entry `REJECTED`. A return code higher
  than requested (including `0x02` for this QoS 0/1 client) is a protocol
  violation and faults the client. Duplicate/stray SUBACKs fault with
  `BH_MQTT_ERR_UNEXPECTED_SUBACK`.
- `unsubscribe()` requires an `ACTIVE` entry, queues UNSUBSCRIBE and marks the
  entry `UNSUBSCRIBING`. A matching UNSUBACK frees the slot. Stray or duplicate
  UNSUBACKs fault with `BH_MQTT_ERR_UNEXPECTED_UNSUBACK`.
- Registry capacity is explicit: `subscribe()` returns
  `BH_MQTT_ERR_EXHAUSTED` when no slot is available and
  `BH_MQTT_ERR_BUFFER_TOO_SMALL` when the filter exceeds 64 bytes. Terminal
  entries (`REJECTED`, `INTERRUPTED`, `STALE`) can be cleared with
  `subscription_clear()` or reused by subscribing the same filter again.
- When a connection ends (transport loss, timeout, fault, failed CONNACK or
  graceful DISCONNECT), all broker subscription state is invalidated: active
  entries become `STALE` and in-flight SUBSCRIBE/UNSUBSCRIBE transactions become
  `INTERRUPTED`. Packet identifiers for interrupted transactions are released.
- Reconnect uses the existing bounded backoff. This client requests clean
  sessions only, so it does not claim persistent sessions and does not claim
  old subscriptions survived. Resubscription is explicit: the application
  inspects states/counts after reconnect and calls `subscribe()` again. No
  subscription is reported active before a new successful SUBACK.

Incoming message dispatch:

- Incoming QoS 0 and QoS 1 PUBLISH packets are decoded and passed to the
  optional `on_message(app_ctx, &msg)` callback. Fragmented packets and
  multiple packets in one transport read are supported by the stream layer.
- Application acceptance is a handoff decision, distinct from durable storage
  or successful physical action. The callback receives topic/payload views
  into the client RX buffer, valid only during the callback; it must copy data
  it needs to keep.
- `BH_MQTT_RX_ACCEPTED`: the application owns the message. For QoS 1, the
  client queues a PUBACK (echoing the server-originated packet identifier)
  before consuming the packet and flushes it on this or a later step.
- `BH_MQTT_RX_NO_CAPACITY`: temporary receive backpressure. The client leaves
  the packet unconsumed in the bounded stream buffer, does not PUBACK it, stops
  reading more RX data and retries the callback on later steps. No acknowledged
  message is silently discarded; if capacity never frees, RX stays bounded
  and backpressured.
- `BH_MQTT_RX_REJECTED`: the packet is consumed without PUBACK, so a broker
  may redeliver a QoS 1 message later. With no callback configured, QoS 0 is
  dropped and QoS 1 is not acknowledged.
- If the TX buffer cannot hold a 4-byte PUBACK (transport backpressure), the
  client holds the unconsumed QoS 1 packet and retries after TX drains.
- QoS 1 is at-least-once for the application. Duplicate/DUP messages can invoke
  the callback more than once and are acknowledged again; the library does not
  claim exactly-once application execution. Applications that need idempotence
  must key on message content or use their own deduplication.
- Callbacks are invoked one packet at a time with no recursion. Mutating client
  calls (step, publish, subscribe, unsubscribe, disconnect, reset, delivery
  release, subscription clear) return `BH_MQTT_ERR_INVALID_STATE` while a
  callback is running. Query calls are allowed. The client is not reentrant.

Partial writes and backpressure:

- Outgoing packets are copied into the caller-owned TX buffer when queued. The
  client advances only by the number of bytes the transport accepted and retries
  the rest on later steps.
- `publish_qos1()` returns `BH_MQTT_ERR_BUFFER_TOO_SMALL` when the packet does
  not fit or `BH_MQTT_ERR_EXHAUSTED` when all pending slots are in use.
- QoS 0 PUBLISH and control packets are not retried or reported as deliveries.

## Buffer Ownership and Memory Requirements

- The portable library has no `malloc`/`free`, no POSIX calls, no OS
  dependency, no threads and no global mutable state. It uses only
  `<stdint.h>`, `<stdbool.h>` and `<stddef.h>`.
- Callers own the client object, the pending table (inside the client object),
  the RX/TX byte buffers and the codec output buffers. `bh_mqtt_client_init()`
  borrows the RX/TX buffers. Each client instance is independent; multiple
  clients can run side by side with separate state and buffers.
- `publish_qos0()` and `publish_qos1()` copy the complete packet into the TX
  buffer before returning, so the caller may reuse the topic/payload buffers
  immediately.
- Decoded PUBLISH/CONNACK/stream views borrow pointers from the input/stream
  buffer; they remain valid only while that buffer is unchanged.
- The stream buffer capacity must be at least `max_packet_size` and at least 5
  bytes. The TX buffer must hold `max_packet_size` and the CONNECT packet (at
  most 37 bytes for a 23-byte client ID).
- Pending QoS 1 capacity is configurable from 1 to `BH_MQTT_CLIENT_MAX_PENDING`
  (8) slots per client. Subscription capacity is configurable from 0 to
  `BH_MQTT_CLIENT_MAX_SUBSCRIPTIONS` (4) entries per client; each entry embeds
  a 64-byte filter buffer (`BH_MQTT_SUBSCRIPTION_FILTER_MAX`). No extra heap or
  payload queue is allocated: when application capacity is unavailable, the
  client keeps one unconsumed packet in the caller-owned stream buffer.

Measured object sizes on the x86_64 host with GCC 13.3.0:

| Type | Size (bytes) |
|---|---|
| `bh_mqtt_fixed_header_t` | 24 |
| `bh_mqtt_connect_t` | 24 |
| `bh_mqtt_connack_t` | 2 |
| `bh_mqtt_publish_t` | 40 |
| `bh_mqtt_incoming_publish_t` | 40 |
| `bh_mqtt_rx_message_t` | 40 |
| `bh_mqtt_stream_packet_t` | 40 |
| `bh_mqtt_stream_t` (excluding caller buffer) | 72 |
| `bh_mqtt_pending_entry_t` | 6 |
| `bh_mqtt_subscription_entry_t` (64-byte filter buffer) | 72 |
| `bh_mqtt_client_t` (stream state, 8 pending slots, 4 subscription entries) | 784 |

Session storage for a client with 512-byte RX and TX buffers:

| Item | Bytes |
|---|---|
| `bh_mqtt_client_t` (state, stream state, pending table, TX markers, 4 subscription entries) | 784 |
| RX byte buffer | 512 |
| TX byte buffer | 512 |
| **Total caller-owned storage** | **1808** |

Subscriptions increased the client object from 480 bytes (BH-IND-003B) to 784
bytes (+304 bytes): four 72-byte registry entries plus callback/context and
flags. No other caller storage is required for subscriptions or incoming
dispatch.

No heap is used. Stack use is bounded by fixed local objects: one fixed-header
struct, one 64-byte read chunk in the client step, and small Remaining
Length/byte temporaries per call. No recursion and no variable-length arrays are
used.

## Host Commands

The host test runner and demo run on Linux, macOS, and WSL2. Run from the
repository root. On Windows, use WSL; the portable C sources can also be
compiled by a C11 Windows compiler, but the shell runner itself requires bash.
`core/stacks/CMakeLists.txt` registers `bharatos_stack_mqtt` with the same
freestanding convention as the Modbus and SCPI stacks.

```bash
# Isolated host tests (codec, stream parser, client state machine, randomized malformed input)
bash quality/tests/host/protocols/mqtt/run_host_tests.sh

# Same tests with ASan and UBSan
bash quality/tests/host/protocols/mqtt/run_host_tests.sh --sanitize

# Host-only loopback acknowledged telemetry demonstration (builds the example if needed)
python3 core/stacks/mqtt/examples/telemetry_demo/run_telemetry_demo.py
# Or choose the number of simulated samples (1..100)
python3 core/stacks/mqtt/examples/telemetry_demo/run_telemetry_demo.py 5

# Manual build of the host demo against the portable library
cc -std=c11 -O2 -Wall -Wextra -Werror -Icore/stacks/include \
  core/stacks/mqtt/mqtt_codec.c core/stacks/mqtt/mqtt_stream.c \
  core/stacks/mqtt/mqtt_client.c \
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
| Codec + stream + client host tests | `CC=gcc bash quality/tests/host/protocols/mqtt/run_host_tests.sh` | PASS (3/3 binaries) |
| Same with ASan + UBSan | `CC=gcc bash quality/tests/host/protocols/mqtt/run_host_tests.sh --sanitize` | PASS (3/3 binaries) |
| Bidirectional host telemetry fixture | `CC=gcc python3 core/stacks/mqtt/examples/telemetry_demo/run_telemetry_demo.py 3` | PASS (3 QoS 1 telemetry packets acknowledged, config SUBSCRIBE/SUBACK, incoming QoS 1 config PUBLISH/PUBACK, UNSUBSCRIBE/UNSUBACK, DISCONNECT) |
| Freestanding compile host GCC | `gcc -std=c11 -Os -ffreestanding -fno-builtin -Wall -Wextra -Werror -Icore/stacks/include -c ...` | PASS (all 3 modules, data/BSS 0) |
| Cross-compile ARM64/ARM32/RISC-V 64/RISC-V 32 | Attempted toolchain lookup (`aarch64-*`, `arm-*`, `riscv*-*`, `clang`) | NOT RUN / BLOCKED (no cross toolchains installed; only host GCC 13.3) |
| Native Bharat-OS runtime / QEMU boot | - | NOT RUN (no native transport or target includes MQTT) |
| Full repository five-target QEMU matrix | - | NOT RUN for this host-only protocol library |
| Public or independent broker interoperability | - | NOT RUN (no Mosquitto or other broker installed; local loopback fixture only) |

Covered test cases:

- Known-good MQTT 3.1.1 packet vectors for CONNECT, CONNACK, QoS 0 PUBLISH,
  QoS 1 PUBLISH (DUP/RETAIN flags), PUBACK, PINGREQ, PINGRESP and DISCONNECT.
- Remaining Length boundaries from 0 through 268435455, plus 5-byte and
  non-minimal malformed encodings.
- CONNECT validation: invalid client IDs, 24-byte client ID, unsupported
  persistent session, exact output capacity.
- CONNACK validation: accepted/rejected codes 0..5, reserved bits, invalid
  header flags, wrong length, truncation, trailing bytes.
- PUBLISH validation: invalid UTF-8, wildcards, empty/oversized topic,
  truncated topic, QoS 2 rejection, DUP with QoS 0, length overflow.
- Stream fragmentation at every byte boundary, fragmented Remaining Length,
  combined packets, arbitrary chunks, capacity exhaustion, guard bytes,
  malformed framing, oversized declared lengths, unsupported types/QoS,
  latched faults, reset/recovery, client-mode stream acceptance and rejection,
  peek/consume lifetime and SUBACK/UNSUBACK/PUBLISH client-mode packets.
- Codec vectors for SUBSCRIBE/SUBACK and UNSUBSCRIBE/UNSUBACK, PUBACK encoding
  and incoming QoS 0/1 PUBLISH decoding; topic-filter wildcard rules (`+`,
  `#`, valid and invalid placements), malformed UTF-8, non-zero packet IDs,
  invalid SUBACK return codes, truncation and trailing bytes.
- Subscriptions: successful SUBSCRIBE/SUBACK, rejected subscription `0x80`,
  valid single/multi-level wildcard filters, invalid filters, capacity
  exhaustion and slot reuse, successful UNSUBSCRIBE/UNSUBACK, duplicate/stray
  SUBACK and UNSUBACK, invalid return codes, over-granted QoS, multi-code
  SUBACK and bad fixed-header flags.
- Incoming messages: QoS 0 dispatch, QoS 1 dispatch and PUBACK, byte-by-byte
  fragmentation, multiple packets in one read, duplicate/DUP QoS 1 delivery
  (at-least-once), application receive backpressure (`NO_CAPACITY`) without
  PUBACK or silent loss, explicit rejection without PUBACK, callback reentrancy
  refusal, and pending PUBACK flush after transport backpressure.
- Identifier coordination and namespaces: shared client-originated IDs across
  QoS 1 PUBLISH, SUBSCRIBE and UNSUBSCRIBE with live-ID collision skipping;
  server-originated incoming PUBLISH IDs independent from client transaction
  IDs.
- Connection loss while SUBSCRIBE/UNSUBSCRIBE are pending (`INTERRUPTED`),
  active subscription invalidation (`STALE`), bounded reconnect, explicit
  resubscription with no automatic replay, and graceful-disconnect
  invalidation.
- Client lifecycle: successful connection, rejected CONNACK, clean-session
  `session_present` rejection, connect timeout, CONNACK timeout, graceful
  DISCONNECT, FAULTED and reset recovery.
- Client transport: byte-by-byte fragmented CONNACK/PUBACK/PINGRESP, partial
  writes and backpressure, transport failure during partial transmission
  (`FAILED`), connection loss after complete transmission (`UNCERTAIN`).
- Client QoS 1: packet encoding, non-zero packet id, PUBACK acknowledgement,
  invalid/duplicate/unexpected PUBACK, packet-id rollover across 65535 and
  collision skip of a live id, pending-slot exhaustion, TX buffer capacity
  exhaustion, malformed frame rejection.
- Keepalive: PINGREQ timing, traffic delaying PINGREQ, PINGRESP timeout,
  unsolicited PINGRESP, keepalive disabled.
- Reconnect: bounded attempts, exponential backoff, attempt exhaustion,
  recoverable loss and recovery with no automatic message replay, independent
  client instances.
- Bounded deterministic randomized malformed input (5000 iterations across
  random chunking and guard bytes) plus 500 randomized valid PUBLISH round-trips.
- ASan and UBSan runs of all three test binaries.

### Host Bidirectional Telemetry Demonstration

`mqtt_energy_telemetry_demo` uses the client state machine over a loopback-only
fixture with client ID `bhmeterm01`. It sends a clean-session CONNECT, receives
CONNACK, subscribes to `bharat/energy/meter01/config` at QoS 1 and waits for
SUBACK, then publishes synthetic energy-meter samples at QoS 1 on topic
`bharat/energy/meter01/telemetry`, waiting for each PUBACK and reporting
`DEMO: ACKNOWLEDGED`. The fixture injects one synthetic QoS 1 configuration
message on the subscribed topic; the client validates that it is simulated and
carries a reporting interval of 1..60 seconds, acknowledges it with PUBACK,
reports `DEMO: CONFIG_UPDATED`, then unsubscribes (waiting for UNSUBACK) and
sends DISCONNECT. The fixture uses its own independent Python MQTT parser and
checks SUBSCRIBE/UNSUBSCRIBE packets, QoS 1 flags, non-zero unique packet
identifiers, the config PUBACK, simulated markers and telemetry fields. The
configuration only updates a simulated reporting interval in the demo; it is
never connected to hardware control, actuators or privileged operations.

The payload is clearly labelled as simulated and includes source, sample index,
voltage, current, active/apparent power, power factor, frequency, and
temperature:

```json
{"simulated":true,"source":"synthetic_meter","sample":1,"voltage_v":231.0,"current_a":5.000,"active_power_w":1131,"apparent_power_va":1155,"power_factor":0.98,"frequency_hz":49.98,"temperature_c":28.5}
```

Observed lines from the passing run (`--count 3`):

```text
DEMO: CONNECTED (simulated telemetry, host fixture, QoS 1)
DEMO: SUBSCRIBED filter=bharat/energy/meter01/config packet_id=1 granted_qos=1
DEMO: QUEUED sample=1 packet_id=2 bytes=201
DEMO: ACKNOWLEDGED sample=1 packet_id=2 bytes=201
DEMO: CONFIG_UPDATED reporting_interval_s=5 source=synthetic_broker
DEMO: QUEUED sample=2 packet_id=3 bytes=201
DEMO: ACKNOWLEDGED sample=2 packet_id=3 bytes=201
DEMO: QUEUED sample=3 packet_id=4 bytes=201
DEMO: ACKNOWLEDGED sample=3 packet_id=4 bytes=201
DEMO: UNSUBSCRIBED filter=bharat/energy/meter01/config packet_id=5
DEMO: DISCONNECT
PASS: host MQTT fixture received and acknowledged 3 QoS 1 PUBLISH packets on bharat/energy/meter01/telemetry from client bhmeterm01 (synthetic telemetry, packet ids [2, 3, 4]); config subscribed (SUBSCRIBE id 1), config PUBLISH qos1 id 16385 acknowledged and unsubscribed (UNSUBSCRIBE id 5)
```

This is simulated host telemetry and simulated configuration, not a measurement
from physical hardware and not a native Bharat-OS network connection. The
fixture is a minimal single connection test peer, not a production broker;
interoperability with an independent broker remains NOT RUN.

## Memory and Code Footprint

Measured on the x86_64 host with GCC 13.3.0:
`gcc -std=c11 -Os -ffreestanding -fno-builtin -Wall -Wextra -Werror`.

| Object | Text (bytes) | Data (bytes) | BSS (bytes) |
|---|---|---|---|
| `mqtt_codec.o` | 5398 | 0 | 0 |
| `mqtt_stream.o` | 1240 | 0 | 0 |
| `mqtt_client.o` | 8161 | 0 | 0 |
| **Total library** | **14799** | **0** | **0** |

The library has no writable static data. Session memory is caller-owned as
listed in the Buffer Ownership section (784-byte client object plus the
caller's RX/TX buffers). Compared with the BH-IND-003B build (9868 bytes text,
480-byte client, 1504-byte session storage), BH-IND-003C adds 4931 bytes of
text, 304 bytes of client state and 304 bytes of session storage for the
subscription/dispatch code and four-entry bounded registry. No heap is used
and no large fixed tables were added.

### Representative Operation Costs (Host Only)

Measured with a temporary host benchmark (`gcc -O2`, x86_64 GCC 13.3.0) using
an in-memory fake transport and no network. These numbers include host
compiler/libc effects and are not target timings or network latency:

| Operation | Iterations | Measured cost |
|---|---|---|
| `bh_mqtt_encode_subscribe` (5-byte filter, QoS 1) | 1,000,000 | 34.2 ns/op |
| `bh_mqtt_decode_suback` (one return code) | 1,000,000 | 16.3 ns/op |
| `bh_mqtt_encode_unsubscribe` (5-byte filter) | 1,000,000 | 28.4 ns/op |
| `bh_mqtt_encode_puback` | 1,000,000 | 2.9 ns/op |
| `bh_mqtt_decode_publish` (incoming QoS 1, 3-byte topic, 2-byte payload) | 1,000,000 | 27.4 ns/op |
| Client SUBSCRIBE + SUBACK + UNSUBSCRIBE + UNSUBACK cycle | 200,000 | 488.1 ns/cycle |
| Client incoming QoS 1 dispatch + callback + PUBACK step | 200,000 | 134.9 ns/cycle |

Earlier BH-IND-003B baseline costs (codec encode/decode and QoS 1 delivery
cycle) were measured on the earlier build and were not re-benchmarked in this
pass. The numbers above include host compiler/libc effects and are not target
timings or network latency.

## Known Limitations

- Only the MQTT 3.1.1 subset listed above is implemented. QoS 2, persistent
  sessions, will, authentication, TLS, and MQTT 5 are out of scope.
- The client handles clean sessions only and never replays pending QoS 1
  messages automatically after connection loss. Applications must inspect
  `FAILED`/`UNCERTAIN` outcomes and choose their own retry policy.
- Subscriptions are clean-session only. On connection end, active entries become
  `STALE` and in-flight transactions become `INTERRUPTED`; the application must
  explicitly resubscribe after reconnect. The client does not claim persistent
  sessions or automatic resubscription.
- QoS 1 delivery to the application is at-least-once. Duplicate/DUP messages
  can reach the callback more than once and are acknowledged again; the library
  does not claim exactly-once application execution. Application acceptance
  means ownership handoff, not durable storage or successful physical action.
- Incoming message capacity is supplied by the application callback. Returning
  `BH_MQTT_RX_NO_CAPACITY` holds one unconsumed packet in the bounded stream
  buffer and stops RX progress until capacity returns; there is no separate
  payload queue. Callback pointers are valid only during the callback.
- SUBSCRIBE/UNSUBSCRIBE support one topic filter per packet. The registry holds
  at most `BH_MQTT_CLIENT_MAX_SUBSCRIPTIONS` (4) entries per client, and stored
  filters are limited to `BH_MQTT_SUBSCRIPTION_FILTER_MAX` (64) bytes.
- The pending table size is a compile-time maximum of 8 slots per client, with
  a configurable active limit from 1 to 8. Each client must have its own RX/TX
  buffers and transport context.
- `bh_mqtt_client_disconnect()` does not wait for outstanding PUBACKs; it
  queues DISCONNECT after bytes already in the TX buffer. Unacknowledged
  deliveries become `UNCERTAIN` or `FAILED` when the transport closes.
- No native Bharat-OS networking integration or transport exists yet. The
  library is a protocol foundation only; this PR does not claim native runtime
  qualification.
- The host telemetry example uses POSIX loopback sockets outside the portable
  library. It is not a network service and is not compiled into any target.
- The host fixture is a minimal single-connection test peer, not an
  interoperable or hardened broker. No independent MQTT broker was available,
  so public broker interoperability is NOT RUN.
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

The library is transport-independent. A future native MQTT client service
(Separate from this PR) should:

1. Implement `bh_mqtt_transport_t` over the Bharat netstack (TCP) and drive
   `bh_mqtt_client_step()` from a native service event loop.
2. Pass monotonic Bharat time through `now_ms`; no spin-count waits.
3. Keep capabilities, endpoint IPC and netstack service wiring in a separate
   userland service layer, with bounded buffers and no heap in the protocol
   path.
4. Add native runtime/QEMU markers and evidence before any native MQTT
   qualification claim, and qualify a real broker separately from the host
   fixture.
5. Keep the pack component `exists: false` until a native gateway has proof
   markers and target integration.

## Integration Note

`BH-IND-003C` extends `core/stacks/include/bharat/stacks/mqtt/mqtt.h`,
`core/stacks/include/bharat/stacks/mqtt/mqtt_client.h`,
`core/stacks/mqtt/mqtt_codec.c`, `core/stacks/mqtt/mqtt_stream.c`,
`core/stacks/mqtt/mqtt_client.c`, the existing MQTT host tests and runner, the
host telemetry demo and fixture, and this documentation within the
`core/stacks/mqtt/**`, `quality/tests/host/protocols/mqtt/**` and
`docs/protocols/mqtt.md` MQTT areas. It does not modify `core/kernel/`,
`core/arch/`, `core/hal/`, scheduler/process/VM/TLB/capability code, syscall
ABI, CAN/ISO-TP/UDS, existing Modbus code, target YAML, Nirmaan, ELF footprint
tooling, embedded linker scripts, GUI/personality implementations, product
builder, SBOM/provenance/vulnerability tooling, pack resolution, or shared host
CMake files. Native networking integration, TLS, authentication, persistent
sessions, MQTT 5 and QoS 2 remain future tasks.
