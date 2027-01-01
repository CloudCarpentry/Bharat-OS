# TCP Feature Status Matrix

Updated by BH-NET-STREAM-001 (native stream reliability), BH-NET-P0-004A
(TCP sender flow control and zero-window persist), BH-NET-P0-005A
(adaptive RTT/RTO and retransmission reliability), BH-NET-P0-006A
(Reno-style congestion control and bounded fast recovery), and
BH-NET-P0-007A (bounded out-of-order reassembly and receive integrity). See
`docs/reviews/BH-NET-STREAM-001.md` for implementation and runtime evidence.

## Socket Lifecycle
- **Supported:**
  - Socket creation (`socket_create`), binding (`socket_bind`), listening with a
    bounded backlog (`tcp_listen` / `tcp_listen_backlog`), active open
    (`tcp_connect`), graceful close (`tcp_close`), and abort (`tcp_abort`).
  - Initializing TCP socket state variables (`tcp_state`, `tcp_remote_ip`,
    `tcp_remote_port`, `tcp_iss`, `tcp_irs`, `tcp_snd_una`, `tcp_seq`,
    `tcp_ack`, `tcp_window`, `tcp_peer_window`, `tcp_was_established`).
  - Multiple accept-queued children per listening socket with exact 4-tuple
    lookup before listener fallback.
  - IPC connection-progress polling through repeated
    `NETSTACK_OP_SOCKET_CONNECT`: `AGAIN` while connecting, `OK` when
    established, and explicit `REFUSED`, `TIMEOUT`, `RESET`, or `STATE` results.
    No wire layout or opcode change was required.
- **Supported (BH-NET-RUNTIME-001A host evidence):**
  - Authenticated receive-envelope validation and explicit service-right
    mapping (`netstack_auth`), compact draft control-plane dispatch
    (`netstack_transport`), bounded transfer slots (`netstack_transfer`), and
    startup identity/init checks with a bounded event loop and timer-deadline
    wait (`netstack_runtime`, `main.c`).
  - Deferred bounded loopback delivery prevents synchronous TCP re-entrancy
    in the service loop; existing synchronous loopback behavior is unchanged.
- **Missing / Future Milestones:**
  - Native runtime/QEMU execution of service startup, authenticated IPC and
    loopback remains NOT RUN (host fixture evidence only).
  - Production capability authority resolver and shared-memory transfer
    capability adapter are not wired; RTOS 64-byte endpoint profile needs the
    documented smaller control split and fails closed today.
  - `netstack_ipc_req_t`/`netstack_ipc_resp_t` remain 280/276 bytes and exceed
    all profile endpoint payload ceilings. The draft compact transport requires
    owner approval before becoming a permanent ABI; see
    `docs/reviews/BH-NET-RUNTIME-001A.md`.

## TCP States
- **Supported:**
  - All 11 RFC 793 states: `TCP_STATE_CLOSED`, `TCP_STATE_LISTEN`,
    `TCP_STATE_SYN_SENT`, `TCP_STATE_SYN_RECEIVED`, `TCP_STATE_ESTABLISHED`,
    `TCP_STATE_FIN_WAIT_1`, `TCP_STATE_FIN_WAIT_2`, `TCP_STATE_CLOSE_WAIT`,
    `TCP_STATE_CLOSING`, `TCP_STATE_LAST_ACK`, `TCP_STATE_TIME_WAIT`.
  - Three-way handshake, simultaneous open, active/passive close, simultaneous
    close, half-close (`CLOSE_WAIT` TX), and `RST` handling.
  - `tcp_was_established` distinguishes a connect-phase RST (refused) from a
    post-establishment peer reset.

