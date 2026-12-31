---
title: Network Architecture
status: Draft
owner: Documentation Working Group
last_updated: 2026-04-25
tags:
  - docs
  - architecture
  - networking
see_also:
  - README.md
---
## Canonical Network Architecture Proposal

**Packet Buffer Ownership and Lifetime:**
- Buffers are allocated by the network driver/adapter via `libpacket` (`packet_alloc`).
- Upon RX, the VirtIO net driver posts pre-allocated descriptors to the RX virtqueue.
- When QEMU fills an RX descriptor, the driver passes the `packet_buf_t` to the netstack.
- The netstack processes it and eventually calls `packet_free` (or it is passed to a user app which frees it via IPC/shared memory in the future).
- For TX, the netstack allocates a buffer, fills it, and passes it to the driver. The driver puts it in the TX virtqueue. When the device completes TX, the driver frees the buffer.

**Queue Ownership:**
- The network service (netstack) has exclusive capability-based control over the virtio-net NIC queues. In the future, this will be represented by hardware MMIO caps and IOMMU policies.

**NIC-to-service notification:**
- Currently achieved via polling (or driver IRQ). In Phase 3, we will use `bh_virtio_pci_notify_queue`.

**Packet Buffer Lifecycle (BH-NET-P0-002A):**
- States: FREE -> ALLOCATED -> REFERENCED -> RELEASED -> FREE.
- `packet_alloc()` returns a descriptor with refcount 1.
- `packet_ref()` / `packet_unref()` manage shared ownership; `packet_unref()` frees only when refcount reaches zero.
- `packet_free()` releases one reference and frees only when refcount reaches zero; it does not force-free a shared buffer.
- Pool membership, alignment, and state are validated before descriptor access; foreign, misaligned, double-released, and refcount-overflow/underflow cases are counted in lightweight diagnostics.
- Raw pointers cannot detect stale ownership after a descriptor is reallocated; callers must not reuse released pointers.

**Packet Size and Bounds Validation:**
- Drivers enforce `packet_buf_t->tail_len` bounds.
- VirtIO limits descriptor len to MTU.

**Link state and service readiness:**
- The driver reports `NETDRV_STATE_STARTED` and `link_up` boolean.

**Error Propagation & Backpressure:**
- If the TX virtqueue is full, `virtio_net_tx` returns an error, and the packet is dropped (with a counter incremented). No complex queueing yet.

**TCP Sender Flow Control (BH-NET-P0-004A):**
- Sender capacity is derived from the peer advertised window minus outstanding bytes: `max(0, tcp_peer_window - (SND.NXT - SND.UNA))`. Sequence arithmetic is modular and wraparound-safe.
- The send contract remains all-or-nothing. A payload larger than available capacity returns `TCP_TX_ERR_BACKPRESSURE` and maps to `NETSTACK_IPC_ERR_AGAIN`. It does not advance `SND.NXT`, consume a retransmission slot, or alter the retained data.
- Window updates are ordered by the sequence number and acknowledgement of the last accepted update (`tcp_peer_wl1`/`tcp_peer_wl2`). Old, duplicate, reordered, or invalid acknowledgements cannot move the sender window. Contractions keep already accepted outstanding data for retransmission.
- Zero-window persist uses the existing monotonic timer and TCP poll loop. Each socket keeps a fixed configurable interval and bounded probe count. A probe reuses one retained unacknowledged byte at `SND.NXT-1` when present; with no retained data it sends a zero-length ACK probe. Probes do not fabricate payload, advance `SND.NXT`, or allocate retransmission slots. Reopening the window disarms persist. Closing, reset, or retry timeout clears all persist state.
- `tcp_next_timer_deadline()` includes persist deadlines, so the network service loop can sleep until the next protocol event without polling threads.
- Resource bounds: fixed fields per `socket_t` only; no dynamic allocation. On 64-bit host builds the added per-socket state is 32 bytes (32 sockets = 1,024 bytes static). Six global diagnostics counters add 24 bytes. Probe count and interval are bounded per zero-window episode.
- Limitations: no window scaling, selective acknowledgement, congestion control, out-of-order reassembly, or retained application send queue. Applications must retry rejected sends. Window updates with the same sequence and acknowledgement are accepted as fresh advertisements, as RFC 793 cannot order them without timestamps.

