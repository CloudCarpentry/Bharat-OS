#ifndef NETSTACK_TCP_H
#define NETSTACK_TCP_H

#include <stdint.h>
#include <stddef.h>
#include "netbuf.h"

/* TCP Header Structure (RFC 793 / RFC 9293) */
typedef struct __attribute__((packed)) {
    uint16_t source;
    uint16_t dest;
    uint32_t seq;
    uint32_t ack_seq;
#if defined(__BYTE_ORDER__) && (__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
    uint16_t res1:4,
             doff:4,
             fin:1,
             syn:1,
             rst:1,
             psh:1,
             ack:1,
             urg:1,
             ece:1,
             cwr:1;
#elif defined(__BYTE_ORDER__) && (__BYTE_ORDER__ == __ORDER_BIG_ENDIAN__)
    uint16_t doff:4,
             res1:4,
             cwr:1,
             ece:1,
             urg:1,
             ack:1,
             psh:1,
             rst:1,
             syn:1,
             fin:1;
#else
    /* Fallback for simple little-endian (e.g., x86/ARM default) */
    uint16_t res1:4,
             doff:4,
             fin:1,
             syn:1,
             rst:1,
             psh:1,
             ack:1,
             urg:1,
             ece:1,
             cwr:1;
#endif
    uint16_t window;
    uint16_t check;
    uint16_t urg_ptr;
} tcphdr_t;

_Static_assert(sizeof(tcphdr_t) == 20, "tcphdr_t must be 20 bytes");

/* TCP control flag bits (RFC 793) */
#define TCP_FLAG_FIN  0x01u
#define TCP_FLAG_SYN  0x02u
#define TCP_FLAG_RST  0x04u
#define TCP_FLAG_PSH  0x08u
#define TCP_FLAG_ACK  0x10u
#define TCP_FLAG_URG  0x20u
#define TCP_FLAG_ECE  0x40u
#define TCP_FLAG_CWR  0x80u

/* TCP States (RFC 793) */
typedef enum {
    TCP_STATE_CLOSED = 0,
    TCP_STATE_LISTEN,
    TCP_STATE_SYN_SENT,
    TCP_STATE_SYN_RECEIVED,
    TCP_STATE_ESTABLISHED,
    TCP_STATE_FIN_WAIT_1,
    TCP_STATE_FIN_WAIT_2,
    TCP_STATE_CLOSE_WAIT,
    TCP_STATE_CLOSING,
    TCP_STATE_LAST_ACK,
    TCP_STATE_TIME_WAIT
} tcp_state_t;

/* Modular 32-bit sequence number comparisons (RFC 1982) */
static inline int tcp_seq_lt(uint32_t a, uint32_t b) { return (int32_t)(a - b) < 0; }
static inline int tcp_seq_le(uint32_t a, uint32_t b) { return (int32_t)(a - b) <= 0; }
static inline int tcp_seq_gt(uint32_t a, uint32_t b) { return (int32_t)(a - b) > 0; }
static inline int tcp_seq_ge(uint32_t a, uint32_t b) { return (int32_t)(a - b) >= 0; }

/* Optional output hook for deterministic host tests (bypasses ipv4_tx when set). */
typedef int (*tcp_output_hook_t)(netbuf_t *nb, uint32_t src_ip, uint32_t dst_ip, void *ctx);

/* Process incoming TCP segment */
int tcp_rx(netbuf_t *nb, uint32_t src_ip, uint32_t dst_ip);

/* Detailed TCP transmit result for callers that must distinguish backpressure
 * and connection state from successful acceptance. */
typedef enum {
    TCP_TX_OK = 0,
    TCP_TX_ERR_INVALID = -1,
    TCP_TX_ERR_STATE = -2,
    TCP_TX_ERR_BACKPRESSURE = -3,
    TCP_TX_ERR_RESET = -4,
    TCP_TX_ERR_TIMEOUT = -5,
    TCP_TX_ERR_TRANSPORT = -6,
    TCP_TX_ERR_REFUSED = -7
} tcp_tx_status_t;

tcp_tx_status_t tcp_tx_ex(int sock_id, uint32_t dst_ip, uint16_t dst_port,
                          const uint8_t *data, uint16_t len);

