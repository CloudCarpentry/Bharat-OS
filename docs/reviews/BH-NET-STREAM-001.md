---
title: "BH-NET-STREAM-001 / BH-IND-003D1 Native TCP Stream Reliability and Transport Readiness"
status: Active
owner: Networking Working Group
last_updated: 2026-12-29
tags:
  - docs
  - reviews
  - networks
  - tcp
  - mqtt
see_also:
  - ../protocols/mqtt.md
  - ../../core/services/netstack/TCP_FEATURE_STATUS.md
---

# BH-NET-STREAM-001 / BH-IND-003D1

Native TCP stream reliability improvements and MQTT transport readiness review.

## 1. Scope and Authority

- Authoritative forward data plane: `core/services/netstack/` (IPv4, TCP state
  machine, socket table, UDP, bounded retransmission, netstack IPC handler).
- `core/services/network/netstack/` is an unwired prototype scaffold. It was
  inspected and left unchanged; the two trees are not merged or reorganized by
  this change.
- `core/services/netstack/src/main.c` is the production daemon entry point. It
  currently starts a scaffold polling loop and does not integrate the socket IPC
  handler.
- No kernel, architecture, scheduler, allocator, capability, syscall, driver,
  board or CI files are changed.
- No request or response wire layout changed. `netstack_ipc_req_t` remains 280
  bytes and `netstack_ipc_resp_t` remains 276 bytes; opcodes 1..8 and the
  256-byte IPC payload limit are unchanged.
- New negative status values extend the existing 32-bit `status` field only.
  Repeated `NETSTACK_OP_SOCKET_CONNECT` calls provide bounded connection
  progress without adding an opcode or changing the wire ABI.

## 2. Original Defects Found

1. **False connect success.** `NETSTACK_OP_SOCKET_CONNECT` returned
   `NETSTACK_IPC_OK` immediately after `tcp_connect()` put the socket in
   `SYN_SENT`. A client could treat connection initiation as transport
   establishment.
2. **Silent TCP receive overflow.** `ipc_rx_callback()` broke out of the copy
   loop when the 512-byte IPC RX ring was full. The TCP layer had already
   advanced `RCV.NXT` and sent an ACK for the full segment, so accepted stream
   bytes were discarded while the connection still appeared healthy.
3. **Empty receive collapsed all states to `ERR_AGAIN`.** Peer FIN, RST,
   connect timeout, refused connection and local close were not distinguishable
   through `SOCKET_RECV`.
4. **Send failures collapsed to one state.** `SOCKET_SEND` mapped every
   `tcp_tx()` failure to `NETSTACK_IPC_ERR_STATE`; destination mismatch and
   temporary retransmission-pool backpressure were not distinguished.
5. **No post-establishment RST phase distinction.** `tcp_rst_received` alone
   could not tell a pre-establishment refusal from a peer reset after the
   connection was established.

## 3. Implemented Stream Semantics

### 3.1 Connection progress

- First `SOCKET_CONNECT` validates the destination, starts the handshake and
  records the requested peer in per-socket IPC metadata.
- Repeated `SOCKET_CONNECT` for the same destination polls progress without
  starting another handshake. A different destination returns
  `NETSTACK_IPC_ERR_INVALID`.
- `tcp_was_established` is latched when TCP reaches `ESTABLISHED`, so a later
  RST is reported as peer reset, while a RST during `SYN_SENT` is reported as
  refused.

| Result | IPC status |
|---|---|
| Handshake still in progress (`SYN_SENT`, `SYN_RECEIVED`) | `NETSTACK_IPC_ERR_AGAIN` |
| Established / half-closed / closing states | `NETSTACK_IPC_OK` |
| Refused before establishment | `NETSTACK_IPC_ERR_REFUSED` |
| Retransmission timeout | `NETSTACK_IPC_ERR_TIMEOUT` |
| Peer reset after establishment | `NETSTACK_IPC_ERR_RESET` |
| Locally closed or stale socket | `NETSTACK_IPC_ERR_STATE` |

### 3.2 TCP receive reliability

