#ifndef NETSTACK_SOCKET_TABLE_H
#define NETSTACK_SOCKET_TABLE_H

#include <stdint.h>
#include <stdbool.h>
#include "tcp.h"

#define MAX_SOCKETS 32
#define SOCK_ANY_IP 0x00000000

typedef enum {
    SOCK_STATE_CLOSED = 0,
    SOCK_STATE_BOUND
} sock_state_t;

typedef struct {
    int id;
    sock_state_t state;
    uint32_t local_ip;
    uint16_t local_port;
    uint32_t flags; // Placeholder for loopback/raw/internal use

    // TCP specific state
    tcp_state_t tcp_state;
    uint32_t tcp_remote_ip;
    uint16_t tcp_remote_port;
    uint32_t tcp_iss;          // Initial send sequence number
    uint32_t tcp_irs;          // Initial receive sequence number
    uint32_t tcp_snd_una;      // Oldest unacknowledged sequence number
    uint32_t tcp_seq;          // Next sequence number to send (SND.NXT)
    uint32_t tcp_ack;          // Next expected receive sequence number (RCV.NXT)
    uint32_t tcp_window;       // Local advertised receive window
    uint32_t tcp_peer_window;  // Last advertised peer receive window
    uint32_t tcp_peer_wl1;     // Sequence number of last accepted window update
    uint32_t tcp_peer_wl2;     // Acknowledgement of last accepted window update
    uint8_t  tcp_peer_wl_valid; // 1 when window-update ordering is initialized
    uint8_t  tcp_zero_window_active; // 1 while peer window is known to be zero
    uint8_t  tcp_persist_armed; // 1 when zero-window persist timer is armed
    uint8_t  tcp_persist_probes; // Persist probes emitted in current zero-window episode
    uint8_t  tcp_persist_max_probes; // Bound on persist probes per zero-window episode
    uint8_t  tcp_tx_recovery_pending; // 1 after window reopening until next payload send
    uint32_t tcp_persist_interval_ms; // Configurable persist probe interval
    uint64_t tcp_persist_deadline_ms; // Monotonic deadline for next persist probe
    uint8_t  tcp_fin_sent;     // Local FIN has been transmitted
    uint8_t  tcp_fin_received; // Peer FIN has been received
    uint8_t  tcp_rst_received; // Connection was aborted by peer RST
    uint8_t  tcp_timed_out;    // Connection closed after exhausting retries
    uint8_t  tcp_was_established; // State reached ESTABLISHED (distinguishes RST phase)
    uint8_t  tcp_max_retries;  // Max retransmission attempts before timeout
    uint8_t  tcp_time_wait_armed; // 1 when TIME_WAIT expiry deadline is active
    uint8_t  tcp_fin_wait_2_armed; // 1 when FIN_WAIT_2 expiry deadline is active
    uint64_t tcp_fin_wait_2_deadline_ms; // Monotonic deadline for FIN_WAIT_2 -> CLOSED
    uint8_t  tcp_app_closed;   // 1 when application closed; slot retained for protocol teardown
    uint32_t tcp_rto_ms;       // Current retransmission timeout (ms), adaptive
    uint32_t tcp_initial_rto_ms; // Configured base RTO restored on reset
    uint32_t tcp_srtt_q8;      // Smoothed RTT estimate (1/8 ms units)
    uint32_t tcp_rttvar_q8;    // RTT variance estimate (1/8 ms units)
    uint32_t tcp_rtt_samples;  // Accepted RTT samples on this connection
    uint32_t tcp_rtt_rejected; // Rejected (Karn/invalid) RTT samples
    uint32_t tcp_timeout_events; // Retry-limit timeout terminations
    uint8_t  tcp_rtt_valid;    // 1 after the first accepted RTT sample
    uint32_t tcp_retx_count;   // Count of retransmissions emitted on this socket
    uint64_t tcp_time_wait_deadline_ms; // Monotonic deadline for TIME_WAIT -> CLOSED

    // Congestion control state (fixed-size, byte-counted)
    uint32_t tcp_cwnd;                 // Congestion window (bytes)
    uint32_t tcp_ssthresh;             // Slow-start threshold (bytes)
    uint32_t tcp_cc_acked_bytes;       // Cumulative acknowledged payload bytes
    uint32_t tcp_dup_acks;             // Duplicate ACK counter
    uint32_t tcp_recover_seq;          // Recovery boundary (SND.NXT at entry)
    uint32_t tcp_cc_fast_retx;         // Fast retransmissions emitted
    uint32_t tcp_cc_recovery_episodes; // Fast recovery episodes entered
    uint32_t tcp_cc_timeout_reductions;// Timeout-induced cwnd reductions
    uint32_t tcp_cc_backpressure;      // Sends rejected by cwnd
    uint32_t tcp_cc_peak_inflight;     // Peak in-flight bytes observed
    uint64_t tcp_cc_last_tx_ms;        // Monotonic time of last accepted send
    uint8_t  tcp_cc_state;             // tcp_cc_state_t
    uint8_t  tcp_cc_in_recovery;       // 1 while fast recovery is active
    uint8_t  tcp_cc_last_tx_valid;     // 1 when tcp_cc_last_tx_ms is set

    // Bounded out-of-order reassembly state
    uint16_t tcp_ooo_segments;         // Retained OOO queue entries on this socket
    uint32_t tcp_ooo_bytes;            // Retained OOO payload bytes on this socket
    uint8_t  tcp_ooo_fin_pending;      // 1 when an out-of-order FIN is queued
    uint8_t  tcp_ooo_fin_reserved;     // Alignment/reserved
    uint32_t tcp_ooo_fin_seq;          // Sequence number of queued FIN
    uint32_t tcp_ooo_stored_segments;  // Cumulative OOO segments stored
    uint32_t tcp_ooo_duplicate_segments; // Cumulative duplicate OOO segments
    uint32_t tcp_ooo_overlap_segments; // Cumulative partial overlap segments
    uint32_t tcp_ooo_conflicting_overlaps; // Cumulative conflicting overlap bytes
    uint32_t tcp_ooo_pool_exhaustions; // Cumulative resource refusals
    uint32_t tcp_ooo_hits;             // OOO queue delivery events

    // TCP window scaling state (RFC 7323)
    uint8_t  tcp_wscale_local;            // Our receive window shift
    uint8_t  tcp_wscale_remote;           // Peer receive window shift
    uint8_t  tcp_wscale_permitted_local;  // We advertised Window Scale
    uint8_t  tcp_wscale_permitted_remote; // Peer advertised Window Scale
    uint8_t  tcp_window_scale_local;      // alias
    uint8_t  tcp_window_scale_remote;     // alias
    uint8_t  tcp_rcv_wscale;              // alias: our shift
    uint8_t  tcp_snd_wscale;              // alias: peer shift
    uint8_t  tcp_window_scale;            // alias
    uint8_t  tcp_peer_window_scale;       // alias

    // Bounded TCP SACK state (fixed-size, no dynamic allocation)
    uint8_t  tcp_sack_permitted_local;  // We advertised SACK permitted
    uint8_t  tcp_sack_permitted_remote; // Peer advertised SACK permitted
    uint8_t  tcp_sack_last_valid;       // Last received OOO range is valid
    uint32_t tcp_sack_last_seq;        // Last received OOO range start
    uint16_t tcp_sack_last_len;        // Last received OOO range length
    uint32_t tcp_sack_blocks_received; // Cumulative valid SACK blocks received
    uint32_t tcp_sack_invalid_blocks;  // Cumulative invalid/unaccepted SACK blocks

    // Listener backlog queue (zero dynamic allocation)
    int      tcp_parent_id;    // Listener socket ID, or -1 if standalone/accepted
    uint8_t  tcp_backlog;      // Maximum pending unaccepted connections
    uint8_t  tcp_accept_count; // Current count of entries in tcp_accept_queue
    int      tcp_accept_queue[TCP_LISTEN_BACKLOG_MAX];

    // Callback slot for incoming packets
    void (*rx_callback)(int id, uint32_t src_ip, uint16_t src_port, const uint8_t *data, uint16_t len);
    // Optional TCP stream callback: accepts a prefix of data, returns accepted bytes,
    // and reports the new advertised receive window. Enables flow control without drops.
    uint32_t (*tcp_rx_deliver)(int id, uint32_t src_ip, uint16_t src_port,
                               const uint8_t *data, uint16_t len,
                               uint32_t *out_window);
} socket_t;