/* Transmit data payload on an established or CLOSE_WAIT TCP socket */
int tcp_tx(int sock_id, uint32_t dst_ip, uint16_t dst_port, const uint8_t *data, uint16_t len);

/* Update advertised receive window and emit a window-update ACK when synchronized. */
int tcp_advertise_window(int sock_id, uint32_t window);

/* Connection lifecycle operations */
#define TCP_LISTEN_BACKLOG_MAX 8

int tcp_listen(int sock_id);
int tcp_listen_backlog(int sock_id, uint8_t backlog);
int tcp_accept(int listen_sock_id);
uint8_t tcp_accept_pending(int listen_sock_id);
int tcp_connect(int sock_id, uint32_t dst_ip, uint16_t dst_port);
int tcp_close(int sock_id);
int tcp_abort(int sock_id);

/* Send a standalone TCP RST segment */
int tcp_send_rst(uint32_t src_ip, uint16_t src_port,
                 uint32_t dst_ip, uint16_t dst_port,
                 uint32_t seq, uint32_t ack, uint8_t has_ack);

/* Retransmission & timer defaults (monotonic milliseconds) */
#define TCP_INITIAL_RTO_MS    200u
#define TCP_MIN_RTO_MS        200u
#define TCP_MAX_RTO_MS        4000u
#define TCP_RTO_GRANULARITY_MS 1u
#define TCP_MAX_RETRIES       5u
#define TCP_RETX_MAX_PAYLOAD  1460u
#ifndef TCP_RETX_POOL_SIZE
#if defined(BHARAT_PROFILE_MPU_ONLY) || defined(BHARAT_PROFILE_MPU)
#define TCP_RETX_POOL_SIZE 8u
#elif defined(BHARAT_PROFILE_MMU_LITE) || defined(BHARAT_PROFILE_EMBEDDED)
#define TCP_RETX_POOL_SIZE 16u
#else
#define TCP_RETX_POOL_SIZE 32u
#endif
#endif
#define TCP_TIME_WAIT_MS      2000u
#define TCP_FIN_WAIT_2_MS     2000u
#define TCP_PERSIST_INTERVAL_MS 250u
#define TCP_PERSIST_MAX_INTERVAL_MS 4000u
#define TCP_PERSIST_MAX_PROBES 8u
#define TCP_PERSIST_MAX_PROBES_LIMIT 32u

/* Congestion control bounds (RFC 5681 baseline). Fixed-size, no allocation. */
#define TCP_CC_MSS              1460u
#define TCP_CC_INITIAL_CWND     4380u /* min(4*MSS, max(2*MSS, 4380)) */
#ifndef TCP_CC_MAX_CWND
/* A larger profile value is safe only with matching retransmission resources. */
#define TCP_CC_MAX_CWND         65535u
#endif
#define TCP_CC_DUP_ACK_THRESHOLD 3u

/* Bounded out-of-order reassembly. Compile-time overridable for
 * memory-constrained MPU/MMU-Lite targets; runtime limits are configurable.
 * A value of 0 disables reassembly (out-of-order payload is rejected safely). */
#ifndef TCP_REASM_POOL_SLOTS
#if defined(BHARAT_PROFILE_MPU_ONLY) || defined(BHARAT_PROFILE_MPU)
#define TCP_REASM_POOL_SLOTS 4u
#elif defined(BHARAT_PROFILE_MMU_LITE) || defined(BHARAT_PROFILE_EMBEDDED)
#define TCP_REASM_POOL_SLOTS 8u
#else
#define TCP_REASM_POOL_SLOTS 16u
#endif
#endif
#ifndef TCP_REASM_SEG_MAX_PAYLOAD
#define TCP_REASM_SEG_MAX_PAYLOAD TCP_RETX_MAX_PAYLOAD
#endif
#ifndef TCP_REASM_DEFAULT_GLOBAL_BYTES
#define TCP_REASM_DEFAULT_GLOBAL_BYTES 16384u
#endif
#ifndef TCP_REASM_DEFAULT_SOCK_BYTES
#define TCP_REASM_DEFAULT_SOCK_BYTES 8192u
#endif
#ifndef TCP_REASM_DEFAULT_SOCK_SEGMENTS
#define TCP_REASM_DEFAULT_SOCK_SEGMENTS 8u
#endif