## Transmission Behavior (TX)
- **Supported:**
  - Generating TCP headers with SYN, ACK, PSH, FIN, and RST flags.
  - Checksum calculation (pseudo-header and TCP payload).
  - Explicit bounds checking and overflow protection for payload length.
  - Advancing `tcp_seq` solely upon successful output transmission.
  - Permitted payload transmission in `TCP_STATE_ESTABLISHED` and
    `TCP_STATE_CLOSE_WAIT`.
  - Bounded static retransmission pool for SYN, SYN+ACK, payload (`<= 1460`
    bytes), and FIN segments with exponential backoff (capped at
    `TCP_MAX_RTO_MS`), configurable retry limit (`tcp_set_retx_config`),
    timeout close (`tcp_timed_out`), and a controllable monotonic millisecond
    clock (`tcp_set_clock`, `tcp_timer_tick`, `tcp_timer_poll`).
  - Adaptive retransmission timing (BH-NET-P0-005A): each connection keeps
    fixed-point SRTT and RTTVAR and derives a bounded RTO with the RFC 6298
    formula `RTO = SRTT + max(G, 4*RTTVAR)`, clamped to
    `[TCP_MIN_RTO_MS, TCP_MAX_RTO_MS]`. RTT samples are measured against the
    existing monotonic clock with saturating deadline arithmetic. Karn's
    algorithm rejects samples from retransmitted segments (and retained-byte
    persist probes) so ambiguous timing never corrupts the estimate. Timeouts
    apply exponential backoff, and a valid ACK or connection reset restores
    the estimator/base RTO. Zero-window persist state and probing from
    BH-NET-P0-004A are preserved.
  - Congestion control (BH-NET-P0-006A): each connection keeps a byte-counted
    congestion window (`cwnd`) and slow-start threshold (`ssthresh`) with
    conservative initial `cwnd = min(4*MSS, max(2*MSS, 4380)) = 4380` bytes
    and `MSS = 1460` bytes. Usable send capacity is the minimum of the peer
    advertised window and `cwnd`, minus in-flight bytes (`SND.NXT - SND.UNA`).
    Slow start grows `cwnd` by at most one MSS per valid cumulative ACK;
    congestion avoidance grows it by `acked*MSS/cwnd` (at least 1 byte).
    Three qualifying duplicate ACKs (no payload, no SYN/FIN/RST, unchanged
    advertised window, same SND.UNA, outstanding data) trigger one fast
    retransmit of the earliest outstanding retransmission entry, reuse its
    pool slot, set `ssthresh = max(flight/2, 2*MSS)`, and set `cwnd = ssthresh`.
    New payload sends are refused with explicit backpressure during recovery;
    partial ACKs retransmit the next hole and the full recovery boundary ACK
    exits recovery at `ssthresh`. Duplicate ACKs never inflate `cwnd`.
    Retransmission timeouts set `cwnd = 1*MSS`, reduce `ssthresh`, exit
    recovery, and preserve exponential RTO backoff. Idle periods longer than
    the current RTO restore the initial window before the next send.
    Zero-window persist probes and window updates do not start congestion
    recovery, and window reopening does not bypass the congestion window.
  - Detailed status through `tcp_tx_ex()`: accepted, temporary retransmission
    backpressure, not-established/local state, invalid destination, refused,
    peer reset, timeout, and local transport failure. The legacy `tcp_tx()`
    wrapper keeps its 0/-1 contract.
  - TCP IPC send validates that the requested destination matches the
    connected peer tuple and returns explicit `AGAIN` backpressure instead of
    treating temporary unavailability as success.
  - Sender-side receive-window flow control (BH-NET-P0-004A): available
    capacity is `max(0, peer_window - (SND.NXT - SND.UNA))` with modular
    sequence arithmetic. A payload larger than the available window is
    rejected as a whole (`TCP_TX_ERR_BACKPRESSURE` / IPC `AGAIN`) without
    advancing `SND.NXT`, consuming a retransmission slot, or reporting success.
  - Window-update ordering tracks the sequence and acknowledgement of the last
    accepted update (`tcp_peer_wl1`/`tcp_peer_wl2`). Window expansion,
    contraction, zero-window advertisement, reopening, and wraparound are
    supported. Old or invalid acknowledgements do not update the window; an
    already accepted outstanding segment is never dropped when the peer
    contracts its window.
  - Bounded zero-window persist recovery (`tcp_set_persist_config`, default
    250 ms, 8 probes): probes reuse a retained unacknowledged byte at
    `SND.NXT-1` when one exists, otherwise send a zero-length ACK probe. They
    never advance `SND.NXT` or consume a retransmission slot. Reopening the
    peer window disarms persist and allows the next send to succeed.
  - Flow-control diagnostics: `tcp_diagnostics_t` reports backpressure,
    zero-window events, persist probes, window reopenings, rejected stale
    window updates, and successful sends after recovery.
  - Retransmission diagnostics: `tcp_diagnostics_t` reports accepted and
    rejected RTT samples, largest current RTO across active sockets,
    retransmissions, and timeout terminations. `tcp_get_rtt_diagnostics()`
    exposes per-socket SRTT, RTTVAR, current RTO, sample counts,
    retransmissions, and timeout events.
  - Congestion-control diagnostics: `tcp_diagnostics_t` adds fast
    retransmissions, recovery episodes, timeout-induced reductions,
    congestion-window backpressure, and maximum peak in-flight bytes.
    `tcp_get_cc_diagnostics()` returns per-socket cwnd, ssthresh, in-flight,
    acknowledged bytes, duplicate ACK count, fast retransmits, recovery
    episodes, timeout reductions, backpressure events, peak in-flight bytes,
    state, and recovery flag.
  - Deterministic host simulation (`test_netstack_tcp_reliability.c`) models
    delay, jitter/reordering, data loss, ACK loss, duplication, scripted drop
    targets, latency shifts, receiver-window limits, competing connections,
    teardown, sequence wraparound, and a 1 MiB transfer. All scenarios verify
    exact in-order, exactly-once delivery. The 10,000-byte regression remains
    mandatory.
