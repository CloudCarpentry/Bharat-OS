# TCP Feature Status Matrix

Updated by BH-NET-STREAM-001 (native stream reliability), BH-NET-P0-004A
(TCP sender flow control and zero-window persist), BH-NET-P0-005A
(adaptive RTT/RTO and retransmission reliability), and BH-NET-P0-006A
(Reno-style congestion control and bounded fast recovery). See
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
    no SACK, CUBIC, or BBR. Because out-of-order receive reassembly is still
    absent, recovery can fall back to timers and retransmit multiple segments
    (observable under heavy loss or sudden latency increases).
  - Window scaling and selective acknowledgement.

## Reception Behavior (RX)
- **Supported:**
  - Header validation, options length (`doff >= 5`), illegal flag combination
    rejection (`SYN|RST`, `SYN|FIN`, `FIN|RST`), and truncated packet rejection.
  - Checksum validation (software and HW offload flags).
  - RFC 793 sequence acceptability check and modular 32-bit sequence comparisons
    (wraparound-safe).
  - Socket lookup routing and peer tuple checking.
  - In-order payload delivery, overlapping retransmission trimming, and
    duplicate ACKs for out-of-order segments.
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
- **Missing / Future Milestones:**
  - Out-of-order segment reassembly buffer (host simulation uses cumulative
    ACK recovery and drops out-of-order payload until retransmitted).
  - Real virtio-net packet RX path (current service driver path is stubbed).