/* Bounded SACK option capacity. Four 8-byte blocks fit the 40-byte TCP
 * option space after the 20-byte base header. */
#ifndef TCP_SACK_MAX_BLOCKS
#define TCP_SACK_MAX_BLOCKS 4u
#endif

/* Controllable monotonic millisecond clock callback for timers and tests */
typedef uint64_t (*tcp_clock_fn_t)(void *ctx);

/* State inspection & test configuration */
tcp_state_t tcp_get_state(int sock_id);
const char *tcp_state_name(tcp_state_t state);
void tcp_set_isn_secret(const uint8_t key[16]);
void tcp_clear_isn_secret(void);
void tcp_set_isn_seed(uint32_t seed);
void tcp_clear_isn_seed(void);
void tcp_set_output_hook(tcp_output_hook_t hook, void *ctx);

/* Retransmission timer & controllable clock API */
void tcp_set_clock(tcp_clock_fn_t clock_fn, void *ctx);
int tcp_set_retx_config(int sock_id, uint32_t initial_rto_ms, uint8_t max_retries);

/* Per-connection adaptive RTT estimate (RFC 6298, bounded to
 * [TCP_MIN_RTO_MS, TCP_MAX_RTO_MS]). Values are read-only snapshots. */
typedef struct {
    uint32_t srtt_ms;              /* smoothed RTT (rounded ms) */
    uint32_t rttvar_ms;            /* RTT variance (rounded ms) */
    uint32_t rto_ms;               /* current retransmission timeout */
    uint32_t samples;              /* accepted RTT samples on this socket */
    uint32_t rejected_samples;     /* Karn/invalid RTT samples rejected */
    uint32_t retransmissions;      /* retransmitted segments emitted */
    uint32_t timeout_events;       /* retry-limit timeout terminations */
} tcp_rtt_diagnostics_t;

int tcp_get_rtt_diagnostics(int sock_id, tcp_rtt_diagnostics_t *out);

/* Congestion-control state (lightweight Reno-style subset). */
typedef enum {
    TCP_CC_SLOW_START = 0,
    TCP_CC_CONGESTION_AVOIDANCE,
    TCP_CC_RECOVERY
} tcp_cc_state_t;

/* Per-connection congestion-control diagnostic snapshot. Read-only. */
typedef struct {
    uint32_t cwnd_bytes;             /* current congestion window */
    uint32_t ssthresh_bytes;         /* slow-start threshold */
    uint32_t in_flight_bytes;        /* SND.NXT - SND.UNA */
    uint32_t acked_bytes;            /* cumulative acknowledged payload bytes */
    uint32_t dup_acks;               /* duplicate ACKs in current episode */
    uint32_t fast_retransmits;       /* fast retransmissions emitted */
    uint32_t recovery_episodes;      /* fast recovery episodes entered */
    uint32_t timeout_reductions;     /* timeout-induced cwnd reductions */
    uint32_t backpressure_events;    /* sends rejected by cwnd */
    uint32_t peak_inflight_bytes;    /* peak in-flight bytes observed */
    uint8_t  state;                  /* tcp_cc_state_t */
    uint8_t  in_recovery;            /* 1 while fast recovery is active */
} tcp_cc_diagnostics_t;

int tcp_get_cc_diagnostics(int sock_id, tcp_cc_diagnostics_t *out);

/* Bounded out-of-order reassembly diagnostics and runtime configuration. */
typedef struct {
    uint32_t bytes_retained;          /* retained OOO payload bytes on socket */
    uint32_t segments_retained;       /* retained OOO queue entries on socket */
    uint32_t available_rcv_bytes;     /* advertised capacity minus retained OOO */
    uint32_t fin_pending;             /* 1 when an out-of-order FIN is queued */
    uint32_t fin_seq;                 /* queued FIN sequence number */
    uint32_t reassembly_hits;         /* OOO queue delivery events */
    uint32_t stored_segments;         /* cumulative OOO segments stored */
    uint32_t duplicate_segments;      /* cumulative OOO duplicates rejected */
    uint32_t overlap_segments;        /* cumulative partial overlaps trimmed */
    uint32_t conflicting_overlaps;    /* cumulative conflicting overlap bytes */
    uint32_t pool_exhaustions;        /* cumulative resource refusals */
    uint32_t global_bytes_used;       /* current global reassembly bytes */
    uint32_t global_peak_bytes;       /* peak global reassembly bytes */
    uint32_t global_segments_used;    /* current global reassembly entries */
    uint32_t global_bytes_limit;      /* configured global byte limit */
    uint32_t socket_bytes_limit;      /* configured per-socket byte limit */
    uint32_t socket_segment_limit;    /* configured per-socket segment limit */
} tcp_reassembly_diagnostics_t;