- **Missing / Future Milestones:**
  - Congestion control is a conservative Reno-style subset: duplicate ACKs do
    not inflate cwnd, new data is blocked during fast recovery, and there is
    no CUBIC or BBR. Bounded SACK (BH-NET-P0-008A) improves multiple-loss
    recovery but does not implement full RFC 6675. Retransmission timeouts can still reduce cwnd when
    a sudden large RTT increase exceeds the current RTO; duplicate or reordered
    signals can still cause spurious fast retransmits without SACK/timestamps.
  - Window scaling is now supported as a bounded RFC 7323 subset (BH-NET-P0-009A):
    Window Scale option (kind 3) negotiation in SYN/SYN-ACK, separate sender
    and receiver shift counts 0..14 with clamping of excessive values,
    wider internal 32-bit window representation, scaled encode/decode,
    legacy unscaled compatibility, and SYN/SYN-ACK windows remain unscaled.
    Selective acknowledgement is supported as a bounded subset
    (BH-NET-P0-008A): SACK permitted negotiation, receiver SACK blocks from
    the reassembly pool, a fixed scoreboard over the retransmission pool,
    selective retransmission, and recovery completion. Full RFC 6675 is not
    implemented.

## Reception Behavior (RX)
- **Supported:**
  - Header validation, options length (`doff >= 5`), illegal flag combination
    rejection (`SYN|RST`, `SYN|FIN`, `FIN|RST`), and truncated packet rejection.
  - Checksum validation (software and HW offload flags).
  - RFC 793 sequence acceptability check and modular 32-bit sequence comparisons
    (wraparound-safe).
  - Socket lookup routing and peer tuple checking.
  - In-order payload delivery, overlapping retransmission trimming, and
    cumulative ACKs for out-of-order segments.
  - Bounded out-of-order reassembly (BH-NET-P0-007A): a fixed shared static
    pool of 16 segment slots (1,460 payload bytes each) with per-socket quotas
    (default 8,192 bytes and 8 segments) and a global byte budget (default
    16,384 bytes). Pool slots and default limits are compile-time overridable;
    `tcp_set_reassembly_config()` configures the global byte budget, per-socket
    byte quota, and per-socket segment quota at runtime. A zero limit disables
    reassembly.
  - Segment retention uses modular 32-bit sequence ordering and wrap-safe
    comparisons. Duplicate out-of-order segments that add no new bytes are
    detected and counted. Partial overlaps are trimmed; complete overlaps are
    duplicates. Adjacent contiguous entries for a socket coalesce when the
    combined payload fits one slot. Retained bytes are never overwritten:
    conflicting retransmissions use a deterministic first-wins policy and are
    counted as conflicting overlap bytes.
  - Receive-window validation clips payload to the advertised window boundary;
    out-of-window and invalid sequence numbers are rejected without retaining
    bytes or advancing `RCV.NXT`. Retained out-of-order bytes are charged
    against available receive-buffer capacity (`tcp_window - tcp_ooo_bytes`) as
    the admission budget for new out-of-order data and in diagnostics, so a
    socket never retains more payload than its advertised receive window.
  - Contiguous delivery drains queued entries strictly in sequence order when
    `RCV.NXT` reaches them. `RCV.NXT` advances only for bytes accepted by the
    application callback, and out-of-order payload is never exposed early. An
    in-order segment that fills the earliest gap is delivered without needing a
    reassembly slot, so pool exhaustion or a full quota cannot block gap-fill
    progress. Refused data remains unacknowledged for retransmission and
    cumulative ACK correctness is preserved.
  - Out-of-order `FIN` is queued with its sequence number and applied only when
    `RCV.NXT` reaches the FIN sequence, so EOF and `CLOSE_WAIT`/`FIN_WAIT`
    transitions never happen before preceding payload is delivered.
  - Reassembly state and pool entries are cleared on close, reset, abort, retry
    timeout, `TIME_WAIT`, listener reuse, connect reuse, and socket close. Pool
    entries are isolated per connection; resetting one socket releases only its
    entries. Retained-buffer diagnostics are provided through
    `tcp_reassembly_diagnostics_t` and `tcp_get_reassembly_diagnostics()`, plus
    global counters in `tcp_diagnostics_t`.
  - Bounded SACK (BH-NET-P0-008A): SACK Permitted option negotiation in SYN
    and SYN-ACK with separate directional permission state; strict TCP option,
    data-offset, padding, and checksum validation; safe handling of unknown
    options; legacy cumulative ACK operation when SACK is unavailable.
    Receiver SACK blocks are generated from actually retained reassembly-pool
    ranges, coalesced, ordered with the most recently received block first,
    and clipped to option space. Sender scoreboard reuses the retransmission
    pool, validates SACK ranges against the outstanding send interval,
    handles duplicate, overlapping, reordered, stale, and invalid blocks,
    performs selective retransmission of missing ranges, and cleans up on
    cumulative ACK, timeout, RST, abort, and TIME_WAIT. Receiver reneging and
    RTO recovery remain safe; SACK never makes a connection unable to recover.
  - Full state transitions on incoming `SYN`, `ACK`, `FIN`, and `RST`.
  - `RST` responses for unbound/closed ports and unacceptable ACKs (without
    replying to incoming `RST`).
  - `TIME_WAIT` expiry timer driven by the controllable monotonic clock
    (refreshed on duplicate `FIN`).
  - Bounded TCP IPC receive ring with flow-control feedback:
    `tcp_rx_deliver` accepts only the prefix that fits, `RCV.NXT` advances only
    for accepted bytes, unaccepted bytes remain unacknowledged for peer
    retransmission, and the advertised window reflects remaining capacity.
    `SOCKET_RECV` advertises newly freed capacity with a window-update ACK.
  - Buffered bytes are delivered before orderly EOF (`NETSTACK_IPC_ERR_EOF`).
    Empty receives distinguish `AGAIN`, `EOF`, `RESET`, `REFUSED`, `TIMEOUT`,
    and `STATE`. UDP keeps bounded datagram-drop behavior.
