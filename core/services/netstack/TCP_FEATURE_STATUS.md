# TCP Feature Status Matrix

## Socket Lifecycle
- **Supported:**
  - Socket creation (`socket_create`)
  - Binding to an IP and Port (`socket_bind`)
  - Listening (`tcp_listen`), active open (`tcp_connect`), graceful close (`tcp_close`), and abort (`tcp_abort`).
  - Initializing TCP socket state variables (`tcp_state`, `tcp_remote_ip`, `tcp_remote_port`, `tcp_iss`, `tcp_irs`, `tcp_snd_una`, `tcp_seq`, `tcp_ack`, `tcp_window`, `tcp_peer_window`).
- **Missing / Future Milestones:**
  - Listen backlog queue (multiple concurrent connections on a single listening socket).

## TCP States
- **Supported:**
  - All 11 RFC 793 states: `TCP_STATE_CLOSED`, `TCP_STATE_LISTEN`, `TCP_STATE_SYN_SENT`, `TCP_STATE_SYN_RECEIVED`, `TCP_STATE_ESTABLISHED`, `TCP_STATE_FIN_WAIT_1`, `TCP_STATE_FIN_WAIT_2`, `TCP_STATE_CLOSE_WAIT`, `TCP_STATE_CLOSING`, `TCP_STATE_LAST_ACK`, `TCP_STATE_TIME_WAIT`.
  - Three-way handshake, simultaneous open, active/passive close, simultaneous close, half-close (`CLOSE_WAIT` TX), and `RST` handling.

## Transmission Behavior (TX)
- **Supported:**
  - Generating TCP headers with SYN, ACK, PSH, FIN, and RST flags.
  - Checksum calculation (pseudo-header and TCP payload).
  - Explicit bounds checking and overflow protection for payload length.
  - Advancing `tcp_seq` solely upon successful output transmission.
  - Permitted payload transmission in `TCP_STATE_ESTABLISHED` and `TCP_STATE_CLOSE_WAIT`.
  - Bounded static retransmission pool for SYN, SYN+ACK, payload (`<= 1460` bytes), and FIN segments with exponential backoff (capped at `TCP_MAX_RTO_MS`), configurable retry limit (`tcp_set_retx_config`), timeout close (`tcp_timed_out`), and a controllable monotonic millisecond clock (`tcp_set_clock`, `tcp_timer_tick`, `tcp_timer_poll`).
- **Missing / Future Milestones:**
  - Congestion Control (slow start, congestion avoidance, fast retransmit).
  - Dynamic RTT estimation (SRTT/RTTVAR) and send-window flow-control enforcement.

## Reception Behavior (RX)
- **Supported:**
  - Header validation, options length (`doff >= 5`), illegal flag combination rejection (`SYN|RST`, `SYN|FIN`, `FIN|RST`), and truncated packet rejection.
  - Checksum validation (software and HW offload flags).
  - RFC 793 sequence acceptability check and modular 32-bit sequence comparisons (wraparound-safe).
  - Socket lookup routing and peer tuple checking.
  - In-order payload delivery, overlapping retransmission trimming, and duplicate ACKs for out-of-order segments.
  - Full state transitions on incoming `SYN`, `ACK`, `FIN`, and `RST`.
  - `RST` responses for unbound/closed ports and unacceptable ACKs (without replying to incoming `RST`).
  - `TIME_WAIT` expiry timer driven by the controllable monotonic clock (refreshed on duplicate `FIN`).
- **Missing / Future Milestones:**
  - Out-of-order segment reassembly buffer.