int tcp_get_reassembly_diagnostics(int sock_id, tcp_reassembly_diagnostics_t *out);
int tcp_set_reassembly_config(uint32_t global_bytes, uint32_t socket_bytes,
                              uint8_t socket_segments);
int tcp_set_reassembly_pool_config(uint32_t global_slots, uint32_t global_bytes,
                                   uint32_t socket_bytes, uint8_t socket_segments);
int tcp_set_reasm_pool_config(uint32_t global_slots, uint32_t global_bytes,
                              uint32_t socket_bytes, uint8_t socket_segments);
int tcp_set_reasm_config(uint32_t global_bytes, uint32_t socket_bytes,
                         uint8_t socket_segments);
void tcp_reasm_clear_socket(int sock_id);
/* Bounded SACK diagnostics and configuration. */
typedef struct {
    uint32_t sack_permitted_local;    /* 1 when local advertised SACK permitted */
    uint32_t sack_permitted_remote;   /* 1 when peer advertised SACK permitted */
    uint32_t sack_blocks_received;    /* cumulative valid SACK blocks received */
    uint32_t sack_invalid_blocks;     /* cumulative invalid/unaccepted SACK blocks */
    uint32_t sacked_segments;         /* currently SACKed retx entries */
    uint32_t missing_segments;        /* currently missing retx entries */
    uint32_t selective_retransmissions; /* selective retransmissions emitted */
    uint32_t scoreboard_entries;      /* occupied retx entries for this socket */
    uint32_t recovery_boundary;       /* current fast-recovery boundary */
} tcp_sack_diagnostics_t;

int tcp_get_sack_diagnostics(int sock_id, tcp_sack_diagnostics_t *out);
void tcp_set_sack_enabled(int enabled);
int tcp_get_sack_enabled(void);
void tcp_set_sack_config(int enabled);
void tcp_sack_clear_socket(int sock_id);

/* TCP window scaling (RFC 7323) configuration and cleanup. */
void tcp_set_wscale_enabled(int enabled);
int tcp_get_wscale_enabled(void);
void tcp_set_wscale_config(int enabled);
void tcp_set_window_scale_enabled(int enabled);
int tcp_get_window_scale_enabled(void);
void tcp_set_window_scale_config(int enabled);
void tcp_set_window_scaling_enabled(int enabled);
int tcp_get_window_scaling_enabled(void);
void tcp_set_window_scaling_config(int enabled);
void tcp_wscale_clear_socket(int sock_id);
void tcp_window_scale_clear_socket(int sock_id);
void tcp_window_scaling_clear_socket(int sock_id);
void tcp_clear_window_scale_socket(int sock_id);

int tcp_set_persist_config(int sock_id, uint32_t interval_ms, uint8_t max_probes);
int tcp_set_rx_capacity(int sock_id, uint32_t capacity);
int tcp_set_rx_buffer_capacity(int sock_id, uint32_t capacity);
int tcp_set_receive_buffer_capacity(int sock_id, uint32_t capacity);
uint32_t tcp_get_rx_capacity(int sock_id);
int tcp_timer_tick(void);
int tcp_timer_poll(uint64_t now_ms);

/* Earliest pending TCP timer deadline (retransmission, persist, or TIME_WAIT).
 * Returns 1 and stores the monotonic millisecond deadline when a timer is
 * pending, 0 when no timer work is scheduled. */
int tcp_next_timer_deadline(uint64_t *out_deadline_ms);

/* Milliseconds until the earliest pending timer, 0 if due now, or
 * UINT64_MAX when no timer is pending or the clock is unavailable. */