- **Supported (BH-NET-P0-009B):**
  - Configurable bounded receive-buffer capacity with widened 32-bit ring indices
    and counters, overflow-safe wraparound, exhaustion handling, and advertised
    window updates based on real available capacity.
  - Configurable retransmission-pool capacity, per-socket retransmission quotas,
    global outstanding-payload budget, reassembly-pool capacity, and per-socket
    reassembly quotas. Retransmission pool usage is bounded and fair per
    connection.
  - Profile-aware network memory defaults preserve the existing default memory
    consumption; larger buffers require explicit configuration.
  - Window scaling and SACK behaviour from BH-NET-P0-009A/BH-NET-P0-008A are
    preserved.
- **Missing / Future Milestones:**
  - Window scaling is supported as a bounded RFC 7323 subset (BH-NET-P0-009A);
    timestamps remain unsupported. SACK is supported as a bounded subset
    (BH-NET-P0-008A): SACK permitted negotiation, receiver SACK blocks from
    the reassembly pool, a fixed scoreboard over the retransmission pool,
    selective retransmission, and recovery completion. Full RFC 6675 is not
    implemented. Overlap policy is first-wins;
    conflicting retransmissions are not renegotiated. Segment slots hold at
    most 1,460 payload bytes (larger payloads are stored as bounded chunks
    subject to quotas). Out-of-order data that exceeds per-socket/global
    quotas is refused safely and recovered by retransmission. The advertised
    ACK window field remains the application-provided receive capacity, while
    retained out-of-order bytes are charged against the internal admission
    budget so cumulative duplicate-ACK qualification from BH-NET-P0-006A is
    preserved.
  - Native QEMU/runtime qualification for reassembly is NOT_RUN (host tests
    and deterministic simulation evidence only).
  - Real virtio-net packet RX path (current service driver path is stubbed).

## BH-NET-P0-010A2 — Multi-Profile Qualification and Backend Failure Resilience

Status: Host qualification in progress.

- Host-only simulated backend harness: `quality/tests/host/net_backend_sim.{h,c}`.
- Backend failure tests: `quality/tests/host/test_net_backend_sim.c` (busy, backpressure, reset, link loss, invalid/stale completion).
- Multi-profile tests: `quality/tests/host/test_netstack_multi_profile.c` (+ MPU/MMU_Lite variants).
- Sustained traffic smoke: `quality/tests/host/test_netstack_sustained.c`.
- Machine-readable report: `quality/tests/host/net_qual_report.py` -> `net_qual_report.json`.
- Native QEMU/runtime qualification: NOT_RUN (environment limitation).