- TCP IPC sockets use a new optional `tcp_rx_deliver` callback instead of the
  void UDP-style callback. The callback copies the longest prefix that fits in
  the bounded 512-byte ring and returns the number of accepted bytes plus the
  remaining receive window.
- `tcp_rx()` advances `RCV.NXT` only by bytes accepted by the callback. The
  unaccepted tail is left unacknowledged; the ACK advertises the reduced or
  zero window, so the peer retransmits it instead of the stack silently
  dropping it.
- When the application drains buffered data with `SOCKET_RECV`,
  `tcp_advertise_window()` emits a window-update ACK with the new free
  capacity.
- Accepted bytes stay in stream order across wraparound and partial reads.
- Buffered bytes are returned before orderly EOF. A peer FIN moves the socket
  to `CLOSE_WAIT`; `SOCKET_RECV` returns `OK` while bytes remain and
  `NETSTACK_IPC_ERR_EOF` after the buffer is drained.
- UDP keeps its existing bounded datagram-drop callback behavior.

Remaining receive limits: no out-of-order reassembly, no periodic zero-window
persist probe, and window-update ACKs are not retransmitted independently. A
lost window update relies on later peer traffic/probes; this is follow-up work.

### 3.3 Send semantics

`tcp_tx_ex()` keeps the old `tcp_tx()` 0/-1 contract for existing callers while
providing detailed results to the IPC handler:

| Condition | TCP result | IPC status |
|---|---|---|
| Accepted and emitted | `TCP_TX_OK` | `NETSTACK_IPC_OK` |
| Retransmission pool exhausted | `TCP_TX_ERR_BACKPRESSURE` | `NETSTACK_IPC_ERR_AGAIN` |
| Not established / local shutdown state | `TCP_TX_ERR_STATE` | `NETSTACK_IPC_ERR_STATE` |
| Wrong peer, zero address/port, invalid length | `TCP_TX_ERR_INVALID` | `NETSTACK_IPC_ERR_INVALID` |
| Refused before establishment | `TCP_TX_ERR_REFUSED` | `NETSTACK_IPC_ERR_REFUSED` |
| Peer reset | `TCP_TX_ERR_RESET` | `NETSTACK_IPC_ERR_RESET` |
| Retransmission timeout | `TCP_TX_ERR_TIMEOUT` | `NETSTACK_IPC_ERR_TIMEOUT` |
| Local transmit-path failure | `TCP_TX_ERR_TRANSPORT` | `NETSTACK_IPC_ERR_TRANSPORT` |

A non-OK result always reports `data_len == 0`. The existing 256-byte IPC
payload bound is unchanged. TCP send requests are accepted fully or rejected
with explicit backpressure; no failed request is reported as transmitted.

### 3.4 Ownership, capabilities and stale IDs

The existing checks are preserved: non-zero caller identity, required
capability right, socket table bounds, owner match, non-zero generation match
and rejection of closed/reused sockets. No direct user access to the socket
table is added. Caller identity and rights still must come from the
kernel-delivered IPC envelope in production.

## 4. MQTT Transport Compatibility Mapping

Contract source: `core/stacks/include/bharat/stacks/mqtt/mqtt_client.h`.
The client calls `connect` again on each step while it returns `WOULD_BLOCK`,
accepts short writes, and treats `read`/`write` errors as transport loss.