uint64_t tcp_next_wait_ms(void);
uint32_t tcp_retx_queue_count(int sock_id);
void tcp_retx_clear_socket(int sock_id);
void tcp_retx_reset_all(void);
int tcp_set_retx_pool_config(uint32_t global_entries, uint32_t per_socket_quota,
                             uint32_t global_payload_bytes);
int tcp_set_retx_pool_capacity(uint32_t global_entries);
int tcp_set_retx_per_socket_quota(uint32_t quota);
int tcp_set_retx_global_payload_budget(uint32_t bytes);
int tcp_set_retransmission_pool_config(uint32_t global_entries, uint32_t per_socket_quota,
                                      uint32_t global_payload_bytes);
int tcp_set_retx_config_pool(uint32_t global_entries, uint32_t per_socket_quota,
                             uint32_t global_payload_bytes);

/* Lightweight lifecycle and resource diagnostics. Read-only snapshot; no
 * dynamic allocation and no effect on protocol state. */
typedef struct {
    uint32_t sockets_bound;        /* sockets currently allocated */
    uint32_t app_closed_closing;   /* app handle closed, protocol teardown active */
    uint32_t closing_total;        /* sockets in FIN_WAIT_1..TIME_WAIT */
    uint32_t fin_wait_2;           /* sockets in FIN_WAIT_2 */
    uint32_t time_wait;            /* sockets in TIME_WAIT */
    uint32_t retx_in_use;          /* occupied retransmission pool entries */
    uint32_t retx_exhausted;       /* cumulative retry-limit exhaustions */
    uint32_t close_backpressure;   /* cumulative tcp_close pool-full failures */
    uint32_t deferred_frees;       /* cumulative slots released after protocol close */
    uint32_t flow_control_backpressure; /* sends rejected by peer receive window */
    uint32_t zero_window_events;   /* transitions to/advertisements of zero window */
    uint32_t persist_probes;       /* zero-window persist probes emitted */
    uint32_t window_reopenings;    /* zero-window -> non-zero transitions */
    uint32_t stale_window_updates; /* rejected stale/reordered/invalid updates */
    uint32_t tx_after_recovery;    /* payload sends accepted after window reopening */
    uint32_t rtt_samples;          /* accepted RTT samples */
    uint32_t rtt_samples_rejected; /* Karn/invalid RTT samples rejected */
    uint32_t current_rto_ms;       /* largest current RTO across active sockets */
    uint32_t retransmissions;      /* retransmitted segments emitted */
    uint32_t timeout_events;       /* retry-limit timeout terminations */
    uint32_t fast_retransmits;     /* fast retransmissions emitted */
    uint32_t recovery_episodes;    /* fast recovery episodes entered */
    uint32_t timeout_reductions;   /* timeout-induced cwnd reductions */
    uint32_t cc_backpressure;      /* sends rejected by congestion window */
    uint32_t peak_inflight_bytes;  /* largest peak in-flight per socket */
    uint32_t reasm_bytes_used;     /* current global reassembly bytes */
    uint32_t reasm_peak_bytes;     /* peak global reassembly bytes */
    uint32_t reasm_segments_used;  /* current global reassembly entries */
    uint32_t reasm_stored_segments;/* cumulative OOO segments stored */
    uint32_t reasm_duplicate_segments; /* cumulative OOO duplicates */
    uint32_t reasm_overlap_segments;   /* cumulative partial overlaps */
    uint32_t reasm_conflicting_overlaps; /* cumulative conflicting bytes */
    uint32_t reasm_pool_exhaustions;   /* cumulative resource refusals */
    uint32_t reasm_hits;           /* OOO queue delivery events */
    uint32_t reasm_fin_queued;     /* out-of-order FINs queued */
    uint32_t sack_enabled;         /* global SACK enable state */
    uint32_t wscale_enabled;       /* global window scaling enable state */
    uint32_t window_scale_enabled; /* alias */
    uint32_t sack_blocks_received; /* cumulative valid SACK blocks */
    uint32_t sack_invalid_blocks;  /* cumulative invalid SACK blocks */
    uint32_t sack_selective_retransmits; /* cumulative selective retransmissions */
} tcp_diagnostics_t;

void tcp_get_diagnostics(tcp_diagnostics_t *out);
void tcp_diagnostics_reset(void);

#endif // NETSTACK_TCP_H