/* Initialize the socket table */
void socket_table_init(void);

/* Allocate a new internal socket */
int socket_create(void);

/* Allocate a child socket sharing a listener's local IP/port for a distinct peer 4-tuple */
int socket_create_child(int parent_id, uint32_t local_ip, uint16_t local_port,
                        uint32_t remote_ip, uint16_t remote_port);

/* Bind a socket to a local IP and port */
int socket_bind(int id, uint32_t local_ip, uint16_t local_port);

/* Close a socket */
int socket_close(int id);

/* Set the RX callback for a socket */
int socket_set_rx_callback(int id, void (*callback)(int, uint32_t, uint16_t, const uint8_t *, uint16_t));

/* Set the TCP stream delivery callback for a socket */
int socket_set_tcp_rx_deliver(int id, uint32_t (*callback)(int, uint32_t, uint16_t,
                                                            const uint8_t *, uint16_t, uint32_t *));

/* Lookup a bound socket by IP and port */
socket_t *socket_lookup(uint32_t local_ip, uint16_t local_port);

/* Lookup a TCP socket preferring an exact 4-tuple match before falling back to LISTEN */
socket_t *socket_lookup_tcp(uint32_t local_ip, uint16_t local_port,
                            uint32_t remote_ip, uint16_t remote_port);

/* Get socket by ID */
socket_t *socket_get(int id);

#endif // NETSTACK_SOCKET_TABLE_H
