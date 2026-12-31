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