| MQTT callback | Native mapping | Status mapping |
|---|---|---|
| `connect(ctx)` | Call `SOCKET_CONNECT` with the socket handle, generation and broker address. First call starts the handshake; later calls poll. | `OK`→`BH_MQTT_IO_OK`; `AGAIN`→`BH_MQTT_IO_WOULD_BLOCK`; `REFUSED`/`TIMEOUT`/`RESET`→`BH_MQTT_IO_CLOSED` or `ERROR`; `STATE`→`CLOSED`. |
| `write(ctx, data, len, written)` | Send chunks up to `NETSTACK_IPC_MAX_PAYLOAD` (256 bytes) with `SOCKET_SEND`. Accumulate accepted chunks into `*written`. | `OK`→advance `*written` by `resp.data_len`; `AGAIN`→`WOULD_BLOCK` with bytes accepted so far; `RESET`/`REFUSED`/`TIMEOUT`/`STATE`→`CLOSED`; `TRANSPORT`/`INVALID`→`ERROR`. |
| `read(ctx, data, cap, read_len)` | Read up to `min(cap, 256)` bytes with `SOCKET_RECV`. | `OK`→copy `resp.data_len` bytes, return `OK`; `AGAIN`→`WOULD_BLOCK` with `*read_len = 0`; `EOF`→`CLOSED` only after buffered bytes are drained; `RESET`/`REFUSED`/`TIMEOUT`/`STATE`→`CLOSED`; `TRANSPORT`→`ERROR`. |
| `close(ctx)` | Call `SOCKET_CLOSE`; TCP attempts graceful FIN. | Ignore output status; metadata is cleared and subsequent operations fail with `STATE`. |
| `now_ms(ctx)` | Use native monotonic time (`bh_time_get(BH_CLOCK_MONOTONIC)` in the service, or the caller-provided native clock). | Return milliseconds; never read `req` fields or substitute POSIX time. |

### 4.1 Adapter decision and blockers

No production MQTT transport adapter is added in this PR. The IPC stream
semantics are now sufficient for an adapter, but the native runtime endpoint is
not reachable, so an adapter would only be test glue and must not be reported as
native MQTT integration. Native MQTT remains **NOT RUN / BLOCKED** until these
items are completed in follow-up work:

1. **IPC registration and reachability.** `netstack_ipc_handle()` /
   `netstack_ipc_init()` currently have no production callers; they are only
   called by host tests. `main.c` does not initialize the handler, register a
   service endpoint on `BHARAT_SVC_NETSTACK_CHANNEL`, or receive envelopes.
2. **Authenticated caller/rights source.** Production dispatch must populate
   `netstack_ipc_caller_t` from the kernel-authenticated IPC envelope. Tests use
   literal caller structs; no production adapter may fabricate caller identity.
3. **Real driver path.** `netstack_stubs.c` supplies no-op `virtio_net_*`
   implementations and `driver_virtio_adapter.c` uses a mock/NULL device path.
   No real NIC RX/TX packet path is linked in the current service.
4. **Service event loop.** `main.c` busy-polls the stub driver and
   `tcp_timer_tick()` in an unbounded loop with no idle wait, event wait, or
   service dispatch. DHCP/DNS services are not initialized there.
5. **Target/runtime integration.** QEMU target YAMLs attach virtio-net devices,
   but no target YAML was found that launches the netstack service with an IPC
   client and MQTT; native QEMU network execution is not demonstrated.
6. **Remaining TCP work.** Out-of-order reassembly, congestion/send-window
   enforcement, dynamic RTT, and zero-window persist/window-update retransmit.

Follow-up integration sequence: wire authenticated IPC dispatch and service
loop, replace the stub driver with the real virtio-net path, verify native
external TCP I/O in QEMU, then add a capability-checked MQTT transport adapter
over the socket handle/generation contract. Do not substitute POSIX sockets.

## 5. Runtime Audit

| Question | Finding |
|---|---|
| Socket IPC handler registered/reachable? | **No.** `grep` finds `netstack_ipc_handle`/`netstack_ipc_init` only in `netstack_ipc.c` and host tests; `main.c` never calls them. |
| Caller identity/rights from authenticated envelope? | **No production path.** Tests pass explicit `netstack_ipc_caller_t`; no production envelope decoder calls the handler. |
| Driver path real or stubbed? | **Stubbed.** `netstack_stubs.c` `virtio_net_init/probe/bind/start/tx/poll` are no-ops; adapter uses mock/NULL device. |
| Packet processing, timers and progress execute? | `tcp_timer_tick()` is called from `main.c`, but no real RX packets enter the stack; connection progress in this PR is verified in host tests only. |
| Idle behavior? | Busy polling loop; no sleep/wait/event block. |
| QEMU targets launch components? | Target YAMLs attach virtio-net devices; no target wiring for netstack IPC endpoint/auth service/MQTT was found. Native runtime: **NOT RUN**. |

