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

**TCP Congestion Control and Bounded Fast Recovery (BH-NET-P0-006A):**
- Per-connection state is fixed-size: byte-counted congestion window (`tcp_cwnd`), slow-start threshold (`tcp_ssthresh`), acknowledged-byte accounting, duplicate ACK counter, recovery boundary (`SND.NXT` at recovery entry), congestion-control state (`SLOW_START`, `CONGESTION_AVOIDANCE`, `RECOVERY`), recovery flag, last-send timestamp for idle restart, and bounded per-connection counters. State is initialized on connect/accept and reset on close, reset, timeout, listen setup, and socket reuse.
- Baseline follows RFC 5681 with `MSS = 1460` bytes: initial `cwnd = min(4*MSS, max(2*MSS, 4380)) = 4380` bytes, initial `ssthresh = 65535` bytes (bounded maximum). Send capacity is `available = max(0, min(peer_window, cwnd) - (SND.NXT - SND.UNA))` with modular sequence arithmetic. Payloads larger than available capacity return `TCP_TX_ERR_BACKPRESSURE` (IPC `AGAIN`) as a whole without advancing `SND.NXT`, consuming a retransmission slot, or counting as flow-control backpressure; congestion-limited rejections are counted separately.
- Slow start increases `cwnd` by `min(acked_bytes, MSS)` per progressing cumulative ACK. Congestion avoidance increases `cwnd` by `max(1, floor(acked_bytes*MSS/cwnd))`. Duplicate, stale, invalid, and window-only ACKs never increase `cwnd`. Growth is clamped to `[TCP_CC_INITIAL_CWND, TCP_CC_MAX_CWND]`. A pure advertised-window update or window reopening is not a congestion signal.
- Fast retransmit requires three qualifying duplicate ACKs: zero payload, no SYN/FIN/RST, unchanged advertised window, `ACK == SND.UNA`, and outstanding data. On the third duplicate ACK the sender sets `ssthresh = max(flight/2, 2*MSS)`, sets `cwnd = ssthresh`, records the recovery boundary, and retransmits the earliest outstanding retransmission entry in place (same pool slot, marked retransmitted for Karn). Further duplicate ACKs in the same episode do not reduce `cwnd` or retransmit again. New payload sends return explicit backpressure while recovery is active; partial ACKs retransmit the next hole and the ACK covering the recovery boundary exits recovery at `ssthresh` in congestion avoidance. This is a conservative subset: there is no duplicate-ACK cwnd inflation and no NewReno/SACK extension.
- Retransmission timeouts reduce `cwnd` to `1*MSS`, set `ssthresh = max(flight/2, 2*MSS)`, clear recovery, and preserve exponential RTO backoff bounded by `TCP_MAX_RTO_MS`. Timeouts reduce the window at most once per socket per timer poll. Zero-window persist probes reuse retained data and do not enter congestion recovery; window reopening still enforces `cwnd`; retransmission-pool exhaustion returns backpressure without changing the window; closed/reset/timed-out sockets reset transient congestion state while preserving per-connection counters until socket reuse.
- Idle restart: if a sender has been idle longer than its current RTO, the next send burst is capped at the initial congestion window.
- Diagnostics: `tcp_diagnostics_t` adds `fast_retransmits`, `recovery_episodes`, `timeout_reductions`, `cc_backpressure`, and `peak_inflight_bytes`. `tcp_get_cc_diagnostics()` exposes per-socket cwnd, ssthresh, in-flight bytes, acknowledged bytes, duplicate ACK count, fast retransmits, recovery episodes, timeout reductions, backpressure events, peak in-flight bytes, state, and recovery flag.
- Resource bounds: no dynamic allocation and no kernel/scheduler/timer/device/ABI changes. On 64-bit host builds `socket_t` grows from 208 to 264 bytes (+56 bytes per socket; 32 sockets = 1,792 bytes static). `tcp_diagnostics_t` grows by five 32-bit counters to 100 bytes; global diagnostic state adds four 32-bit counters = 16 bytes static because peak in-flight is derived per socket. The netstack TCP object (`tcp.c.o`, host debug build) grows from 22,792 to 26,415 bytes text (+3,623), 4 bytes data unchanged, and 48,788 to 48,804 bytes BSS (+16).
- Host simulation evidence (`quality/tests/host/test_netstack_tcp_reliability.c`, deterministic clock and seeded channel): 12 scenarios cover low latency without loss, high latency, single loss with fast retransmit, multiple losses, duplicate ACKs, reordering, receiver-window exhaustion, retransmission-pool exhaustion, sudden latency change, two competing connections, recovery followed by FIN/TIME_WAIT teardown, and sequence wraparound, plus negative tests for cwnd enforcement, stale/duplicate/window-update signals, zero-window persist, and idle restart. Every scenario verifies exact in-order, exactly-once delivery.
- Measured host simulation metrics (simulated time; `METRIC` lines): low-latency 60,000 B in 15 ms (4,000,000 B/s), high-latency 30,000 B in 1,350 ms (22,222 B/s), single loss 20,000 B in 190 ms (105,263 B/s, 5 retransmissions, 1 recovery, 0 timeout reductions, cwnd 4380 -> 2920 after recovery -> 7445), multiple losses 30,000 B in 330 ms (90,909 B/s, 2 recoveries), receiver-window 10,000 B in 95 ms with peak in-flight 1,000 B, sequence wraparound 25,000 B in 570 ms (43,859 B/s, wrapped sequence numbers), 1 MiB with 2% data loss, 2% ACK loss, 2% duplication, and jitter: 1,048,576 B in 81,780 ms simulated (12,821 B/s, 792 retransmissions, 379 fast retransmits, 81 recovery episodes, 337 timeout reductions, peak in-flight 7,218 B, final cwnd 1,913 B). A test-only emulated flow-only baseline (cwnd set to maximum in host test state) and the loss-free congestion-control run both completed 100,000 B in 250 ms (400,000 B/s, 0 retransmissions) because the 8,192-byte peer window was the bottleneck. These numbers are host simulation only, not native runtime claims.
- Known limitations: no out-of-order receive reassembly means conservative recovery can fall back to timeout/Go-Back-N-style retransmission after heavy loss or a sudden large RTT increase; network-duplicated ACKs and reordering can trigger spurious fast retransmits because no SACK/timestamps are available. No window scaling, CUBIC, or BBR. Native QEMU/runtime qualification is NOT_RUN for this step.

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