**TCP Retransmission Timing (BH-NET-P0-005A):**
- Each connection keeps fixed-point SRTT and RTTVAR (1/8 ms units) in existing per-socket state. The current RTO follows RFC 6298: `RTO = SRTT + max(G, 4*RTTVAR)`, bounded to `[TCP_MIN_RTO_MS, TCP_MAX_RTO_MS]` (200 ms to 4000 ms) with 1 ms granularity. `tcp_set_retx_config()` sets the base/initial RTO and resets the estimator; child sockets inherit the configured base.
- RTT samples come from entries acknowledged by new cumulative ACK progress and use the existing monotonic clock callback. Arithmetic uses 64-bit intermediates and saturating deadlines so clock values near `UINT64_MAX` cannot wrap. Large samples are clamped before estimator update.
- Karn's algorithm: a segment marked retransmitted (by the retransmission timer or by a retained-byte zero-window persist probe) never produces an RTT sample. Ambiguous or clock-invalid samples increment the rejected-sample counter instead of changing SRTT/RTTVAR.
- Retry timeouts apply exponential backoff capped at `TCP_MAX_RTO_MS`. A valid ACK clears timeout backoff for future sends while preserving unacknowledged entries and their deadlines. Connection close, reset, abort, and retry-limit timeout restore the base RTO and clear the estimator. Existing zero-window persist behavior and timers are unchanged.
- Diagnostics: `tcp_diagnostics_t` adds accepted RTT samples, rejected RTT samples, largest current RTO among active sockets, retransmissions, and timeout events. `tcp_get_rtt_diagnostics()` returns per-socket SRTT, RTTVAR, current RTO, sample counts, retransmissions, and timeout events.
- Resource bounds: no dynamic allocation and no timer/kernel ABI changes. Added per-socket state is 24 bytes (7 fields plus valid flag; `sizeof(socket_t)` grows from 184 to 208 bytes on 64-bit host builds, 32 sockets = 768 bytes static). Each retransmission pool entry gains a 64-bit transmit timestamp and two flags (8 bytes aligned; 32 entries = 256 bytes static). Global diagnostics add five 32-bit counters (20 bytes). No congestion-control framework or congestion window is added in this step.
- Verification evidence: host unit tests and deterministic network simulation (`quality/tests/host/test_netstack_tcp_reliability.c`) cover RFC 6298 updates across latency changes, Karn rejection, backoff/recovery/reset, RTO bounds and deadline overflow, and a 10,000-byte transfer with delay, data loss, ACK loss, duplication, and reordering. Native QEMU/runtime qualification is not claimed by host evidence.

## Socket Lifecycle Contract (BH-NET-P0-003A)

Closing a socket through IPC does not immediately destroy the underlying TCP
connection. The application handle is revoked at once, but the protocol socket
is retained until TCP reaches CLOSED.

States:

- Application-owned active socket: normal send/recv/control allowed.
- Application handle closed or revoked: no further application send/recv/control;
  IPC returns NETSTACK_IPC_ERR_STATE for all operations on the handle.
- Protocol connection still closing: TCP continues FIN/ACK, retransmission,
  TIME_WAIT and FIN_WAIT_2 handling using the retained slot.
- Protocol connection fully terminated: TCP enters CLOSED.
- Socket slot available for reuse: freed only after protocol termination (or
  bounded timeout) by tcp_timer_poll/tcp_enter_closed.

Rules:

- tcp_close initiates graceful close; on retransmission-pool exhaustion it
  returns failure and IPC reports NETSTACK_IPC_ERR_AGAIN without destroying
  the connection or freeing the slot.
- UDP close behavior is unchanged (immediate release).
- TCP half-close behavior is preserved.
- Capability ownership and generation checks are preserved; a closing handle is
  rejected immediately.
- A closing slot is never reused until protocol teardown completes.
- FIN_WAIT_2 is bounded by TCP_FIN_WAIT_2_MS (2000 ms).
- TIME_WAIT is bounded by TCP_TIME_WAIT_MS (2000 ms).