## 6. Tests and Evidence

New focused suite: `quality/tests/host/test_netstack_stream.c` registered as
`host_test_netstack_stream` in `quality/tests/host/CMakeLists.txt`. It calls the
actual `netstack_ipc_handle()` and TCP state machine with a synthetic peer via
the TCP output hook and injected TCP segments. These are **direct
service-handler tests**, not real native IPC or external network tests.

| # | Required coverage | New/existing test evidence |
|---|---|---|
| 1 | Initiation vs establishment | `test_connect_progress`: first/duplicate CONNECT return `AGAIN`, SYNACK transitions to `OK`; stream suite PASS. |
| 2 | Failure and timeout | `test_connect_refused_timeout_reset`: SYN_SENT RST→`REFUSED`, bounded retries→`TIMEOUT`; PASS. |
| 3 | Peer reset | Same test: established RST→`RESET` for CONNECT/SEND/RECV; PASS. |
| 4 | Partial writes / send backpressure | `test_send_semantics`: retransmission pool exhaustion→`AGAIN` with `data_len == 0`, transport failure→`TRANSPORT`, wrong dest→`INVALID`; PASS. |
| 5 | Partial reads | `test_partial_wrap_fragmentation` 4+6 byte reads; PASS. |
| 6 | RX ring wraparound | Same test 300+350-byte stream across wrapped head/tail; PASS. |
| 7 | RX buffer exhaustion | `test_rx_exhaustion_flow_control`: 700-byte segment accepted only to 512-byte capacity, window 0, peer retry refused without drop, recovery after read; PASS. |
| 8 | No silent stream corruption | Exhaustion/wraparound/MQTT tests compare every byte against generated pattern; PASS. |
| 9 | Buffered data then EOF | `test_buffered_data_then_eof`: 100 bytes delivered, then `EOF`; CLOSE_WAIT write; local close→`STATE`; PASS. |
| 10-12 | Unauthorized, missing rights, stale generation | Existing `quality/tests/host/test_netstack_ipc.c` PASS; `test_multiple_sockets_and_security` adds TCP cross-caller, missing SEND/RECV rights, wrong generation, closed handle; PASS. |
| 13 | Multiple independent sockets | `test_multiple_sockets_and_security`: two established TCP sockets receive isolated streams; PASS. |
| 14 | Existing UDP behavior | Existing `test_netstack_ipc` UDP loopback/direct RX tests PASS; UDP callback retained. |
| 15 | Existing TCP/DNS/DHCP regressions | `test_netstack_tcp`, `test_netstack_dhcp_dns_tcp`, `test_net_dhcp_dns`, `test_netstack_phase2`, `test_netstack_boundary` PASS. |
| 16 | MQTT-sized fragmentation | `test_partial_wrap_fragmentation` 300-byte stream split {2,1,5,13,64,17,198} and read in {7,13,64,216}; PASS. |

Host environment: Linux x86_64, GCC 13.3.0. AddressSanitizer and
UndefinedBehaviorSanitizer builds of `test_netstack_ipc`,
`test_netstack_stream`, `test_netstack_tcp`, and
`test_netstack_dhcp_dns_tcp` passed. Native QEMU, external network peers,
MQTT broker interoperability, and cross-toolchain builds were **not run** in
this environment; no claim of native MQTT completion is made.

## 7. Verification Status Summary

| Check | Result |
|---|---|
| New stream regression suite | PASS (host direct handler + synthetic TCP peer) |
| Existing TCP state machine suite | PASS |
| Existing IPC/UDP/security suite | PASS |
| Existing TCP+DHCP+DNS integration suite | PASS |
| Existing DHCP/DNS and phase2/boundary suites | PASS |
| ASan + UBSan (new stream, IPC, TCP, DHCP/DNS/TCP) | PASS |
| Native QEMU / external network / broker | NOT RUN |
| Production IPC endpoint, auth envelope, real NIC driver | BLOCKED — documented above |
