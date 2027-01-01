#include "tcp.h"
#include "ipv4.h"
#include "checksum.h"
#include "socket_table.h"

/* Forward declare string operations for freestanding environment */
#include <bharat/runtime/freestanding_string.h>

typedef struct {
    uint8_t  in_use;
    int      sock_id;
    uint32_t seq;
    uint32_t seq_end;
    uint32_t src_ip;
    uint32_t dst_ip;
    uint16_t src_port;
    uint16_t dst_port;
    uint8_t  flags;
    uint16_t len;
    uint8_t  retries;
    uint8_t  retransmitted;
    uint8_t  sack;              // 1 when this outstanding range is SACKed
    uint8_t  tx_time_valid;
    uint32_t rto_ms;
    uint64_t tx_time_ms;
    uint64_t deadline_ms;
    uint8_t  data[TCP_RETX_MAX_PAYLOAD];
} tcp_retx_entry_t;

#define TCP_REASM_POOL_ARRAY_SIZE \
    ((TCP_REASM_POOL_SLOTS) > 0u ? (TCP_REASM_POOL_SLOTS) : 1u)

typedef struct {
    uint8_t  in_use;
    int      sock_id;
    uint32_t seq;
    uint16_t len;
    uint8_t  data[TCP_REASM_SEG_MAX_PAYLOAD];
} tcp_reasm_entry_t;

typedef struct {
    uint32_t left;
    uint32_t right;
} tcp_sack_block_t;

static int tcp_parse_options(const tcphdr_t *tcph, uint16_t header_len,
                             int syn_context, socket_t *sock,
                             tcp_sack_block_t *blocks, uint8_t *nblocks,
                             uint8_t max_blocks, int *peer_sack_permitted,
                             int *peer_wscale);
static uint8_t tcp_build_sack_option(socket_t *sock, uint8_t *buf);

#if defined(BHARAT_HOST_TEST)
static uint32_t g_tcp_isn = 0x10000000u;
static uint8_t  g_tcp_isn_deterministic = 0u;
#endif
static uint32_t g_tcp_isn_counter = 0u;
static uint8_t  g_tcp_isn_secret[16] = {0};
static uint8_t  g_tcp_isn_secret_set = 0u;
static tcp_output_hook_t g_tcp_output_hook = NULL;
static void *g_tcp_output_ctx = NULL;
static tcp_clock_fn_t g_tcp_clock_fn = NULL;
static void *g_tcp_clock_ctx = NULL;
static tcp_retx_entry_t g_retx_pool[TCP_RETX_POOL_SIZE];
static uint32_t g_tcp_retx_pool_capacity = TCP_RETX_POOL_SIZE;
static uint32_t g_tcp_retx_per_socket_quota = 0u;
static uint32_t g_tcp_retx_global_payload_budget = 0xFFFFFFFFu; /* 0xFFFFFFFF = unlimited */
static uint32_t g_tcp_retx_exhausted = 0u;
static uint32_t g_tcp_close_backpressure = 0u;
static uint32_t g_tcp_deferred_frees = 0u;
static uint32_t g_tcp_flow_control_backpressure = 0u;
static uint32_t g_tcp_zero_window_events = 0u;
static uint32_t g_tcp_persist_probes = 0u;
static uint32_t g_tcp_window_reopenings = 0u;
static uint32_t g_tcp_stale_window_updates = 0u;
static uint32_t g_tcp_tx_after_recovery = 0u;
static uint32_t g_tcp_rtt_samples = 0u;
static uint32_t g_tcp_rtt_rejected = 0u;
static uint32_t g_tcp_retransmissions = 0u;
static uint32_t g_tcp_timeout_events = 0u;
static uint32_t g_tcp_fast_retransmits = 0u;
static uint32_t g_tcp_recovery_episodes = 0u;
static uint32_t g_tcp_timeout_reductions = 0u;
static uint32_t g_tcp_cc_backpressure = 0u;

/* Bounded shared out-of-order reassembly pool and limits. */
static tcp_reasm_entry_t g_reasm_pool[TCP_REASM_POOL_ARRAY_SIZE];
static uint32_t g_tcp_reasm_pool_capacity = TCP_REASM_POOL_SLOTS;
static uint32_t g_reasm_bytes_used = 0u;
static uint32_t g_reasm_peak_bytes = 0u;
static uint32_t g_reasm_segments_used = 0u;
static uint32_t g_reasm_global_bytes_limit = TCP_REASM_DEFAULT_GLOBAL_BYTES;
static uint32_t g_reasm_sock_bytes_limit = TCP_REASM_DEFAULT_SOCK_BYTES;
static uint32_t g_reasm_sock_segments_limit = TCP_REASM_DEFAULT_SOCK_SEGMENTS;
static uint32_t g_tcp_reasm_stored_segments = 0u;
static uint32_t g_tcp_reasm_duplicate_segments = 0u;
static uint32_t g_tcp_reasm_overlap_segments = 0u;
static uint32_t g_tcp_reasm_conflicting_overlaps = 0u;
static uint32_t g_tcp_reasm_pool_exhaustions = 0u;
static uint32_t g_tcp_reasm_hits = 0u;
static uint32_t g_tcp_reasm_fin_queued = 0u;

/* Bounded SACK state and counters. */
static int g_tcp_sack_enabled = 1;
static int g_tcp_wscale_enabled = 1;
static uint32_t g_tcp_sack_blocks_received = 0u;
static uint32_t g_tcp_sack_invalid_blocks = 0u;
static uint32_t g_tcp_sack_selective_retransmits = 0u;

static void tcp_persist_clear(socket_t *sock);
static void tcp_persist_sync(socket_t *sock);
static void tcp_set_initial_peer_window(socket_t *sock, uint16_t wnd,
                                        uint32_t seg_seq, uint32_t seg_ack);
static int tcp_update_peer_window(socket_t *sock, uint16_t seg_wnd,
                                  uint32_t seg_seq, uint32_t seg_ack,
                                  int ack_progress);

static uint64_t sip_rotl64(uint64_t x, int b) {
    return (x << b) | (x >> (64 - b));
}

static uint64_t sip_load64_le(const uint8_t *p) {
    return ((uint64_t)p[0]) |
           ((uint64_t)p[1] << 8) |
           ((uint64_t)p[2] << 16) |
           ((uint64_t)p[3] << 24) |
           ((uint64_t)p[4] << 32) |
           ((uint64_t)p[5] << 40) |
           ((uint64_t)p[6] << 48) |
           ((uint64_t)p[7] << 56);
}

#define SIP_ROUND() do { \
    v0 += v1; v1 = sip_rotl64(v1, 13); v1 ^= v0; v0 = sip_rotl64(v0, 32); \
    v2 += v3; v3 = sip_rotl64(v3, 16); v3 ^= v2; \
    v0 += v3; v3 = sip_rotl64(v3, 21); v3 ^= v0; \
    v2 += v1; v1 = sip_rotl64(v1, 17); v1 ^= v2; v2 = sip_rotl64(v2, 32); \
} while (0)

/* Standard SipHash-2-4 PRF (Aumasson & Bernstein 2012) for RFC 6528 ISN generation. */
static uint64_t tcp_siphash24(const uint8_t key[16], const uint8_t *in, size_t inlen) {
    uint64_t k0 = sip_load64_le(key);
    uint64_t k1 = sip_load64_le(key + 8);
    uint64_t v0 = 0x736f6d6570736575ULL ^ k0;
    uint64_t v1 = 0x646f72616e646f6dULL ^ k1;
    uint64_t v2 = 0x6c7967656e657261ULL ^ k0;
    uint64_t v3 = 0x7465646279746573ULL ^ k1;

    uint64_t b = ((uint64_t)inlen) << 56;
    const uint8_t *end = in + (inlen - (inlen % 8));
    for (; in != end; in += 8) {
        uint64_t m = sip_load64_le(in);
        v3 ^= m;
        SIP_ROUND();
        SIP_ROUND();
        v0 ^= m;
    }

    int left = (int)(inlen & 7);
    switch (left) {
        case 7: b |= ((uint64_t)in[6]) << 48; /* fall through */
        case 6: b |= ((uint64_t)in[5]) << 40; /* fall through */
        case 5: b |= ((uint64_t)in[4]) << 32; /* fall through */
        case 4: b |= ((uint64_t)in[3]) << 24; /* fall through */
        case 3: b |= ((uint64_t)in[2]) << 16; /* fall through */
        case 2: b |= ((uint64_t)in[1]) << 8;  /* fall through */
        case 1: b |= ((uint64_t)in[0]);       /* fall through */
        case 0: break;
    }

    v3 ^= b;
    SIP_ROUND();
    SIP_ROUND();
    v0 ^= b;

    v2 ^= 0xff;
    SIP_ROUND();
    SIP_ROUND();
    SIP_ROUND();
    SIP_ROUND();

    return v0 ^ v1 ^ v2 ^ v3;
}

static uint64_t tcp_now_ms(void) {
    if (!g_tcp_clock_fn) {
        return 0;
    }
    return g_tcp_clock_fn(g_tcp_clock_ctx);
}

/* Overflow-safe monotonic deadline arithmetic. */
static uint64_t tcp_deadline_from(uint64_t now, uint32_t delta_ms) {
    if (UINT64_MAX - now < (uint64_t)delta_ms) {
        return UINT64_MAX;
    }
    return now + (uint64_t)delta_ms;
}

static uint32_t tcp_rto_clamp(uint64_t rto_ms) {
    if (rto_ms < TCP_MIN_RTO_MS) {
        return TCP_MIN_RTO_MS;
    }
    if (rto_ms > TCP_MAX_RTO_MS) {
        return TCP_MAX_RTO_MS;
    }
    return (uint32_t)rto_ms;
}

/* RFC 6298 RTO = SRTT + max(G, 4*RTTVAR), bounded. SRTT and RTTVAR are
 * stored in 1/8 ms units so repeated fractional updates do not drift. */
static uint32_t tcp_rto_from_estimator(const socket_t *sock) {
    uint64_t rttvar_term_q8 = 4ull * (uint64_t)sock->tcp_rttvar_q8;
    uint64_t granularity_q8 = (uint64_t)TCP_RTO_GRANULARITY_MS * 8ull;
    if (rttvar_term_q8 < granularity_q8) {
        rttvar_term_q8 = granularity_q8;
    }
    uint64_t rto_q8 = (uint64_t)sock->tcp_srtt_q8 + rttvar_term_q8;
    uint64_t rto_ms = (rto_q8 + 7ull) / 8ull;
    return tcp_rto_clamp(rto_ms);
}

static uint32_t tcp_initial_rto(const socket_t *sock) {
    return (sock && sock->tcp_initial_rto_ms > 0u)
               ? sock->tcp_initial_rto_ms
               : TCP_INITIAL_RTO_MS;
}

static void tcp_rtt_reset_estimator(socket_t *sock) {
    if (!sock) {
        return;
    }
    sock->tcp_srtt_q8 = 0u;
    sock->tcp_rttvar_q8 = 0u;
    sock->tcp_rtt_valid = 0u;
    sock->tcp_rto_ms = tcp_initial_rto(sock);
}

static void tcp_rtt_reset_connection(socket_t *sock) {
    if (!sock) {
        return;
    }
    tcp_rtt_reset_estimator(sock);
    sock->tcp_rtt_samples = 0u;
    sock->tcp_rtt_rejected = 0u;
    sock->tcp_timeout_events = 0u;
}

static void tcp_rtt_apply_sample(socket_t *sock, uint32_t sample_ms) {
    uint32_t r = (sample_ms > TCP_MAX_RTO_MS) ? TCP_MAX_RTO_MS : sample_ms;
    uint32_t r_q8 = r * 8u;
    if (!sock->tcp_rtt_valid) {
        sock->tcp_srtt_q8 = r_q8;
        sock->tcp_rttvar_q8 = r * 4u; /* R/2 in 1/8 ms units */
        sock->tcp_rtt_valid = 1u;
    } else {
        uint32_t diff_q8 = (sock->tcp_srtt_q8 >= r_q8)
                               ? (sock->tcp_srtt_q8 - r_q8)
                               : (r_q8 - sock->tcp_srtt_q8);
        uint64_t new_var = (3ull * (uint64_t)sock->tcp_rttvar_q8 +
                            (uint64_t)diff_q8 + 2ull) / 4ull;
        uint64_t new_srtt = (7ull * (uint64_t)sock->tcp_srtt_q8 +
                             (uint64_t)r_q8 + 4ull) / 8ull;
        sock->tcp_rttvar_q8 = (uint32_t)new_var;
        sock->tcp_srtt_q8 = (uint32_t)new_srtt;
    }
    sock->tcp_rto_ms = tcp_rto_from_estimator(sock);
    sock->tcp_rtt_samples++;
    g_tcp_rtt_samples++;
}

/* A valid ACK clears timeout backoff for future sends while preserving any
 * unacknowledged retransmission entries and their existing deadlines. */
static void tcp_rto_recover_after_ack(socket_t *sock) {
    if (!sock) {
        return;
    }
    if (sock->tcp_rtt_valid) {
        sock->tcp_rto_ms = tcp_rto_from_estimator(sock);
    } else {
        sock->tcp_rto_ms = tcp_initial_rto(sock);
    }
}

static int tcp_isn_ready(void) {
#if defined(BHARAT_HOST_TEST)
    if (g_tcp_isn_deterministic) {
        return 1;
    }
#endif
    return g_tcp_isn_secret_set != 0u;
}

static uint32_t tcp_next_isn(uint32_t local_ip, uint16_t local_port,
                             uint32_t remote_ip, uint16_t remote_port) {
#if defined(BHARAT_HOST_TEST)
    if (g_tcp_isn_deterministic) {
        uint32_t isn = g_tcp_isn;
        g_tcp_isn += 64000u;
        return isn;
    }
#endif

    uint8_t tuple[12];
    memcpy(tuple + 0, &local_ip, 4);
    memcpy(tuple + 4, &remote_ip, 4);
    memcpy(tuple + 8, &local_port, 2);
    memcpy(tuple + 10, &remote_port, 2);

    uint32_t f = (uint32_t)tcp_siphash24(g_tcp_isn_secret, tuple, sizeof(tuple));
    /* M(t): 4-microsecond clock increment (250 ticks per millisecond) per RFC 793/6528. */
    uint32_t m = (uint32_t)(tcp_now_ms() * 250u);
    g_tcp_isn_counter++;
    return f + m + g_tcp_isn_counter;
}

void tcp_set_isn_secret(const uint8_t key[16]) {
    if (!key) {
        return;
    }
    uint8_t nonzero = 0u;
    for (size_t i = 0; i < sizeof(g_tcp_isn_secret); i++) {
        nonzero |= key[i];
    }
    if (nonzero == 0u) {
        return;
    }
    memcpy(g_tcp_isn_secret, key, sizeof(g_tcp_isn_secret));
    g_tcp_isn_secret_set = 1u;
#if defined(BHARAT_HOST_TEST)
    g_tcp_isn_deterministic = 0u;
#endif
}

void tcp_clear_isn_secret(void) {
    memset(g_tcp_isn_secret, 0, sizeof(g_tcp_isn_secret));
    g_tcp_isn_secret_set = 0u;
}

void tcp_set_isn_seed(uint32_t seed) {
#if defined(BHARAT_HOST_TEST)
    g_tcp_isn = seed;
    g_tcp_isn_deterministic = 1u;
#else
    (void)seed;
#endif
}

void tcp_clear_isn_seed(void) {
#if defined(BHARAT_HOST_TEST)
    g_tcp_isn_deterministic = 0u;
#endif
}

void tcp_set_output_hook(tcp_output_hook_t hook, void *ctx) {
    g_tcp_output_hook = hook;
    g_tcp_output_ctx = ctx;
}

void tcp_set_clock(tcp_clock_fn_t clock_fn, void *ctx) {
    g_tcp_clock_fn = clock_fn;
    g_tcp_clock_ctx = ctx;
}

int tcp_set_retx_config(int sock_id, uint32_t initial_rto_ms, uint8_t max_retries) {
    socket_t *sock = socket_get(sock_id);
    if (!sock || initial_rto_ms == 0 || initial_rto_ms > TCP_MAX_RTO_MS) {
        return -1;
    }
    sock->tcp_initial_rto_ms = initial_rto_ms;
    sock->tcp_max_retries = max_retries;
    tcp_rtt_reset_connection(sock);
    return 0;
}

int tcp_set_persist_config(int sock_id, uint32_t interval_ms, uint8_t max_probes) {
    socket_t *sock = socket_get(sock_id);
    if (!sock || interval_ms == 0u || interval_ms > TCP_PERSIST_MAX_INTERVAL_MS ||
        max_probes > TCP_PERSIST_MAX_PROBES_LIMIT) {
        return -1;
    }
    sock->tcp_persist_interval_ms = interval_ms;
    sock->tcp_persist_max_probes = max_probes;
    sock->tcp_persist_probes = 0u;
    sock->tcp_persist_armed = 0u;
    sock->tcp_persist_deadline_ms = 0u;
    tcp_persist_sync(sock);
    return 0;
}

void tcp_retx_reset_all(void) {
    memset(g_retx_pool, 0, sizeof(g_retx_pool));
    g_tcp_retx_exhausted = 0u;
    g_tcp_close_backpressure = 0u;
    g_tcp_deferred_frees = 0u;
    g_tcp_flow_control_backpressure = 0u;
    g_tcp_zero_window_events = 0u;
    g_tcp_persist_probes = 0u;
    g_tcp_window_reopenings = 0u;
    g_tcp_stale_window_updates = 0u;
    g_tcp_tx_after_recovery = 0u;
    g_tcp_rtt_samples = 0u;
    g_tcp_rtt_rejected = 0u;
    g_tcp_retransmissions = 0u;
    g_tcp_timeout_events = 0u;
    g_tcp_fast_retransmits = 0u;
    g_tcp_recovery_episodes = 0u;
    g_tcp_timeout_reductions = 0u;
    g_tcp_cc_backpressure = 0u;
    g_tcp_sack_blocks_received = 0u;
    g_tcp_sack_invalid_blocks = 0u;
    g_tcp_sack_selective_retransmits = 0u;
    memset(g_reasm_pool, 0, sizeof(g_reasm_pool));
    g_reasm_bytes_used = 0u;
    g_reasm_peak_bytes = 0u;
    g_reasm_segments_used = 0u;
    g_reasm_global_bytes_limit = TCP_REASM_DEFAULT_GLOBAL_BYTES;
    g_reasm_sock_bytes_limit = TCP_REASM_DEFAULT_SOCK_BYTES;
    g_reasm_sock_segments_limit = TCP_REASM_DEFAULT_SOCK_SEGMENTS;
    g_tcp_reasm_stored_segments = 0u;
    g_tcp_reasm_duplicate_segments = 0u;
    g_tcp_reasm_overlap_segments = 0u;
    g_tcp_reasm_conflicting_overlaps = 0u;
    g_tcp_reasm_pool_exhaustions = 0u;
    g_tcp_reasm_hits = 0u;
    g_tcp_reasm_fin_queued = 0u;
    g_tcp_sack_blocks_received = 0u;
    g_tcp_sack_invalid_blocks = 0u;
    g_tcp_sack_selective_retransmits = 0u;
}

void tcp_diagnostics_reset(void) {
    g_tcp_retx_exhausted = 0u;
    g_tcp_close_backpressure = 0u;
    g_tcp_deferred_frees = 0u;
    g_tcp_flow_control_backpressure = 0u;
    g_tcp_zero_window_events = 0u;
    g_tcp_persist_probes = 0u;
    g_tcp_window_reopenings = 0u;
    g_tcp_stale_window_updates = 0u;
    g_tcp_tx_after_recovery = 0u;
    g_tcp_rtt_samples = 0u;
    g_tcp_rtt_rejected = 0u;
    g_tcp_retransmissions = 0u;
    g_tcp_timeout_events = 0u;
    g_tcp_fast_retransmits = 0u;
    g_tcp_recovery_episodes = 0u;
    g_tcp_timeout_reductions = 0u;
    g_tcp_cc_backpressure = 0u;
    g_tcp_reasm_stored_segments = 0u;
    g_tcp_reasm_duplicate_segments = 0u;
    g_tcp_reasm_overlap_segments = 0u;
    g_tcp_reasm_conflicting_overlaps = 0u;
    g_tcp_reasm_pool_exhaustions = 0u;
    g_tcp_reasm_hits = 0u;
    g_tcp_reasm_fin_queued = 0u;
    g_reasm_peak_bytes = g_reasm_bytes_used;
}

void tcp_get_diagnostics(tcp_diagnostics_t *out) {
    if (!out) {
        return;
    }
    memset(out, 0, sizeof(*out));
    uint32_t max_rto = 0u;
    uint32_t max_peak = 0u;
    for (int id = 0; id < MAX_SOCKETS; id++) {
        const socket_t *s = socket_get(id);
        if (!s) {
            continue;
        }
        out->sockets_bound++;
        if (s->tcp_state != TCP_STATE_CLOSED && s->tcp_rto_ms > max_rto) {
            max_rto = s->tcp_rto_ms;
        }
        if (s->tcp_cc_peak_inflight > max_peak) {
            max_peak = s->tcp_cc_peak_inflight;
        }
        if (s->tcp_app_closed) {
            out->app_closed_closing++;
        }
        if (s->tcp_state == TCP_STATE_FIN_WAIT_1 ||
            s->tcp_state == TCP_STATE_FIN_WAIT_2 ||
            s->tcp_state == TCP_STATE_CLOSING ||
            s->tcp_state == TCP_STATE_LAST_ACK ||
            s->tcp_state == TCP_STATE_TIME_WAIT) {
            out->closing_total++;
        }
        if (s->tcp_state == TCP_STATE_FIN_WAIT_2) {
            out->fin_wait_2++;
        }
        if (s->tcp_state == TCP_STATE_TIME_WAIT) {
            out->time_wait++;
        }
    }
    for (uint32_t i = 0; i < g_tcp_retx_pool_capacity; i++) {
        if (g_retx_pool[i].in_use) {
            out->retx_in_use++;
        }
    }
    out->retx_exhausted = g_tcp_retx_exhausted;
    out->close_backpressure = g_tcp_close_backpressure;
    out->deferred_frees = g_tcp_deferred_frees;
    out->flow_control_backpressure = g_tcp_flow_control_backpressure;
    out->zero_window_events = g_tcp_zero_window_events;
    out->persist_probes = g_tcp_persist_probes;
    out->window_reopenings = g_tcp_window_reopenings;
    out->stale_window_updates = g_tcp_stale_window_updates;
    out->tx_after_recovery = g_tcp_tx_after_recovery;
    out->rtt_samples = g_tcp_rtt_samples;
    out->rtt_samples_rejected = g_tcp_rtt_rejected;
    out->current_rto_ms = max_rto;
    out->retransmissions = g_tcp_retransmissions;
    out->timeout_events = g_tcp_timeout_events;
    out->fast_retransmits = g_tcp_fast_retransmits;
    out->recovery_episodes = g_tcp_recovery_episodes;
    out->timeout_reductions = g_tcp_timeout_reductions;
    out->cc_backpressure = g_tcp_cc_backpressure;
    out->peak_inflight_bytes = max_peak;
    out->reasm_bytes_used = g_reasm_bytes_used;
    out->reasm_peak_bytes = g_reasm_peak_bytes;
    out->reasm_segments_used = g_reasm_segments_used;
    out->reasm_stored_segments = g_tcp_reasm_stored_segments;
    out->reasm_duplicate_segments = g_tcp_reasm_duplicate_segments;
    out->reasm_overlap_segments = g_tcp_reasm_overlap_segments;
    out->reasm_conflicting_overlaps = g_tcp_reasm_conflicting_overlaps;
    out->reasm_pool_exhaustions = g_tcp_reasm_pool_exhaustions;
    out->reasm_hits = g_tcp_reasm_hits;
    out->reasm_fin_queued = g_tcp_reasm_fin_queued;
    out->sack_enabled = (uint32_t)g_tcp_sack_enabled;
    out->wscale_enabled = (uint32_t)g_tcp_wscale_enabled;
    out->window_scale_enabled = (uint32_t)g_tcp_wscale_enabled;
    out->sack_blocks_received = g_tcp_sack_blocks_received;
    out->sack_invalid_blocks = g_tcp_sack_invalid_blocks;
    out->sack_selective_retransmits = g_tcp_sack_selective_retransmits;
}

int tcp_get_rtt_diagnostics(int sock_id, tcp_rtt_diagnostics_t *out) {
    socket_t *sock = socket_get(sock_id);
    if (!sock || !out) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    out->srtt_ms = (sock->tcp_srtt_q8 + 4u) / 8u;
    out->rttvar_ms = (sock->tcp_rttvar_q8 + 4u) / 8u;
    out->rto_ms = sock->tcp_rto_ms;
    out->samples = sock->tcp_rtt_samples;
    out->rejected_samples = sock->tcp_rtt_rejected;
    out->retransmissions = sock->tcp_retx_count;
    out->timeout_events = sock->tcp_timeout_events;
    return 0;
}

int tcp_get_cc_diagnostics(int sock_id, tcp_cc_diagnostics_t *out) {
    socket_t *sock = socket_get(sock_id);
    if (!sock || !out) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    out->cwnd_bytes = sock->tcp_cwnd;
    out->ssthresh_bytes = sock->tcp_ssthresh;
    out->in_flight_bytes = sock->tcp_seq - sock->tcp_snd_una;
    out->acked_bytes = sock->tcp_cc_acked_bytes;
    out->dup_acks = sock->tcp_dup_acks;
    out->fast_retransmits = sock->tcp_cc_fast_retx;
    out->recovery_episodes = sock->tcp_cc_recovery_episodes;
    out->timeout_reductions = sock->tcp_cc_timeout_reductions;
    out->backpressure_events = sock->tcp_cc_backpressure;
    out->peak_inflight_bytes = sock->tcp_cc_peak_inflight;
    out->state = sock->tcp_cc_state;
    out->in_recovery = sock->tcp_cc_in_recovery;
    return 0;
}

void tcp_retx_clear_socket(int sock_id) {
    for (uint32_t i = 0; i < g_tcp_retx_pool_capacity; i++) {
        if (g_retx_pool[i].in_use && g_retx_pool[i].sock_id == sock_id) {
            g_retx_pool[i].in_use = 0;
        }
    }
}

static int tcp_set_retx_pool_config_impl(uint32_t global_entries,
                                        uint32_t per_socket_quota,
                                        uint32_t global_payload_bytes) {
    if (global_entries == 0u || global_entries > (uint32_t)TCP_RETX_POOL_SIZE) {
        return -1;
    }
    g_tcp_retx_pool_capacity = global_entries;
    g_tcp_retx_per_socket_quota = per_socket_quota;
    g_tcp_retx_global_payload_budget = (global_payload_bytes == 0u)
                                           ? 0xFFFFFFFFu
                                           : global_payload_bytes;
    return 0;
}

int tcp_set_retx_pool_config(uint32_t global_entries, uint32_t per_socket_quota,
                             uint32_t global_payload_bytes) {
    return tcp_set_retx_pool_config_impl(global_entries, per_socket_quota,
                                         global_payload_bytes);
}

int tcp_set_retx_pool_capacity(uint32_t global_entries) {
    uint32_t quota = g_tcp_retx_per_socket_quota;
    uint32_t budget = g_tcp_retx_global_payload_budget;
    if (budget == 0xFFFFFFFFu) {
        budget = 0u;
    }
    return tcp_set_retx_pool_config_impl(global_entries, quota, budget);
}

int tcp_set_retx_per_socket_quota(uint32_t quota) {
    return tcp_set_retx_pool_config_impl(g_tcp_retx_pool_capacity, quota,
                                         (g_tcp_retx_global_payload_budget == 0xFFFFFFFFu)
                                             ? 0u
                                             : g_tcp_retx_global_payload_budget);
}

int tcp_set_retx_global_payload_budget(uint32_t bytes) {
    return tcp_set_retx_pool_config_impl(g_tcp_retx_pool_capacity,
                                         g_tcp_retx_per_socket_quota, bytes);
}

int tcp_set_retransmission_pool_config(uint32_t global_entries,
                                      uint32_t per_socket_quota,
                                      uint32_t global_payload_bytes) {
    return tcp_set_retx_pool_config_impl(global_entries, per_socket_quota,
                                         global_payload_bytes);
}

int tcp_set_retx_config_pool(uint32_t global_entries, uint32_t per_socket_quota,
                             uint32_t global_payload_bytes) {
    return tcp_set_retx_pool_config_impl(global_entries, per_socket_quota,
                                         global_payload_bytes);
}

uint32_t tcp_retx_queue_count(int sock_id) {
    uint32_t count = 0;
    for (uint32_t i = 0; i < g_tcp_retx_pool_capacity; i++) {
        if (g_retx_pool[i].in_use && g_retx_pool[i].sock_id == sock_id) {
            count++;
        }
    }
    return count;
}

static int tcp_retx_enqueue(socket_t *sock,
                            uint32_t src_ip, uint16_t src_port,
                            uint32_t dst_ip, uint16_t dst_port,
                            uint32_t seq, uint32_t seq_end,
                            uint8_t flags, const uint8_t *data, uint16_t len) {
    if (!sock || len > TCP_RETX_MAX_PAYLOAD) {
        return -1;
    }
    if (len > 0 && !data) {
        return -1;
    }
    if (g_tcp_retx_pool_capacity == 0u) {
        return -1;
    }
    if (g_tcp_retx_per_socket_quota > 0u) {
        uint32_t queued = 0u;
        for (uint32_t i = 0; i < g_tcp_retx_pool_capacity; i++) {
            if (g_retx_pool[i].in_use && g_retx_pool[i].sock_id == sock->id) {
                queued++;
            }
        }
        if (queued >= g_tcp_retx_per_socket_quota) {
            return -1;
        }
    }
    if (g_tcp_retx_global_payload_budget != 0xFFFFFFFFu) {
        uint64_t used = 0u;
        for (uint32_t i = 0; i < g_tcp_retx_pool_capacity; i++) {
            if (g_retx_pool[i].in_use) {
                used += g_retx_pool[i].len;
            }
        }
        if (used + (uint64_t)len > (uint64_t)g_tcp_retx_global_payload_budget) {
            return -1;
        }
    }

    for (uint32_t i = 0; i < g_tcp_retx_pool_capacity; i++) {
        if (!g_retx_pool[i].in_use) {
            tcp_retx_entry_t *e = &g_retx_pool[i];
            e->in_use = 1;
            e->sock_id = sock->id;
            e->seq = seq;
            e->seq_end = seq_end;
            e->src_ip = src_ip;
            e->dst_ip = dst_ip;
            e->src_port = src_port;
            e->dst_port = dst_port;
            e->flags = flags;
            e->len = len;
            e->retries = 0;
            e->retransmitted = 0u;
            e->sack = 0u;
            e->rto_ms = (sock->tcp_rto_ms > 0) ? sock->tcp_rto_ms : TCP_INITIAL_RTO_MS;
            if (g_tcp_clock_fn) {
                e->tx_time_ms = tcp_now_ms();
                e->tx_time_valid = 1u;
            } else {
                e->tx_time_ms = 0;
                e->tx_time_valid = 0u;
            }
            e->deadline_ms = tcp_deadline_from(tcp_now_ms(), e->rto_ms);
            if (len > 0) {
                memcpy(e->data, data, len);
            }
            return (int)i;
        }
    }
    return -1;
}

static void tcp_retx_cancel_slot(int slot, int sock_id, uint32_t seq) {
    if (slot < 0 || (uint32_t)slot >= g_tcp_retx_pool_capacity) {
        return;
    }
    tcp_retx_entry_t *e = &g_retx_pool[slot];
    if (e->in_use && e->sock_id == sock_id && e->seq == seq) {
        e->in_use = 0;
    }
}

/* Release acknowledged retransmission entries and take at most one RTT
 * sample per cumulative ACK. Karn's algorithm: if any newly acknowledged
 * segment was retransmitted, the sample is ambiguous and is rejected. */
static void tcp_retx_ack(socket_t *sock, uint32_t snd_una) {
    if (!sock) {
        return;
    }
    int newly_acked = 0;
    int ambiguous = 0;
    int have_candidate = 0;
    uint32_t candidate_seq_end = 0u;
    uint64_t candidate_tx_time = 0;
    uint8_t candidate_time_valid = 0u;

    for (uint32_t i = 0; i < g_tcp_retx_pool_capacity; i++) {
        tcp_retx_entry_t *e = &g_retx_pool[i];
        if (!e->in_use || e->sock_id != sock->id || !tcp_seq_le(e->seq_end, snd_una)) {
            continue;
        }
        if (e->retransmitted) {
            ambiguous = 1;
        }
        if (!have_candidate || tcp_seq_gt(e->seq_end, candidate_seq_end) ||
            (e->seq_end == candidate_seq_end && e->tx_time_ms > candidate_tx_time)) {
            have_candidate = 1;
            candidate_seq_end = e->seq_end;
            candidate_tx_time = e->tx_time_ms;
            candidate_time_valid = e->tx_time_valid;
        }
        e->in_use = 0;
        newly_acked = 1;
    }

    if (newly_acked) {
        if (ambiguous || !have_candidate || !candidate_time_valid || !g_tcp_clock_fn) {
            g_tcp_rtt_rejected++;
            sock->tcp_rtt_rejected++;
        } else {
            uint64_t now = tcp_now_ms();
            if (now < candidate_tx_time) {
                g_tcp_rtt_rejected++;
                sock->tcp_rtt_rejected++;
            } else {
                uint64_t delta = now - candidate_tx_time;
                uint32_t sample = (delta > TCP_MAX_RTO_MS)
                                      ? TCP_MAX_RTO_MS
                                      : (uint32_t)delta;
                tcp_rtt_apply_sample(sock, sample);
            }
        }
    }
    tcp_rto_recover_after_ack(sock);
}

static int tcp_retx_find_byte(int sock_id, uint32_t seq, uint8_t *out_byte,
                              int mark_retransmitted) {
    if (!out_byte) {
        return 0;
    }
    for (uint32_t i = 0; i < g_tcp_retx_pool_capacity; i++) {
        tcp_retx_entry_t *e = &g_retx_pool[i];
        if (!e->in_use || e->sock_id != sock_id || e->len == 0u) {
            continue;
        }
        uint32_t offset = seq - e->seq;
        if (offset < (uint32_t)e->len) {
            *out_byte = e->data[offset];
            if (mark_retransmitted) {
                e->retransmitted = 1u;
            }
            return 1;
        }
    }
    return 0;
}

tcp_state_t tcp_get_state(int sock_id) {
    socket_t *sock = socket_get(sock_id);
    if (!sock) {
        return TCP_STATE_CLOSED;
    }
    return sock->tcp_state;
}

const char *tcp_state_name(tcp_state_t state) {
    switch (state) {
        case TCP_STATE_CLOSED:       return "CLOSED";
        case TCP_STATE_LISTEN:       return "LISTEN";
        case TCP_STATE_SYN_SENT:     return "SYN_SENT";
        case TCP_STATE_SYN_RECEIVED: return "SYN_RECEIVED";
        case TCP_STATE_ESTABLISHED:  return "ESTABLISHED";
        case TCP_STATE_FIN_WAIT_1:   return "FIN_WAIT_1";
        case TCP_STATE_FIN_WAIT_2:   return "FIN_WAIT_2";
        case TCP_STATE_CLOSE_WAIT:   return "CLOSE_WAIT";
        case TCP_STATE_CLOSING:      return "CLOSING";
        case TCP_STATE_LAST_ACK:     return "LAST_ACK";
        case TCP_STATE_TIME_WAIT:    return "TIME_WAIT";
        default:                     return "UNKNOWN";
    }
}

static uint32_t tcp_resolve_src_ip(socket_t *sock, uint32_t dst_ip) {
    if (sock && sock->local_ip != SOCK_ANY_IP) {
        return sock->local_ip;
    }
    return ipv4_get_source_ip(dst_ip);
}

static int tcp_emit_segment(uint32_t src_ip, uint16_t src_port,
                            uint32_t dst_ip, uint16_t dst_port,
                            uint32_t seq, uint32_t ack,
                            uint8_t flags, uint32_t window,
                            const uint8_t *data, uint16_t len) {
    if (src_ip == 0) {
        return -1;
    }
    if (len > 0 && !data) {
        return -1;
    }

    socket_t *sock = socket_lookup_tcp(src_ip, src_port, dst_ip, dst_port);
    uint8_t optbuf[40];
    uint8_t optlen = 0u;
    memset(optbuf, 0, sizeof(optbuf));
    if (sock) {
        if ((flags & TCP_FLAG_SYN)) {
            if (g_tcp_wscale_enabled && sock->tcp_wscale_permitted_local &&
                (uint16_t)optlen + 3u <= 40u) {
                optbuf[optlen++] = 3u;
                optbuf[optlen++] = 3u;
                uint8_t sh = sock->tcp_rcv_wscale;
                if (sh > 14u) {
                    sh = 14u;
                }
                optbuf[optlen++] = sh;
            }
            if (g_tcp_sack_enabled && sock->tcp_sack_permitted_local &&
                (uint16_t)optlen + 2u <= 40u) {
                optbuf[optlen++] = 4u;
                optbuf[optlen++] = 2u;
            }
        } else if (g_tcp_sack_enabled && (flags & TCP_FLAG_ACK) &&
                   sock->tcp_sack_permitted_remote) {
            uint8_t sacklen = tcp_build_sack_option(sock, optbuf + optlen);
            if ((uint16_t)optlen + (uint16_t)sacklen <= 40u) {
                optlen = (uint8_t)(optlen + sacklen);
            }
        }
    }
    uint8_t padded_optlen = (uint8_t)((optlen + 3u) & ~3u);
    if (padded_optlen > 40u) {
        padded_optlen = 40u;
    }

    uint32_t total_len = sizeof(tcphdr_t) + (uint32_t)padded_optlen + (uint32_t)len;
    if (total_len > (NETBUF_MAX_SIZE - NETBUF_DEFAULT_HEADROOM) || total_len > 0xFFFFu) {
        return -1;
    }

    netbuf_t nb;
    netbuf_init(&nb);

    if (len > 0) {
        uint8_t *payload = netbuf_put(&nb, len);
        if (!payload) {
            return -1;
        }
        memcpy(payload, data, len);
    }

    if (padded_optlen > 0u) {
        uint8_t *opts = netbuf_push(&nb, padded_optlen);
        if (!opts) {
            return -1;
        }
        memset(opts, 0, padded_optlen);
        memcpy(opts, optbuf, optlen);
    }

    tcphdr_t *tcph = (tcphdr_t *)netbuf_push(&nb, sizeof(tcphdr_t));
    if (!tcph) {
        return -1;
    }

    memset(tcph, 0, sizeof(tcphdr_t));
    tcph->source = bnet_htons(src_port);
    tcph->dest = bnet_htons(dst_port);
    tcph->seq = bnet_htonl(seq);
    tcph->ack_seq = (flags & TCP_FLAG_ACK) ? bnet_htonl(ack) : 0;
    tcph->doff = (uint16_t)(5u + padded_optlen / 4u);
    tcph->fin = (flags & TCP_FLAG_FIN) ? 1u : 0u;
    tcph->syn = (flags & TCP_FLAG_SYN) ? 1u : 0u;
    tcph->rst = (flags & TCP_FLAG_RST) ? 1u : 0u;
    tcph->psh = (flags & TCP_FLAG_PSH) ? 1u : 0u;
    tcph->ack = (flags & TCP_FLAG_ACK) ? 1u : 0u;
    tcph->urg = (flags & TCP_FLAG_URG) ? 1u : 0u;
    uint32_t wire_window = window;
    if (sock && !(flags & TCP_FLAG_SYN)) {
        uint8_t sh = sock->tcp_rcv_wscale;
        if (sh > 14u) {
            sh = 14u;
        }
        wire_window = window >> sh;
    }
    if (wire_window > 65535u) {
        wire_window = 65535u;
    }
    tcph->window = bnet_htons((uint16_t)wire_window);
    tcph->check = 0;
    tcph->urg_ptr = 0;

    tcph->check = net_csum_tcp_ipv4(tcph, total_len, src_ip, dst_ip);

    if (g_tcp_output_hook) {
        return g_tcp_output_hook(&nb, src_ip, dst_ip, g_tcp_output_ctx);
    }
    return ipv4_tx(&nb, dst_ip, IPPROTO_TCP);
}

int tcp_send_rst(uint32_t src_ip, uint16_t src_port,
                 uint32_t dst_ip, uint16_t dst_port,
                 uint32_t seq, uint32_t ack, uint8_t has_ack) {
    uint8_t flags = TCP_FLAG_RST | (has_ack ? TCP_FLAG_ACK : 0u);
    return tcp_emit_segment(src_ip, src_port, dst_ip, dst_port,
                            seq, has_ack ? ack : 0u, flags, 0, NULL, 0);
}

/* ------------------------------------------------------------------------- */
/* Lightweight Reno-style congestion control (RFC 5681 baseline, bounded).    */
/* ------------------------------------------------------------------------- */

static uint32_t tcp_cc_flight(const socket_t *sock) {
    return sock ? (sock->tcp_seq - sock->tcp_snd_una) : 0u;
}

static void tcp_cc_reset_state(socket_t *sock) {
    if (!sock) {
        return;
    }
    sock->tcp_cwnd = TCP_CC_INITIAL_CWND;
    sock->tcp_ssthresh = TCP_CC_MAX_CWND;
    sock->tcp_dup_acks = 0u;
    sock->tcp_recover_seq = 0u;
    sock->tcp_cc_state = TCP_CC_SLOW_START;
    sock->tcp_cc_in_recovery = 0u;
    sock->tcp_cc_last_tx_ms = 0u;
    sock->tcp_cc_last_tx_valid = 0u;
}

static void tcp_cc_reset_connection(socket_t *sock) {
    if (!sock) {
        return;
    }
    tcp_cc_reset_state(sock);
    sock->tcp_cc_acked_bytes = 0u;
    sock->tcp_cc_fast_retx = 0u;
    sock->tcp_cc_recovery_episodes = 0u;
    sock->tcp_cc_timeout_reductions = 0u;
    sock->tcp_cc_backpressure = 0u;
    sock->tcp_cc_peak_inflight = 0u;
}

static uint32_t tcp_cc_half_flight(const socket_t *sock) {
    uint32_t flight = tcp_cc_flight(sock);
    uint32_t half = flight / 2u;
    uint32_t min_ssthresh = 2u * TCP_CC_MSS;
    if (half < min_ssthresh) {
        half = min_ssthresh;
    }
    if (half > TCP_CC_MAX_CWND) {
        half = TCP_CC_MAX_CWND;
    }
    return half;
}

/* Retransmit the earliest outstanding retransmission entry for a socket,
 * reusing its existing pool slot and payload ownership. */
static int tcp_cc_fast_retransmit(socket_t *sock) {
    if (!sock) {
        return 0;
    }
    tcp_retx_entry_t *best = NULL;
    for (uint32_t i = 0; i < g_tcp_retx_pool_capacity; i++) {
        tcp_retx_entry_t *e = &g_retx_pool[i];
        if (!e->in_use || e->sock_id != sock->id) {
            continue;
        }
        if (e->sack) {
            continue; /* Do not retransmit selectively acknowledged data. */
        }
        if (!best || tcp_seq_lt(e->seq, best->seq)) {
            best = e;
        }
    }
    if (!best) {
        return 0;
    }
    uint32_t ack = (best->flags & TCP_FLAG_ACK) ? sock->tcp_ack : 0u;
    int rc = tcp_emit_segment(best->src_ip, best->src_port,
                              best->dst_ip, best->dst_port,
                              best->seq, ack, best->flags, sock->tcp_window,
                              (best->len > 0) ? best->data : NULL, best->len);
    if (rc != 0) {
        return 0;
    }
    best->retransmitted = 1u;
    if (best->retries < 255u) {
        best->retries++;
    }
    best->deadline_ms = tcp_deadline_from(tcp_now_ms(), best->rto_ms);
    sock->tcp_retx_count++;
    g_tcp_retransmissions++;
    sock->tcp_cc_fast_retx++;
    g_tcp_fast_retransmits++;
    g_tcp_sack_selective_retransmits++;
    return 1;
}

static void tcp_cc_on_dup_ack(socket_t *sock) {
    if (!sock || !tcp_seq_gt(sock->tcp_seq, sock->tcp_snd_una)) {
        return;
    }
    if (sock->tcp_dup_acks < UINT32_MAX) {
        sock->tcp_dup_acks++;
    }
    if (sock->tcp_cc_in_recovery) {
        return; /* Never reduce cwnd twice for the same recovery episode. */
    }
    if (sock->tcp_dup_acks < TCP_CC_DUP_ACK_THRESHOLD) {
        return;
    }
    sock->tcp_cc_in_recovery = 1u;
    sock->tcp_recover_seq = sock->tcp_seq;
    sock->tcp_ssthresh = tcp_cc_half_flight(sock);
    sock->tcp_cwnd = sock->tcp_ssthresh;
    sock->tcp_cc_state = TCP_CC_RECOVERY;
    sock->tcp_dup_acks = 0u;
    sock->tcp_cc_recovery_episodes++;
    g_tcp_recovery_episodes++;
    (void)tcp_cc_fast_retransmit(sock);
}

static void tcp_cc_on_ack_progress(socket_t *sock, uint32_t acked_bytes) {
    if (!sock || acked_bytes == 0u) {
        return;
    }
    if (sock->tcp_cc_acked_bytes > UINT32_MAX - acked_bytes) {
        sock->tcp_cc_acked_bytes = UINT32_MAX;
    } else {
        sock->tcp_cc_acked_bytes += acked_bytes;
    }
    sock->tcp_dup_acks = 0u;

    if (sock->tcp_cc_in_recovery) {
        if (tcp_seq_ge(sock->tcp_snd_una, sock->tcp_recover_seq)) {
            sock->tcp_cc_in_recovery = 0u;
            sock->tcp_recover_seq = 0u;
            sock->tcp_cwnd = sock->tcp_ssthresh;
            sock->tcp_cc_state = TCP_CC_CONGESTION_AVOIDANCE;
        } else {
            /* Partial ACK: recovery stays active, retransmit the next hole. */
            sock->tcp_cwnd = sock->tcp_ssthresh;
            (void)tcp_cc_fast_retransmit(sock);
        }
        return;
    }

    if (sock->tcp_cwnd < sock->tcp_ssthresh) {
        uint32_t inc = (acked_bytes > TCP_CC_MSS) ? TCP_CC_MSS : acked_bytes;
        uint64_t next = (uint64_t)sock->tcp_cwnd + (uint64_t)inc;
        if (next > sock->tcp_ssthresh) {
            next = sock->tcp_ssthresh;
        }
        if (next > TCP_CC_MAX_CWND) {
            next = TCP_CC_MAX_CWND;
        }
        sock->tcp_cwnd = (uint32_t)next;
        sock->tcp_cc_state = (sock->tcp_cwnd >= sock->tcp_ssthresh)
                                 ? TCP_CC_CONGESTION_AVOIDANCE
                                 : TCP_CC_SLOW_START;
    } else {
        uint32_t cwnd = sock->tcp_cwnd ? sock->tcp_cwnd : 1u;
        uint64_t inc = ((uint64_t)acked_bytes * TCP_CC_MSS) / (uint64_t)cwnd;
        if (inc < 1u) {
            inc = 1u;
        }
        uint64_t next = (uint64_t)sock->tcp_cwnd + inc;
        if (next > TCP_CC_MAX_CWND) {
            next = TCP_CC_MAX_CWND;
        }
        sock->tcp_cwnd = (uint32_t)next;
        sock->tcp_cc_state = TCP_CC_CONGESTION_AVOIDANCE;
    }
}

static void tcp_cc_on_timeout(socket_t *sock) {
    if (!sock) {
        return;
    }
    for (uint32_t i = 0u; i < g_tcp_retx_pool_capacity; i++) {
        if (g_retx_pool[i].in_use && g_retx_pool[i].sock_id == sock->id) {
            g_retx_pool[i].sack = 0u;
        }
    }
    sock->tcp_ssthresh = tcp_cc_half_flight(sock);
    sock->tcp_cwnd = TCP_CC_MSS;
    sock->tcp_dup_acks = 0u;
    sock->tcp_cc_in_recovery = 0u;
    sock->tcp_recover_seq = 0u;
    sock->tcp_cc_state = TCP_CC_SLOW_START;
    sock->tcp_cc_timeout_reductions++;
    g_tcp_timeout_reductions++;
}

/* Idle restart (RFC 5681 section 4.1): after an idle period longer than the
 * current RTO, cap the next burst at the conservative initial window. */
static void tcp_cc_check_idle(socket_t *sock) {
    if (!sock || !g_tcp_clock_fn || !sock->tcp_cc_last_tx_valid ||
        sock->tcp_cc_in_recovery) {
        return;
    }
    uint64_t now = tcp_now_ms();
    if (now <= sock->tcp_cc_last_tx_ms) {
        return;
    }
    uint64_t idle = now - sock->tcp_cc_last_tx_ms;
    uint64_t threshold = (sock->tcp_rto_ms > 0u) ? sock->tcp_rto_ms : TCP_INITIAL_RTO_MS;
    if (idle > threshold && sock->tcp_cwnd > TCP_CC_INITIAL_CWND) {
        sock->tcp_cwnd = TCP_CC_INITIAL_CWND;
        sock->tcp_cc_state = (sock->tcp_cwnd < sock->tcp_ssthresh)
                                 ? TCP_CC_SLOW_START
                                 : TCP_CC_CONGESTION_AVOIDANCE;
    }
}

/* RFC 793 section 3.9 segment sequence acceptability test. */
static int tcp_seq_acceptable(const socket_t *sock, uint32_t seg_seq, uint32_t seg_len) {
    uint32_t rcv_nxt = sock->tcp_ack;
    uint32_t rcv_wnd = sock->tcp_window;
    uint32_t rcv_end = rcv_nxt + rcv_wnd;

    if (seg_len == 0) {
        if (rcv_wnd == 0) {
            return seg_seq == rcv_nxt;
        }
        return tcp_seq_ge(seg_seq, rcv_nxt) && tcp_seq_lt(seg_seq, rcv_end);
    }

    if (rcv_wnd == 0) {
        return 0;
    }

    uint32_t seg_last = seg_seq + seg_len - 1u;
    int start_ok = tcp_seq_ge(seg_seq, rcv_nxt) && tcp_seq_lt(seg_seq, rcv_end);
    int end_ok = tcp_seq_ge(seg_last, rcv_nxt) && tcp_seq_lt(seg_last, rcv_end);
    return start_ok || end_ok;
}

/* ------------------------------------------------------------------------- */
/* Bounded out-of-order reassembly pool. Determinstic first-wins overlap,    */
/* modular sequence ordering, per-socket quotas and a shared byte budget.    */
/* ------------------------------------------------------------------------- */

/* Available receive capacity accounts for retained out-of-order bytes so a
 * connection never retains more payload than its advertised receive window. */
static uint32_t tcp_rcv_available_window(const socket_t *sock) {
    if (!sock) {
        return 0u;
    }
    if (sock->tcp_ooo_bytes >= (uint32_t)sock->tcp_window) {
        return 0u;
    }
    return (uint32_t)sock->tcp_window - sock->tcp_ooo_bytes;
}

static tcp_reasm_entry_t *tcp_reasm_find_cover(int sock_id, uint32_t seq) {
    for (uint32_t i = 0; i < g_tcp_reasm_pool_capacity; i++) {
        tcp_reasm_entry_t *e = &g_reasm_pool[i];
        if (!e->in_use || e->sock_id != sock_id) {
            continue;
        }
        uint32_t off = seq - e->seq;
        if (off < (uint32_t)e->len) {
            return e;
        }
    }
    return NULL;
}

static void tcp_reasm_consume_bytes(socket_t *sock, uint32_t bytes) {
    if (bytes > g_reasm_bytes_used) {
        g_reasm_bytes_used = 0u;
    } else {
        g_reasm_bytes_used -= bytes;
    }
    if (sock) {
        if (bytes > sock->tcp_ooo_bytes) {
            sock->tcp_ooo_bytes = 0u;
        } else {
            sock->tcp_ooo_bytes -= bytes;
        }
    }
}

static void tcp_reasm_release_entry(tcp_reasm_entry_t *e, socket_t *sock) {
    if (!e || !e->in_use) {
        return;
    }
    uint16_t len = e->len;
    e->in_use = 0u;
    e->len = 0u;
    if (g_reasm_bytes_used >= (uint32_t)len) {
        g_reasm_bytes_used -= (uint32_t)len;
    } else {
        g_reasm_bytes_used = 0u;
    }
    if (g_reasm_segments_used > 0u) {
        g_reasm_segments_used--;
    }
    if (sock) {
        if (sock->tcp_ooo_bytes >= (uint32_t)len) {
            sock->tcp_ooo_bytes -= (uint32_t)len;
        } else {
            sock->tcp_ooo_bytes = 0u;
        }
        if (sock->tcp_ooo_segments > 0u) {
            sock->tcp_ooo_segments--;
        }
    }
}

void tcp_reasm_clear_socket(int sock_id) {
    if (sock_id < 0 || sock_id >= MAX_SOCKETS) {
        return;
    }
    socket_t *sock = socket_get(sock_id);
    for (uint32_t i = 0; i < g_tcp_reasm_pool_capacity; i++) {
        tcp_reasm_entry_t *e = &g_reasm_pool[i];
        if (e->in_use && e->sock_id == sock_id) {
            tcp_reasm_release_entry(e, sock);
        }
    }
    if (sock) {
        sock->tcp_ooo_bytes = 0u;
        sock->tcp_ooo_segments = 0u;
        sock->tcp_ooo_fin_pending = 0u;
        sock->tcp_ooo_fin_seq = 0u;
        sock->tcp_sack_last_valid = 0u;
        sock->tcp_sack_last_seq = 0u;
        sock->tcp_sack_last_len = 0u;
    }
    for (uint32_t i = 0; i < g_tcp_retx_pool_capacity; i++) {
        if (g_retx_pool[i].in_use && g_retx_pool[i].sock_id == sock_id) {
            g_retx_pool[i].sack = 0u;
        }
    }
}

void tcp_sack_clear_socket(int sock_id) {
    tcp_reasm_clear_socket(sock_id);
}

static void tcp_wscale_clear_socket_impl(int sock_id) {
    if (sock_id < 0 || sock_id >= MAX_SOCKETS) {
        return;
    }
    socket_t *sock = socket_get(sock_id);
    if (!sock) {
        return;
    }
    sock->tcp_wscale_local = 0u;
    sock->tcp_wscale_remote = 0u;
    sock->tcp_wscale_permitted_local = 0u;
    sock->tcp_wscale_permitted_remote = 0u;
    sock->tcp_window_scale_local = 0u;
    sock->tcp_window_scale_remote = 0u;
    sock->tcp_rcv_wscale = 0u;
    sock->tcp_snd_wscale = 0u;
    sock->tcp_window_scale = 0u;
    sock->tcp_peer_window_scale = 0u;
}

void tcp_wscale_clear_socket(int sock_id) { tcp_wscale_clear_socket_impl(sock_id); }
void tcp_window_scale_clear_socket(int sock_id) { tcp_wscale_clear_socket_impl(sock_id); }
void tcp_window_scaling_clear_socket(int sock_id) { tcp_wscale_clear_socket_impl(sock_id); }
void tcp_clear_window_scale_socket(int sock_id) { tcp_wscale_clear_socket_impl(sock_id); }

void tcp_set_wscale_enabled(int enabled) { g_tcp_wscale_enabled = enabled ? 1 : 0; }
int tcp_get_wscale_enabled(void) { return g_tcp_wscale_enabled; }
void tcp_set_wscale_config(int enabled) { tcp_set_wscale_enabled(enabled); }
void tcp_set_window_scale_enabled(int enabled) { tcp_set_wscale_enabled(enabled); }
int tcp_get_window_scale_enabled(void) { return tcp_get_wscale_enabled(); }
void tcp_set_window_scale_config(int enabled) { tcp_set_wscale_enabled(enabled); }
void tcp_set_window_scaling_enabled(int enabled) { tcp_set_wscale_enabled(enabled); }
int tcp_get_window_scaling_enabled(void) { return tcp_get_wscale_enabled(); }
void tcp_set_window_scaling_config(int enabled) { tcp_set_wscale_enabled(enabled); }

static void tcp_reasm_reset_connection(socket_t *sock) {
    if (!sock) {
        return;
    }
    tcp_reasm_clear_socket(sock->id);
    sock->tcp_ooo_stored_segments = 0u;
    sock->tcp_ooo_duplicate_segments = 0u;
    sock->tcp_ooo_overlap_segments = 0u;
    sock->tcp_ooo_conflicting_overlaps = 0u;
    sock->tcp_ooo_pool_exhaustions = 0u;
    sock->tcp_ooo_hits = 0u;
}

int tcp_set_reassembly_config(uint32_t global_bytes, uint32_t socket_bytes,
                              uint8_t socket_segments) {
    uint64_t max_bytes = (uint64_t)g_tcp_reasm_pool_capacity *
                         (uint64_t)TCP_REASM_SEG_MAX_PAYLOAD;
    if ((uint64_t)global_bytes > max_bytes ||
        (uint32_t)socket_segments > g_tcp_reasm_pool_capacity) {
        return -1;
    }
    g_reasm_global_bytes_limit = global_bytes;
    g_reasm_sock_bytes_limit = socket_bytes;
    g_reasm_sock_segments_limit = (uint32_t)socket_segments;
    return 0;
}

static int tcp_set_reassembly_pool_config_impl(uint32_t global_slots,
                                              uint32_t global_bytes,
                                              uint32_t socket_bytes,
                                              uint8_t socket_segments) {
    if (global_slots == 0u || global_slots > (uint32_t)TCP_REASM_POOL_SLOTS) {
        return -1;
    }
    uint64_t max_bytes = (uint64_t)global_slots * (uint64_t)TCP_REASM_SEG_MAX_PAYLOAD;
    if ((uint64_t)global_bytes > max_bytes ||
        (uint32_t)socket_segments > global_slots) {
        return -1;
    }
    g_tcp_reasm_pool_capacity = global_slots;
    g_reasm_global_bytes_limit = global_bytes;
    g_reasm_sock_bytes_limit = socket_bytes;
    g_reasm_sock_segments_limit = (uint32_t)socket_segments;
    return 0;
}

int tcp_set_reassembly_pool_config(uint32_t global_slots, uint32_t global_bytes,
                                  uint32_t socket_bytes, uint8_t socket_segments) {
    return tcp_set_reassembly_pool_config_impl(global_slots, global_bytes,
                                             socket_bytes, socket_segments);
}

int tcp_set_reasm_pool_config(uint32_t global_slots, uint32_t global_bytes,
                              uint32_t socket_bytes, uint8_t socket_segments) {
    return tcp_set_reassembly_pool_config_impl(global_slots, global_bytes,
                                             socket_bytes, socket_segments);
}

int tcp_set_reasm_config(uint32_t global_bytes, uint32_t socket_bytes,
                         uint8_t socket_segments) {
    return tcp_set_reassembly_config(global_bytes, socket_bytes, socket_segments);
}

int tcp_get_reassembly_diagnostics(int sock_id, tcp_reassembly_diagnostics_t *out) {
    socket_t *sock = socket_get(sock_id);
    if (!sock || !out) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    out->bytes_retained = sock->tcp_ooo_bytes;
    out->segments_retained = (uint32_t)sock->tcp_ooo_segments;
    out->available_rcv_bytes = tcp_rcv_available_window(sock);
    out->fin_pending = sock->tcp_ooo_fin_pending ? 1u : 0u;
    out->fin_seq = sock->tcp_ooo_fin_seq;
    out->reassembly_hits = sock->tcp_ooo_hits;
    out->stored_segments = sock->tcp_ooo_stored_segments;
    out->duplicate_segments = sock->tcp_ooo_duplicate_segments;
    out->overlap_segments = sock->tcp_ooo_overlap_segments;
    out->conflicting_overlaps = sock->tcp_ooo_conflicting_overlaps;
    out->pool_exhaustions = sock->tcp_ooo_pool_exhaustions;
    out->global_bytes_used = g_reasm_bytes_used;
    out->global_peak_bytes = g_reasm_peak_bytes;
    out->global_segments_used = g_reasm_segments_used;
    out->global_bytes_limit = g_reasm_global_bytes_limit;
    out->socket_bytes_limit = g_reasm_sock_bytes_limit;
    out->socket_segment_limit = g_reasm_sock_segments_limit;
    return 0;
}

void tcp_set_sack_enabled(int enabled) {
    g_tcp_sack_enabled = enabled ? 1 : 0;
}

int tcp_get_sack_enabled(void) {
    return g_tcp_sack_enabled;
}

void tcp_set_sack_config(int enabled) {
    tcp_set_sack_enabled(enabled);
}

int tcp_get_sack_diagnostics(int sock_id, tcp_sack_diagnostics_t *out) {
    socket_t *sock = socket_get(sock_id);
    if (!sock || !out) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    out->sack_permitted_local = sock->tcp_sack_permitted_local ? 1u : 0u;
    out->sack_permitted_remote = sock->tcp_sack_permitted_remote ? 1u : 0u;
    out->sack_blocks_received = sock->tcp_sack_blocks_received;
    out->sack_invalid_blocks = sock->tcp_sack_invalid_blocks;
    out->recovery_boundary = sock->tcp_recover_seq;
    for (uint32_t i = 0; i < g_tcp_retx_pool_capacity; i++) {
        if (!g_retx_pool[i].in_use || g_retx_pool[i].sock_id != sock_id) {
            continue;
        }
        out->scoreboard_entries++;
        if (g_retx_pool[i].sack) {
            out->sacked_segments++;
        } else {
            out->missing_segments++;
        }
    }
    out->selective_retransmissions = sock->tcp_cc_fast_retx;
    return 0;
}

static tcp_reasm_entry_t *tcp_reasm_alloc_entry(socket_t *sock, uint32_t seq,
                                                const uint8_t *data, uint16_t len) {
    for (uint32_t i = 0; i < g_tcp_reasm_pool_capacity; i++) {
        tcp_reasm_entry_t *e = &g_reasm_pool[i];
        if (e->in_use) {
            continue;
        }
        e->in_use = 1u;
        e->sock_id = sock->id;
        e->seq = seq;
        e->len = len;
        if (len > 0u) {
            memcpy(e->data, data, len);
        }
        g_reasm_bytes_used += (uint32_t)len;
        if (g_reasm_bytes_used > g_reasm_peak_bytes) {
            g_reasm_peak_bytes = g_reasm_bytes_used;
        }
        g_reasm_segments_used++;
        sock->tcp_ooo_bytes += (uint32_t)len;
        sock->tcp_ooo_segments++;
        sock->tcp_ooo_stored_segments++;
        g_tcp_reasm_stored_segments++;
        return e;
    }
    return NULL;
}

static int tcp_reasm_can_alloc(const socket_t *sock, uint16_t chunk, uint32_t budget) {
    if (g_reasm_sock_segments_limit == 0u || g_reasm_sock_bytes_limit == 0u ||
        g_reasm_global_bytes_limit == 0u || sock->tcp_ooo_segments >= g_reasm_sock_segments_limit) {
        return 0;
    }
    if ((uint32_t)sock->tcp_ooo_bytes + (uint32_t)chunk > g_reasm_sock_bytes_limit) {
        return 0;
    }
    if (g_reasm_bytes_used + (uint32_t)chunk > g_reasm_global_bytes_limit) {
        return 0;
    }
    if ((uint32_t)chunk > budget) {
        return 0;
    }
    return 1;
}

/* Merge adjacent entries for a socket when the combined payload fits one
 * segment slot, releasing the second slot. */
static void tcp_reasm_coalesce(socket_t *sock) {
    int changed = 1;
    while (changed) {
        changed = 0;
        for (uint32_t i = 0; i < g_tcp_reasm_pool_capacity && !changed; i++) {
            tcp_reasm_entry_t *a = &g_reasm_pool[i];
            if (!a->in_use || a->sock_id != sock->id) {
                continue;
            }
            for (uint32_t j = 0; j < g_tcp_reasm_pool_capacity; j++) {
                if (i == j) {
                    continue;
                }
                tcp_reasm_entry_t *b = &g_reasm_pool[j];
                if (!b->in_use || b->sock_id != sock->id) {
                    continue;
                }
                if (b->seq == a->seq + (uint32_t)a->len &&
                    (uint32_t)a->len + (uint32_t)b->len <= TCP_REASM_SEG_MAX_PAYLOAD) {
                    memcpy(a->data + a->len, b->data, b->len);
                    a->len = (uint16_t)(a->len + b->len);
                    b->in_use = 0u;
                    b->len = 0u;
                    if (g_reasm_segments_used > 0u) {
                        g_reasm_segments_used--;
                    }
                    if (sock->tcp_ooo_segments > 0u) {
                        sock->tcp_ooo_segments--;
                    }
                    changed = 1;
                    break;
                }
            }
        }
    }
}

/* Insert out-of-order payload within the receive window. Existing retained
 * bytes are never overwritten (first-wins); uncovered runs consume quota. */
static void tcp_reasm_insert(socket_t *sock, uint32_t seq,
                             const uint8_t *data, uint16_t len) {
    if (!sock || len == 0u || !data) {
        return;
    }
    typedef struct {
        uint16_t off;
        uint16_t len;
    } reasm_frag_t;
    reasm_frag_t frags[TCP_REASM_POOL_ARRAY_SIZE + 2u];
    uint32_t nfrag = 0u;
    uint32_t new_bytes = 0u;
    int overlap = 0;
    uint32_t conflict_bytes = 0u;

    uint32_t i = 0u;
    while (i < (uint32_t)len) {
        uint32_t cur = seq + i;
        tcp_reasm_entry_t *e = tcp_reasm_find_cover(sock->id, cur);
        if (e) {
            overlap = 1;
            uint32_t off = cur - e->seq;
            while (i < (uint32_t)len && off < (uint32_t)e->len) {
                if (e->data[off] != data[i]) {
                    conflict_bytes++;
                }
                i++;
                off++;
            }
        } else {
            uint16_t start = (uint16_t)i;
            i++;
            while (i < (uint32_t)len &&
                   tcp_reasm_find_cover(sock->id, seq + i) == NULL) {
                i++;
            }
            uint16_t flen = (uint16_t)(i - (uint32_t)start);
            new_bytes += (uint32_t)flen;
            if (nfrag < (TCP_REASM_POOL_ARRAY_SIZE + 2u)) {
                frags[nfrag].off = start;
                frags[nfrag].len = flen;
                nfrag++;
            }
        }
    }

    if (new_bytes == 0u) {
        sock->tcp_ooo_duplicate_segments++;
        g_tcp_reasm_duplicate_segments++;
    } else if (overlap) {
        sock->tcp_ooo_overlap_segments++;
        g_tcp_reasm_overlap_segments++;
    }
    if (conflict_bytes > 0u) {
        sock->tcp_ooo_conflicting_overlaps += conflict_bytes;
        g_tcp_reasm_conflicting_overlaps += conflict_bytes;
    }

    uint32_t budget = tcp_rcv_available_window(sock);
    int exhausted = 0;
    for (uint32_t f = 0; f < nfrag && !exhausted; f++) {
        uint32_t off = (uint32_t)frags[f].off;
        uint32_t rem = (uint32_t)frags[f].len;
        while (rem > 0u) {
            uint16_t chunk = (rem > TCP_REASM_SEG_MAX_PAYLOAD)
                                 ? (uint16_t)TCP_REASM_SEG_MAX_PAYLOAD
                                 : (uint16_t)rem;
            if (!tcp_reasm_can_alloc(sock, chunk, budget) ||
                !tcp_reasm_alloc_entry(sock, seq + off, data + off, chunk)) {
                exhausted = 1;
                break;
            }
            budget -= (uint32_t)chunk;
            off += (uint32_t)chunk;
            rem -= (uint32_t)chunk;
        }
    }
    if (exhausted) {
        sock->tcp_ooo_pool_exhaustions++;
        g_tcp_reasm_pool_exhaustions++;
    }
    if (nfrag > 0u) {
        tcp_reasm_coalesce(sock);
    }
}

static uint16_t tcp_rx_deliver_app(socket_t *sock, uint32_t src_ip, uint16_t src_port,
                                   const uint8_t *data, uint16_t len) {
    uint16_t accepted = len;
    if (sock->tcp_rx_deliver) {
        uint32_t new_window = sock->tcp_window;
        uint32_t accepted32 = sock->tcp_rx_deliver(sock->id, src_ip, src_port, data, len, &new_window);
        accepted = (accepted32 > len) ? len : (uint16_t)accepted32;
        sock->tcp_window = new_window;
    } else if (sock->rx_callback) {
        sock->rx_callback(sock->id, src_ip, src_port, data, len);
    }
    return accepted;
}

/* Deliver contiguous queued payload starting at RCV.NXT. Only bytes
 * actually accepted by the application advance RCV.NXT. */
static void tcp_reasm_drain(socket_t *sock, uint32_t src_ip, uint16_t src_port) {
    if (!sock) {
        return;
    }
    for (uint32_t i = 0; i < g_tcp_reasm_pool_capacity; i++) {
        tcp_reasm_entry_t *e = &g_reasm_pool[i];
        if (e->in_use && e->sock_id == sock->id &&
            tcp_seq_le(e->seq + (uint32_t)e->len, sock->tcp_ack)) {
            tcp_reasm_release_entry(e, sock);
        }
    }
    for (;;) {
        tcp_reasm_entry_t *e = tcp_reasm_find_cover(sock->id, sock->tcp_ack);
        if (!e) {
            break;
        }
        uint32_t skip = sock->tcp_ack - e->seq;
        if (skip >= (uint32_t)e->len) {
            tcp_reasm_release_entry(e, sock);
            continue;
        }
        if (skip > 0u) {
            memmove(e->data, e->data + skip, (size_t)((uint32_t)e->len - skip));
            e->seq += skip;
            e->len = (uint16_t)((uint32_t)e->len - skip);
            tcp_reasm_consume_bytes(sock, skip);
        }
        uint16_t avail = e->len;
        uint16_t accepted = tcp_rx_deliver_app(sock, src_ip, src_port, e->data, avail);
        if (accepted > avail) {
            accepted = avail;
        }
        if (accepted == 0u) {
            break;
        }
        sock->tcp_ack += (uint32_t)accepted;
        sock->tcp_ooo_hits++;
        g_tcp_reasm_hits++;
        if (accepted >= avail) {
            tcp_reasm_release_entry(e, sock);
        } else {
            memmove(e->data, e->data + accepted, (size_t)(avail - accepted));
            e->seq += (uint32_t)accepted;
            e->len = (uint16_t)(avail - accepted);
            tcp_reasm_consume_bytes(sock, (uint32_t)accepted);
        }
    }
}

static void tcp_detach_child_from_parent(socket_t *child) {
    if (!child || child->tcp_parent_id < 0) {
        return;
    }
    socket_t *parent = socket_get(child->tcp_parent_id);
    if (parent) {
        for (uint8_t i = 0; i < parent->tcp_accept_count; i++) {
            if (parent->tcp_accept_queue[i] == child->id) {
                for (uint8_t j = i; j + 1 < parent->tcp_accept_count; j++) {
                    parent->tcp_accept_queue[j] = parent->tcp_accept_queue[j + 1];
                }
                parent->tcp_accept_count--;
                parent->tcp_accept_queue[parent->tcp_accept_count] = -1;
                break;
            }
        }
    }
    child->tcp_parent_id = -1;
}

static void tcp_enter_closed(socket_t *sock, uint8_t rst_received) {
    tcp_retx_clear_socket(sock->id);
    tcp_reasm_clear_socket(sock->id);
    tcp_detach_child_from_parent(sock);
    tcp_persist_clear(sock);
    tcp_rtt_reset_estimator(sock);
    tcp_cc_reset_state(sock);
    sock->tcp_tx_recovery_pending = 0u;
    sock->tcp_state = TCP_STATE_CLOSED;
    sock->tcp_fin_sent = 0;
    sock->tcp_fin_received = 0;
    sock->tcp_rst_received = rst_received;
    sock->tcp_time_wait_armed = 0;
    sock->tcp_time_wait_deadline_ms = 0;
    sock->tcp_fin_wait_2_armed = 0;
    sock->tcp_fin_wait_2_deadline_ms = 0;
    if (sock->tcp_app_closed) {
        /* Release the retained socket slot now that protocol teardown is done. */
        g_tcp_deferred_frees++;
        (void)socket_close(sock->id);
    }
}

static void tcp_enter_time_wait(socket_t *sock) {
    tcp_persist_clear(sock);
    tcp_reasm_clear_socket(sock->id);
    sock->tcp_state = TCP_STATE_TIME_WAIT;
    if (g_tcp_clock_fn) {
        sock->tcp_time_wait_deadline_ms = tcp_deadline_from(tcp_now_ms(), TCP_TIME_WAIT_MS);
        sock->tcp_time_wait_armed = 1;
    } else {
        sock->tcp_time_wait_deadline_ms = 0;
        sock->tcp_time_wait_armed = 0;
    }
}

static int tcp_tx_state_allows_persist(const socket_t *sock) {
    return sock && (sock->tcp_state == TCP_STATE_ESTABLISHED ||
                    sock->tcp_state == TCP_STATE_CLOSE_WAIT);
}

static void tcp_persist_clear(socket_t *sock) {
    if (!sock) {
        return;
    }
    sock->tcp_zero_window_active = 0u;
    sock->tcp_persist_armed = 0u;
    sock->tcp_persist_probes = 0u;
    sock->tcp_persist_deadline_ms = 0u;
}

static void tcp_persist_sync(socket_t *sock) {
    if (!sock) {
        return;
    }
    if (tcp_tx_state_allows_persist(sock) &&
        sock->tcp_zero_window_active &&
        sock->tcp_peer_window == 0u &&
        g_tcp_clock_fn != NULL &&
        sock->tcp_persist_interval_ms > 0u &&
        sock->tcp_persist_max_probes > 0u &&
        sock->tcp_persist_probes < sock->tcp_persist_max_probes) {
        if (!sock->tcp_persist_armed) {
            sock->tcp_persist_armed = 1u;
            sock->tcp_persist_deadline_ms = tcp_deadline_from(tcp_now_ms(), sock->tcp_persist_interval_ms);
        }
    } else {
        sock->tcp_persist_armed = 0u;
        sock->tcp_persist_deadline_ms = 0u;
    }
}

static void tcp_apply_peer_window(socket_t *sock, uint16_t seg_wnd) {
    uint8_t sh = sock->tcp_wscale_remote;
    if (sh > 14u) {
        sh = 14u;
    }
    uint32_t decoded = (uint32_t)seg_wnd;
    if (sh > 0u) {
        decoded = (uint32_t)seg_wnd << sh;
    }
    uint32_t old = sock->tcp_peer_window;
    if (old == decoded) {
        tcp_persist_sync(sock);
        return;
    }
    if (old > 0u && decoded == 0u) {
        g_tcp_zero_window_events++;
        sock->tcp_zero_window_active = 1u;
        sock->tcp_tx_recovery_pending = 0u;
        sock->tcp_persist_probes = 0u;
        sock->tcp_persist_armed = 0u;
        sock->tcp_persist_deadline_ms = 0u;
    } else if (old == 0u && decoded > 0u) {
        g_tcp_window_reopenings++;
        sock->tcp_tx_recovery_pending = 1u;
        sock->tcp_zero_window_active = 0u;
        sock->tcp_persist_probes = 0u;
        sock->tcp_persist_armed = 0u;
        sock->tcp_persist_deadline_ms = 0u;
    }
    sock->tcp_peer_window = decoded;
    tcp_persist_sync(sock);
}

static void tcp_set_initial_peer_window(socket_t *sock, uint16_t wnd,
                                        uint32_t seg_seq, uint32_t seg_ack) {
    if (!sock) {
        return;
    }
    uint8_t sh = sock->tcp_wscale_remote;
    if (sh > 14u) {
        sh = 14u;
    }
    uint32_t decoded = (uint32_t)wnd;
    if (sh > 0u) {
        decoded = (uint32_t)wnd << sh;
    }
    sock->tcp_peer_window = decoded;
    sock->tcp_peer_wl1 = seg_seq;
    sock->tcp_peer_wl2 = seg_ack;
    sock->tcp_peer_wl_valid = 1u;
    sock->tcp_persist_armed = 0u;
    sock->tcp_persist_deadline_ms = 0u;
    sock->tcp_persist_probes = 0u;
    if (wnd == 0u) {
        g_tcp_zero_window_events++;
        sock->tcp_zero_window_active = 1u;
    } else {
        sock->tcp_zero_window_active = 0u;
    }
    tcp_persist_sync(sock);
}

static int tcp_update_peer_window(socket_t *sock, uint16_t seg_wnd,
                                  uint32_t seg_seq, uint32_t seg_ack,
                                  int ack_progress) {
    if (!sock) {
        return 0;
    }
    /* Reject window updates carried by segments ahead of RCV.NXT. */
    if (tcp_seq_gt(seg_seq, sock->tcp_ack)) {
        g_tcp_stale_window_updates++;
        return 0;
    }
    if (!ack_progress) {
        if (seg_ack != sock->tcp_snd_una) {
            g_tcp_stale_window_updates++;
            return 0;
        }
        if (sock->tcp_peer_wl_valid) {
            if (tcp_seq_lt(seg_seq, sock->tcp_peer_wl1)) {
                g_tcp_stale_window_updates++;
                return 0;
            }
            if (seg_seq == sock->tcp_peer_wl1) {
                if (tcp_seq_lt(seg_ack, sock->tcp_peer_wl2)) {
                    g_tcp_stale_window_updates++;
                    return 0;
                }
                if (seg_ack == sock->tcp_peer_wl2) {
                    uint8_t sh = sock->tcp_wscale_remote;
                    if (sh > 14u) sh = 14u;
                    uint16_t raw_old = (uint16_t)(sock->tcp_peer_window >> sh);
                    if (seg_wnd == raw_old) {
                        return 1; /* Benign duplicate acknowledgement. */
                    }
                }
            }
        }
    }
    sock->tcp_peer_wl1 = seg_seq;
    sock->tcp_peer_wl2 = seg_ack;
    sock->tcp_peer_wl_valid = 1u;
    tcp_apply_peer_window(sock, seg_wnd);
    return 1;
}

static int tcp_send_rst_for_segment(uint32_t local_ip, uint16_t local_port,
                                    uint32_t peer_ip, uint16_t peer_port,
                                    const tcphdr_t *tcph, uint32_t seg_seq,
                                    uint32_t seg_ack, uint32_t seg_len) {
    if (tcph->rst) {
        return 0;
    }
    if (tcph->ack) {
        return tcp_send_rst(local_ip, local_port, peer_ip, peer_port,
                            seg_ack, 0, 0);
    }
    return tcp_send_rst(local_ip, local_port, peer_ip, peer_port,
                        0, seg_seq + seg_len, 1);
}

int tcp_listen_backlog(int sock_id, uint8_t backlog) {
    socket_t *sock = socket_get(sock_id);
    if (!sock || sock->local_port == 0) {
        return -1;
    }
    if (sock->tcp_state != TCP_STATE_CLOSED) {
        return -1;
    }
    if (backlog == 0 || backlog > TCP_LISTEN_BACKLOG_MAX) {
        backlog = TCP_LISTEN_BACKLOG_MAX;
    }
    sock->tcp_remote_ip = 0;
    sock->tcp_remote_port = 0;
    sock->tcp_fin_sent = 0;
    sock->tcp_fin_received = 0;
    sock->tcp_rst_received = 0;
    sock->tcp_timed_out = 0;
    sock->tcp_was_established = 0;
    sock->tcp_retx_count = 0;
    sock->tcp_time_wait_armed = 0;
    sock->tcp_time_wait_deadline_ms = 0;
    tcp_cc_reset_connection(sock);
    tcp_reasm_reset_connection(sock);
    sock->tcp_backlog = backlog;
    sock->tcp_accept_count = 0;
    for (int i = 0; i < TCP_LISTEN_BACKLOG_MAX; i++) {
        sock->tcp_accept_queue[i] = -1;
    }
    sock->tcp_state = TCP_STATE_LISTEN;
    return 0;
}

int tcp_listen(int sock_id) {
    return tcp_listen_backlog(sock_id, TCP_LISTEN_BACKLOG_MAX);
}

int tcp_accept(int listen_sock_id) {
    socket_t *listener = socket_get(listen_sock_id);
    if (!listener || listener->tcp_state != TCP_STATE_LISTEN) {
        return -1;
    }
    for (uint8_t i = 0; i < listener->tcp_accept_count; i++) {
        int child_id = listener->tcp_accept_queue[i];
        socket_t *child = socket_get(child_id);
        if (!child || child->tcp_state == TCP_STATE_CLOSED) {
            for (uint8_t j = i; j + 1 < listener->tcp_accept_count; j++) {
                listener->tcp_accept_queue[j] = listener->tcp_accept_queue[j + 1];
            }
            listener->tcp_accept_count--;
            listener->tcp_accept_queue[listener->tcp_accept_count] = -1;
            continue;
        }
        if (child->tcp_state == TCP_STATE_ESTABLISHED ||
            child->tcp_state == TCP_STATE_CLOSE_WAIT) {
            for (uint8_t j = i; j + 1 < listener->tcp_accept_count; j++) {
                listener->tcp_accept_queue[j] = listener->tcp_accept_queue[j + 1];
            }
            listener->tcp_accept_count--;
            listener->tcp_accept_queue[listener->tcp_accept_count] = -1;
            child->tcp_parent_id = -1;
            return child_id;
        }
    }
    return -1;
}

uint8_t tcp_accept_pending(int listen_sock_id) {
    socket_t *listener = socket_get(listen_sock_id);
    if (!listener || listener->tcp_state != TCP_STATE_LISTEN) {
        return 0;
    }
    return listener->tcp_accept_count;
}

int tcp_connect(int sock_id, uint32_t dst_ip, uint16_t dst_port) {
    socket_t *sock = socket_get(sock_id);
    if (!sock || sock->local_port == 0 || dst_ip == 0 || dst_port == 0) {
        return -1;
    }
    if (sock->tcp_state != TCP_STATE_CLOSED) {
        return -1;
    }

    uint32_t src_ip = tcp_resolve_src_ip(sock, dst_ip);
    if (src_ip == 0) {
        return -1;
    }

    if (!tcp_isn_ready()) {
        return -1;
    }

    uint32_t iss = tcp_next_isn(src_ip, sock->local_port, dst_ip, dst_port);
    sock->tcp_remote_ip = dst_ip;
    sock->tcp_remote_port = dst_port;
    sock->tcp_iss = iss;
    sock->tcp_irs = 0;
    sock->tcp_snd_una = iss;
    sock->tcp_seq = iss + 1u;
    sock->tcp_ack = 0;
    sock->tcp_fin_sent = 0;
    sock->tcp_fin_received = 0;
    sock->tcp_rst_received = 0;
    sock->tcp_timed_out = 0;
    sock->tcp_was_established = 0;
    sock->tcp_retx_count = 0;
    sock->tcp_time_wait_armed = 0;
    sock->tcp_time_wait_deadline_ms = 0;
    tcp_rtt_reset_connection(sock);
    tcp_cc_reset_connection(sock);
    tcp_reasm_reset_connection(sock);
    sock->tcp_sack_permitted_local = g_tcp_sack_enabled ? 1u : 0u;
    sock->tcp_sack_permitted_remote = 0u;
    sock->tcp_wscale_permitted_local = g_tcp_wscale_enabled ? 1u : 0u;
    sock->tcp_wscale_permitted_remote = 0u;
    sock->tcp_rcv_wscale = 0u;
    sock->tcp_wscale_local = 0u;
    sock->tcp_window_scale_local = 0u;
    sock->tcp_window_scale = 0u;
    if (sock->tcp_wscale_permitted_local && sock->tcp_window > 65535u) {
        uint8_t sh = 0u;
        uint32_t w = sock->tcp_window;
        while (sh < 14u && w > 65535u) { w >>= 1u; sh++; }
        sock->tcp_rcv_wscale = sh;
        sock->tcp_wscale_local = sh;
        sock->tcp_window_scale_local = sh;
        sock->tcp_window_scale = sh;
    }
    sock->tcp_state = TCP_STATE_SYN_SENT;

    int slot = tcp_retx_enqueue(sock, src_ip, sock->local_port, dst_ip, dst_port,
                                iss, iss + 1u, TCP_FLAG_SYN, NULL, 0);
    if (slot < 0) {
        sock->tcp_state = TCP_STATE_CLOSED;
        sock->tcp_remote_ip = 0;
        sock->tcp_remote_port = 0;
        sock->tcp_seq = iss;
        return -1;
    }

    int res = tcp_emit_segment(src_ip, sock->local_port, dst_ip, dst_port,
                               iss, 0, TCP_FLAG_SYN, sock->tcp_window, NULL, 0);
    if (res != 0) {
        tcp_retx_cancel_slot(slot, sock->id, iss);
        sock->tcp_state = TCP_STATE_CLOSED;
        sock->tcp_remote_ip = 0;
        sock->tcp_remote_port = 0;
        sock->tcp_seq = iss;
        return -1;
    }

    return 0;
}

int tcp_close(int sock_id) {
    socket_t *sock = socket_get(sock_id);
    if (!sock) {
        return -1;
    }

    if (sock->tcp_app_closed) {
        /* Already closing from the application side; do not re-initiate. */
        return 0;
    }

    switch (sock->tcp_state) {
        case TCP_STATE_CLOSED:
            return 0;
        case TCP_STATE_LISTEN:
        case TCP_STATE_SYN_SENT:
        case TCP_STATE_SYN_RECEIVED:
            tcp_enter_closed(sock, 0);
            return 0;
        case TCP_STATE_ESTABLISHED:
        case TCP_STATE_CLOSE_WAIT: {
            tcp_state_t prev_state = sock->tcp_state;
            uint32_t fin_seq = sock->tcp_seq;
            uint32_t src_ip = tcp_resolve_src_ip(sock, sock->tcp_remote_ip);
            if (src_ip == 0) {
                return -1;
            }
            uint8_t flags = TCP_FLAG_FIN | TCP_FLAG_ACK;
            int slot = tcp_retx_enqueue(sock, src_ip, sock->local_port,
                                        sock->tcp_remote_ip, sock->tcp_remote_port,
                                        fin_seq, fin_seq + 1u, flags, NULL, 0);
            if (slot < 0) {
                g_tcp_close_backpressure++;
                return -1;
            }
            sock->tcp_seq = fin_seq + 1u;
            sock->tcp_fin_sent = 1;
            sock->tcp_state = (prev_state == TCP_STATE_CLOSE_WAIT)
                                  ? TCP_STATE_LAST_ACK
                                  : TCP_STATE_FIN_WAIT_1;
            int res = tcp_emit_segment(src_ip, sock->local_port,
                                       sock->tcp_remote_ip, sock->tcp_remote_port,
                                       fin_seq, sock->tcp_ack, flags,
                                       sock->tcp_window, NULL, 0);
            if (res != 0) {
                tcp_retx_cancel_slot(slot, sock->id, fin_seq);
                sock->tcp_seq = fin_seq;
                sock->tcp_fin_sent = 0;
                sock->tcp_state = prev_state;
                return -1;
            }
            tcp_persist_clear(sock);
            tcp_reasm_clear_socket(sock->id);
            return 0;
        }
        case TCP_STATE_FIN_WAIT_1:
        case TCP_STATE_FIN_WAIT_2:
        case TCP_STATE_CLOSING:
        case TCP_STATE_LAST_ACK:
        case TCP_STATE_TIME_WAIT:
        default:
            return -1;
    }
}

int tcp_abort(int sock_id) {
    socket_t *sock = socket_get(sock_id);
    if (!sock) {
        return -1;
    }

    switch (sock->tcp_state) {
        case TCP_STATE_SYN_RECEIVED:
        case TCP_STATE_ESTABLISHED:
        case TCP_STATE_FIN_WAIT_1:
        case TCP_STATE_FIN_WAIT_2:
        case TCP_STATE_CLOSE_WAIT:
        case TCP_STATE_CLOSING:
        case TCP_STATE_LAST_ACK:
            if (sock->tcp_remote_ip != 0 && sock->tcp_remote_port != 0) {
                uint32_t src_ip = tcp_resolve_src_ip(sock, sock->tcp_remote_ip);
                if (src_ip != 0) {
                    (void)tcp_send_rst(src_ip, sock->local_port,
                                       sock->tcp_remote_ip, sock->tcp_remote_port,
                                       sock->tcp_seq, 0, 0);
                }
            }
            break;
        default:
            break;
    }

    tcp_enter_closed(sock, 0);
    return 0;
}

static int tcp_rx_listen(socket_t *listener, const tcphdr_t *tcph,
                         uint32_t src_ip, uint16_t src_port,
                         uint32_t dst_ip, uint32_t seg_seq,
                         uint32_t seg_ack, uint16_t seg_wnd) {
    if (tcph->rst) {
        return 0;
    }
    if (tcph->ack) {
        (void)tcp_send_rst(dst_ip, listener->local_port, src_ip, src_port,
                           seg_ack, 0, 0);
        return 0;
    }
    if (!tcph->syn) {
        return 0;
    }

    if (!tcp_isn_ready()) {
        /* Fail closed: refuse new connections without allocating state or leaking an ISN. */
        (void)tcp_send_rst(dst_ip, listener->local_port, src_ip, src_port,
                           0, seg_seq + 1u, 1);
        return -1;
    }

    uint8_t limit = (listener->tcp_backlog > 0 && listener->tcp_backlog <= TCP_LISTEN_BACKLOG_MAX)
                        ? listener->tcp_backlog
                        : TCP_LISTEN_BACKLOG_MAX;
    if (listener->tcp_accept_count >= limit) {
        /* Backlog full: refuse cleanly with RST without touching existing connections. */
        (void)tcp_send_rst(dst_ip, listener->local_port, src_ip, src_port,
                           0, seg_seq + 1u, 1);
        return -1;
    }

    int child_id = socket_create_child(listener->id, dst_ip, listener->local_port,
                                       src_ip, src_port);
    if (child_id < 0) {
        (void)tcp_send_rst(dst_ip, listener->local_port, src_ip, src_port,
                           0, seg_seq + 1u, 1);
        return -1;
    }

    socket_t *child = socket_get(child_id);
    if (!child) {
        (void)socket_close(child_id);
        return -1;
    }

    uint32_t iss = tcp_next_isn(dst_ip, child->local_port, src_ip, src_port);
    child->tcp_irs = seg_seq;
    child->tcp_ack = seg_seq + 1u;
    child->tcp_iss = iss;
    child->tcp_snd_una = iss;
    child->tcp_seq = iss + 1u;
    child->tcp_fin_sent = 0;
    child->tcp_fin_received = 0;
    child->tcp_rst_received = 0;
    child->tcp_timed_out = 0;
    child->tcp_was_established = 0;
    child->tcp_retx_count = 0;
    tcp_cc_reset_connection(child);
    tcp_reasm_reset_connection(child);
    child->tcp_state = TCP_STATE_SYN_RECEIVED;
    child->tcp_sack_permitted_local = g_tcp_sack_enabled ? 1u : 0u;
    child->tcp_sack_permitted_remote = 0u;
    child->tcp_wscale_permitted_local = g_tcp_wscale_enabled ? 1u : 0u;
    child->tcp_wscale_permitted_remote = 0u;
    child->tcp_rcv_wscale = 0u;
    child->tcp_wscale_local = 0u;
    child->tcp_window_scale_local = 0u;
    child->tcp_window_scale = 0u;
    if (child->tcp_wscale_permitted_local && child->tcp_window > 65535u) {
        uint8_t sh = 0u;
        uint32_t w = child->tcp_window;
        while (sh < 14u && w > 65535u) { w >>= 1u; sh++; }
        child->tcp_rcv_wscale = sh;
        child->tcp_wscale_local = sh;
        child->tcp_window_scale_local = sh;
        child->tcp_window_scale = sh;
    }

    {
        uint16_t header_len = (uint16_t)(tcph->doff * 4u);
        int peer_sack = 0;
        int peer_wscale = -1;
        tcp_sack_block_t dummy[TCP_SACK_MAX_BLOCKS];
        uint8_t ndummy = 0u;
        if (tcp_parse_options(tcph, header_len, 1, child, dummy, &ndummy,
                              TCP_SACK_MAX_BLOCKS, &peer_sack, &peer_wscale) != 0) {
            (void)socket_close(child_id);
            return -1;
        }
        child->tcp_sack_permitted_remote = peer_sack ? 1u : 0u;
        if (peer_wscale >= 0) {
            uint8_t sh = (uint8_t)peer_wscale;
            if (sh > 14u) sh = 14u;
            child->tcp_wscale_remote = sh;
            child->tcp_window_scale_remote = sh;
            child->tcp_snd_wscale = sh;
            child->tcp_peer_window_scale = sh;
            child->tcp_wscale_permitted_remote = 1u;
        }
    }
    tcp_set_initial_peer_window(child, seg_wnd, seg_seq, 0u);

    listener->tcp_accept_queue[listener->tcp_accept_count++] = child_id;

    uint8_t flags = TCP_FLAG_SYN | TCP_FLAG_ACK;
    int slot = tcp_retx_enqueue(child, dst_ip, child->local_port, src_ip, src_port,
                                iss, iss + 1u, flags, NULL, 0);
    if (slot < 0) {
        (void)socket_close(child_id);
        return -1;
    }

    int res = tcp_emit_segment(dst_ip, child->local_port, src_ip, src_port,
                               iss, child->tcp_ack, flags,
                               child->tcp_window, NULL, 0);
    if (res != 0) {
        tcp_retx_cancel_slot(slot, child->id, iss);
        (void)socket_close(child_id);
        return res;
    }

    return 0;
}

static int tcp_rx_syn_sent(socket_t *sock, const tcphdr_t *tcph,
                           uint32_t src_ip, uint16_t src_port,
                           uint32_t dst_ip, uint32_t seg_seq,
                           uint32_t seg_ack, uint16_t seg_wnd) {
    if (sock->tcp_remote_ip != 0 &&
        (src_ip != sock->tcp_remote_ip || src_port != sock->tcp_remote_port)) {
        return 0;
    }

    int ack_ok = 0;
    if (tcph->ack) {
        if (tcp_seq_le(seg_ack, sock->tcp_iss) || tcp_seq_gt(seg_ack, sock->tcp_seq)) {
            if (!tcph->rst) {
                (void)tcp_send_rst(dst_ip, sock->local_port, src_ip, src_port,
                                   seg_ack, 0, 0);
            }
            return 0;
        }
        ack_ok = 1;
    }

    if (tcph->rst) {
        /* RFC 793: only accept RST in SYN_SENT when accompanied by an acceptable ACK. */
        if (ack_ok) {
            tcp_enter_closed(sock, 1);
        }
        return 0;
    }

    if (!tcph->syn) {
        return 0;
    }

    {
        uint16_t header_len = (uint16_t)(tcph->doff * 4u);
        int peer_sack = 0;
        int peer_wscale = -1;
        tcp_sack_block_t dummy[TCP_SACK_MAX_BLOCKS];
        uint8_t ndummy = 0u;
        if (tcp_parse_options(tcph, header_len, 1, sock, dummy, &ndummy,
                              TCP_SACK_MAX_BLOCKS, &peer_sack, &peer_wscale) != 0) {
            return -1;
        }
        if (peer_sack) {
            sock->tcp_sack_permitted_remote = 1u;
        }
        if (peer_wscale >= 0) {
            uint8_t sh = (uint8_t)peer_wscale;
            if (sh > 14u) sh = 14u;
            sock->tcp_wscale_remote = sh;
            sock->tcp_window_scale_remote = sh;
            sock->tcp_snd_wscale = sh;
            sock->tcp_peer_window_scale = sh;
            sock->tcp_wscale_permitted_remote = 1u;
        }
    }

    sock->tcp_irs = seg_seq;
    sock->tcp_ack = seg_seq + 1u;

    if (ack_ok) {
        sock->tcp_snd_una = seg_ack;
        tcp_retx_ack(sock, sock->tcp_snd_una);
        sock->tcp_state = TCP_STATE_ESTABLISHED;
        sock->tcp_was_established = 1;
        tcp_set_initial_peer_window(sock, seg_wnd, seg_seq, seg_ack);
        return tcp_emit_segment(dst_ip, sock->local_port, src_ip, src_port,
                                sock->tcp_seq, sock->tcp_ack, TCP_FLAG_ACK,
                                sock->tcp_window, NULL, 0);
    }

    /* Simultaneous open: SYN received without ACK -> SYN_RECEIVED, reply SYN|ACK. */
    sock->tcp_state = TCP_STATE_SYN_RECEIVED;
    tcp_set_initial_peer_window(sock, seg_wnd, seg_seq, seg_ack);
    return tcp_emit_segment(dst_ip, sock->local_port, src_ip, src_port,
                            sock->tcp_iss, sock->tcp_ack, TCP_FLAG_SYN | TCP_FLAG_ACK,
                            sock->tcp_window, NULL, 0);
}

/* Apply an in-order FIN at RCV.NXT and emit the final ACK. Duplicate FINs in
 * closing states only re-acknowledge without advancing state again. */
static int tcp_rx_apply_fin(socket_t *sock, uint32_t dst_ip, uint16_t dst_port,
                            uint32_t src_ip, uint16_t src_port) {
    if (sock->tcp_state == TCP_STATE_ESTABLISHED ||
        sock->tcp_state == TCP_STATE_FIN_WAIT_1 ||
        sock->tcp_state == TCP_STATE_FIN_WAIT_2) {
        sock->tcp_ack += 1u;
        sock->tcp_fin_received = 1;
        if (sock->tcp_state == TCP_STATE_ESTABLISHED) {
            sock->tcp_state = TCP_STATE_CLOSE_WAIT;
        } else if (sock->tcp_state == TCP_STATE_FIN_WAIT_1) {
            if (sock->tcp_fin_sent && sock->tcp_snd_una == sock->tcp_seq) {
                tcp_enter_time_wait(sock);
            } else {
                sock->tcp_state = TCP_STATE_CLOSING;
            }
        } else if (sock->tcp_state == TCP_STATE_FIN_WAIT_2) {
            tcp_enter_time_wait(sock);
        }
        tcp_persist_sync(sock);
        (void)tcp_emit_segment(dst_ip, dst_port, src_ip, src_port,
                               sock->tcp_seq, sock->tcp_ack, TCP_FLAG_ACK,
                               sock->tcp_window, NULL, 0);
        return 1;
    }
    if (sock->tcp_state == TCP_STATE_CLOSE_WAIT ||
        sock->tcp_state == TCP_STATE_CLOSING ||
        sock->tcp_state == TCP_STATE_LAST_ACK) {
        (void)tcp_emit_segment(dst_ip, dst_port, src_ip, src_port,
                               sock->tcp_seq, sock->tcp_ack, TCP_FLAG_ACK,
                               sock->tcp_window, NULL, 0);
        return 1;
    }
    return 0;
}

/* Parse and validate TCP options. Returns 0 on success, -1 on malformed. */
static int tcp_parse_options(const tcphdr_t *tcph, uint16_t header_len,
                             int syn_context, socket_t *sock,
                             tcp_sack_block_t *blocks, uint8_t *nblocks,
                             uint8_t max_blocks, int *peer_sack_permitted,
                             int *peer_wscale) {
    if (!tcph || tcph->doff < 5 || header_len < sizeof(tcphdr_t)) {
        return -1;
    }
    if (nblocks) {
        *nblocks = 0u;
    }
    if (peer_sack_permitted) {
        *peer_sack_permitted = 0;
    }
    if (peer_wscale) {
        *peer_wscale = -1;
    }

    uint16_t i = (uint16_t)sizeof(tcphdr_t);
    const uint8_t *opt = (const uint8_t *)tcph + sizeof(tcphdr_t);
    while (i < header_len) {
        uint8_t kind = opt[i - sizeof(tcphdr_t)];
        if (kind == 0u) { /* EOL */
            i++;
            break;
        }
        if (kind == 1u) { /* NOP */
            i++;
            continue;
        }
        if (i + 1u >= header_len) {
            return -1;
        }
        uint8_t len = opt[i + 1u - sizeof(tcphdr_t)];
        if (len < 2u || (uint16_t)i + (uint16_t)len > header_len) {
            return -1;
        }
        if (kind == 3u) { /* Window Scale */
            if (len != 3u) {
                return -1;
            }
            if (!syn_context) {
                return -1;
            }
            uint8_t shift = opt[i + 2u - sizeof(tcphdr_t)];
            if (shift > 14u) {
                shift = 14u;
            }
            if (sock) {
                sock->tcp_wscale_permitted_remote = 1u;
                sock->tcp_wscale_remote = shift;
                sock->tcp_window_scale_remote = shift;
                sock->tcp_snd_wscale = shift;
                sock->tcp_peer_window_scale = shift;
            }
            if (peer_wscale) {
                *peer_wscale = (int)shift;
            }
        } else if (kind == 4u) { /* SACK permitted */
            if (len != 2u) {
                return -1;
            }
            if (!syn_context) {
                return -1;
            }
            if (sock) {
                sock->tcp_sack_permitted_remote = 1u;
            }
            if (peer_sack_permitted) {
                *peer_sack_permitted = 1;
            }
        } else if (kind == 5u) { /* SACK */
            if (len < 10u || ((len - 2u) % 8u) != 0u) {
                return -1;
            }
            if (syn_context) {
                return -1;
            }
            if (sock && sock->tcp_sack_permitted_local) {
                uint8_t n = (uint8_t)((len - 2u) / 8u);
                for (uint8_t b = 0u; b < n; b++) {
                    if (nblocks && *nblocks >= max_blocks) {
                        break;
                    }
                    size_t base = (size_t)i + 2u + (size_t)b * 8u;
                    uint32_t left = ((uint32_t)opt[base - sizeof(tcphdr_t)] << 24) |
                                    ((uint32_t)opt[base + 1u - sizeof(tcphdr_t)] << 16) |
                                    ((uint32_t)opt[base + 2u - sizeof(tcphdr_t)] << 8) |
                                    ((uint32_t)opt[base + 3u - sizeof(tcphdr_t)]);
                    uint32_t right = ((uint32_t)opt[base + 4u - sizeof(tcphdr_t)] << 24) |
                                     ((uint32_t)opt[base + 5u - sizeof(tcphdr_t)] << 16) |
                                     ((uint32_t)opt[base + 6u - sizeof(tcphdr_t)] << 8) |
                                     ((uint32_t)opt[base + 7u - sizeof(tcphdr_t)]);
                    if (nblocks && blocks) {
                        blocks[*nblocks].left = left;
                        blocks[*nblocks].right = right;
                        (*nblocks)++;
                    }
                }
            }
        } else {
            /* Unknown option: skip by declared length. */
        }
        i = (uint16_t)(i + len);
    }

    /* Trailing bytes must be zero padding. */
    while (i < header_len) {
        if (opt[i - sizeof(tcphdr_t)] != 0u) {
            return -1;
        }
        i++;
    }
    return 0;
}

/* Build SACK option from retained receive ranges. Returns option length. */
static uint8_t tcp_build_sack_option(socket_t *sock, uint8_t *buf) {
    if (!sock || !buf || !sock->tcp_sack_permitted_remote || !g_tcp_sack_enabled) {
        return 0u;
    }

    typedef struct { uint32_t seq; uint32_t len; } rr_t;
    rr_t ranges[TCP_REASM_POOL_SLOTS];
    uint8_t nr = 0u;
    uint32_t wnd_end = sock->tcp_ack + (uint32_t)sock->tcp_window;

    for (uint32_t i = 0u; i < g_tcp_reasm_pool_capacity; i++) {
        tcp_reasm_entry_t *e = &g_reasm_pool[i];
        if (!e->in_use || e->sock_id != sock->id || e->len == 0u) {
            continue;
        }
        uint32_t start = e->seq;
        uint32_t end = e->seq + (uint32_t)e->len;
        if (tcp_seq_le(end, sock->tcp_ack)) {
            continue;
        }
        if (tcp_seq_lt(start, sock->tcp_ack)) {
            start = sock->tcp_ack;
        }
        if (tcp_seq_gt(end, wnd_end)) {
            end = wnd_end;
        }
        if (!tcp_seq_gt(end, start)) {
            continue;
        }
        ranges[nr].seq = start;
        ranges[nr].len = end - start;
        nr++;
        if (nr >= g_tcp_reasm_pool_capacity) {
            break;
        }
    }

    /* Coalesce contiguous/overlapping ranges. */
    for (uint8_t a = 0u; a < nr; a++) {
        for (uint8_t b = (uint8_t)(a + 1u); b < nr; b++) {
            if (tcp_seq_le(ranges[b].seq, ranges[a].seq)) {
                rr_t t = ranges[a];
                ranges[a] = ranges[b];
                ranges[b] = t;
            }
        }
    }
    uint8_t merged = 0u;
    rr_t out[TCP_REASM_POOL_SLOTS];
    for (uint8_t i = 0u; i < nr; i++) {
        if (merged == 0u || tcp_seq_gt(ranges[i].seq, out[merged - 1u].seq + out[merged - 1u].len)) {
            out[merged++] = ranges[i];
        } else {
            uint32_t old_end = out[merged - 1u].seq + out[merged - 1u].len;
            uint32_t new_end = ranges[i].seq + ranges[i].len;
            if (tcp_seq_gt(new_end, old_end)) {
                out[merged - 1u].len = new_end - out[merged - 1u].seq;
            }
        }
    }
    nr = merged;

    if (nr == 0u) {
        return 0u;
    }

    /* Determine most recently received block and place it first. */
    uint8_t selected[TCP_SACK_MAX_BLOCKS];
    uint8_t nsel = 0u;
    if (sock->tcp_sack_last_valid) {
        for (uint8_t i = 0u; i < nr; i++) {
            if (tcp_seq_le(out[i].seq, sock->tcp_sack_last_seq) &&
                tcp_seq_le(sock->tcp_sack_last_seq + (uint32_t)sock->tcp_sack_last_len - 1u,
                           out[i].seq + out[i].len - 1u)) {
                selected[nsel++] = i;
                break;
            }
        }
    }
    for (uint8_t i = 0u; i < nr && nsel < TCP_SACK_MAX_BLOCKS; i++) {
        int already = 0;
        for (uint8_t j = 0u; j < nsel; j++) {
            if (selected[j] == i) {
                already = 1;
                break;
            }
        }
        if (!already) {
            selected[nsel++] = i;
        }
    }

    if (nsel == 0u) {
        return 0u;
    }

    buf[0] = 5u;
    buf[1] = (uint8_t)(2u + nsel * 8u);
    uint8_t pos = 2u;
    for (uint8_t i = 0u; i < nsel; i++) {
        uint32_t left = out[selected[i]].seq;
        uint32_t right = out[selected[i]].seq + out[selected[i]].len;
        buf[pos++] = (uint8_t)((left >> 24) & 0xFFu);
        buf[pos++] = (uint8_t)((left >> 16) & 0xFFu);
        buf[pos++] = (uint8_t)((left >> 8) & 0xFFu);
        buf[pos++] = (uint8_t)(left & 0xFFu);
        buf[pos++] = (uint8_t)((right >> 24) & 0xFFu);
        buf[pos++] = (uint8_t)((right >> 16) & 0xFFu);
        buf[pos++] = (uint8_t)((right >> 8) & 0xFFu);
        buf[pos++] = (uint8_t)(right & 0xFFu);
    }
    return pos;
}

/* Validate and apply incoming SACK blocks against outstanding send data. */
static void tcp_sack_process(socket_t *sock, uint32_t snd_una, uint32_t snd_nxt,
                            const tcp_sack_block_t *blocks, uint8_t nblocks) {
    if (!sock || !sock->tcp_sack_permitted_local) {
        return;
    }
    int new_info = 0;
    for (uint8_t b = 0u; b < nblocks; b++) {
        uint32_t left = blocks[b].left;
        uint32_t right = blocks[b].right;
        if (!tcp_seq_ge(left, snd_una) || !tcp_seq_le(right, snd_nxt) ||
            !tcp_seq_lt(left, right)) {
            sock->tcp_sack_invalid_blocks++;
            g_tcp_sack_invalid_blocks++;
            continue;
        }
        sock->tcp_sack_blocks_received++;
        g_tcp_sack_blocks_received++;
        for (uint32_t i = 0u; i < g_tcp_retx_pool_capacity; i++) {
            tcp_retx_entry_t *e = &g_retx_pool[i];
            if (!e->in_use || e->sock_id != sock->id) {
                continue;
            }
            if (tcp_seq_ge(e->seq, left) && tcp_seq_le(e->seq_end, right) &&
                !e->sack) {
                e->sack = 1u;
                new_info = 1;
            }
        }
    }
    (void)new_info;
}

int tcp_rx(netbuf_t *nb, uint32_t src_ip, uint32_t dst_ip) {
    if (!nb || netbuf_len(nb) < sizeof(tcphdr_t)) {
        return -1; // Runt packet
    }

    tcphdr_t *tcph = (tcphdr_t *)netbuf_data(nb);
    if (tcph->doff < 5) {
        return -1; // Invalid data offset (header smaller than 20 bytes)
    }

    uint16_t header_len = (uint16_t)(tcph->doff * 4u);
    if (netbuf_len(nb) < header_len) {
        return -1; // Truncated header
    }

    // Verify Checksum
    if (nb->flags & NETBUF_F_RX_L4_CSUM_BAD) {
        return -1;
    }
    if (!(nb->flags & NETBUF_F_RX_L4_CSUM_OK)) {
        uint16_t orig_check = tcph->check;
        tcph->check = 0;

        uint16_t calc_check = net_csum_tcp_ipv4(tcph, netbuf_len(nb), src_ip, dst_ip);

        if (orig_check != calc_check) {
            tcph->check = orig_check;
            return -1; // Checksum failed
        }
        tcph->check = orig_check;
    }

    // Reject illegal simultaneous control flag combinations
    if ((tcph->syn && tcph->rst) || (tcph->syn && tcph->fin) || (tcph->fin && tcph->rst)) {
        return -1;
    }

    uint16_t src_port = bnet_ntohs(tcph->source);
    uint16_t dst_port = bnet_ntohs(tcph->dest);
    uint32_t seg_seq = bnet_ntohl(tcph->seq);
    uint32_t seg_ack = bnet_ntohl(tcph->ack_seq);
    uint16_t seg_wnd = bnet_ntohs(tcph->window);
    uint16_t payload_len = (uint16_t)(netbuf_len(nb) - header_len);
    tcp_sack_block_t sack_blocks[TCP_SACK_MAX_BLOCKS];
    uint8_t nsack_blocks = 0u;
    memset(sack_blocks, 0, sizeof(sack_blocks));
    uint32_t seg_len = (uint32_t)payload_len + (tcph->syn ? 1u : 0u) + (tcph->fin ? 1u : 0u);

    // Look up socket (exact 4-tuple match before falling back to LISTEN)
    socket_t *sock = socket_lookup_tcp(dst_ip, dst_port, src_ip, src_port);
    if (!sock) {
        (void)tcp_send_rst_for_segment(dst_ip, dst_port, src_ip, src_port,
                                       tcph, seg_seq, seg_ack, seg_len);
        return -1;
    }

    if (tcp_parse_options(tcph, header_len, (tcph->syn == 1), sock, sack_blocks,
                          &nsack_blocks, TCP_SACK_MAX_BLOCKS, NULL, NULL) != 0) {
        return -1;
    }
    if (tcph->syn && sock->tcp_state != TCP_STATE_LISTEN &&
        sock->tcp_state != TCP_STATE_SYN_SENT) {
        /* SACK permitted already handled; nothing else. */
    }

    if (sock->tcp_state == TCP_STATE_CLOSED) {
        (void)tcp_send_rst_for_segment(dst_ip, dst_port, src_ip, src_port,
                                       tcph, seg_seq, seg_ack, seg_len);
        return -1;
    }

    if (sock->tcp_state == TCP_STATE_LISTEN) {
        return tcp_rx_listen(sock, tcph, src_ip, src_port, dst_ip, seg_seq, seg_ack, seg_wnd);
    }

    if (sock->tcp_state == TCP_STATE_SYN_SENT) {
        return tcp_rx_syn_sent(sock, tcph, src_ip, src_port, dst_ip, seg_seq, seg_ack, seg_wnd);
    }

    /* Synchronized states: check peer tuple if bound to a peer. */
    if (sock->tcp_remote_ip != 0 &&
        (src_ip != sock->tcp_remote_ip || src_port != sock->tcp_remote_port)) {
        (void)tcp_send_rst_for_segment(dst_ip, dst_port, src_ip, src_port,
                                       tcph, seg_seq, seg_ack, seg_len);
        return 0;
    }

    /* Simultaneous open completion: peer's SYN|ACK arrives while we are in SYN_RECEIVED. */
    if (sock->tcp_state == TCP_STATE_SYN_RECEIVED && tcph->syn && tcph->ack &&
        seg_seq == sock->tcp_irs && payload_len == 0 && !tcph->fin) {
        if (tcp_seq_gt(seg_ack, sock->tcp_snd_una) && tcp_seq_le(seg_ack, sock->tcp_seq)) {
            sock->tcp_snd_una = seg_ack;
            tcp_retx_ack(sock, sock->tcp_snd_una);
            tcp_sack_process(sock, sock->tcp_snd_una, sock->tcp_seq, sack_blocks, nsack_blocks);
            sock->tcp_state = TCP_STATE_ESTABLISHED;
            sock->tcp_was_established = 1;
            tcp_update_peer_window(sock, seg_wnd, seg_seq, seg_ack, 1);
            return tcp_emit_segment(dst_ip, dst_port, src_ip, src_port,
                                    sock->tcp_seq, sock->tcp_ack, TCP_FLAG_ACK,
                                    sock->tcp_window, NULL, 0);
        }
        (void)tcp_send_rst(dst_ip, dst_port, src_ip, src_port, seg_ack, 0, 0);
        return 0;
    }

    /* Step 1: Sequence number acceptability check. */
    if (!tcp_seq_acceptable(sock, seg_seq, seg_len)) {
        if (!tcph->rst) {
            if (sock->tcp_state == TCP_STATE_TIME_WAIT && tcph->fin) {
                tcp_enter_time_wait(sock);
            }
            (void)tcp_emit_segment(dst_ip, dst_port, src_ip, src_port,
                                   sock->tcp_seq, sock->tcp_ack, TCP_FLAG_ACK,
                                   sock->tcp_window, NULL, 0);
        }
        return 0;
    }

    /* Step 2: RST bit. */
    if (tcph->rst) {
        tcp_enter_closed(sock, 1);
        return 0;
    }

    /* Step 3: Unexpected SYN in synchronized state. */
    if (tcph->syn) {
        (void)tcp_send_rst_for_segment(dst_ip, dst_port, src_ip, src_port,
                                       tcph, seg_seq, seg_ack, seg_len);
        tcp_enter_closed(sock, 1);
        return 0;
    }

    /* Step 4: ACK bit is mandatory in synchronized states. */
    if (!tcph->ack) {
        return 0;
    }

    /* Step 5: ACK processing. */
    if (sock->tcp_state == TCP_STATE_SYN_RECEIVED) {
        if (tcp_seq_gt(seg_ack, sock->tcp_snd_una) && tcp_seq_le(seg_ack, sock->tcp_seq)) {
            sock->tcp_snd_una = seg_ack;
            tcp_retx_ack(sock, sock->tcp_snd_una);
            tcp_sack_process(sock, sock->tcp_snd_una, sock->tcp_seq, sack_blocks, nsack_blocks);
            sock->tcp_state = TCP_STATE_ESTABLISHED;
            sock->tcp_was_established = 1;
            tcp_update_peer_window(sock, seg_wnd, seg_seq, seg_ack, 1);
        } else {
            (void)tcp_send_rst(dst_ip, dst_port, src_ip, src_port, seg_ack, 0, 0);
            return 0;
        }
    } else if (sock->tcp_state == TCP_STATE_TIME_WAIT) {
        if (tcph->fin) {
            tcp_enter_time_wait(sock);
            (void)tcp_emit_segment(dst_ip, dst_port, src_ip, src_port,
                                   sock->tcp_seq, sock->tcp_ack, TCP_FLAG_ACK,
                                   sock->tcp_window, NULL, 0);
        }
        return 0;
    } else {
        if (tcp_seq_gt(seg_ack, sock->tcp_seq)) {
            /* ACK for data we have not sent yet: reject window update,
             * send dup ACK and drop. */
            g_tcp_stale_window_updates++;
            (void)tcp_emit_segment(dst_ip, dst_port, src_ip, src_port,
                                   sock->tcp_seq, sock->tcp_ack, TCP_FLAG_ACK,
                                   sock->tcp_window, NULL, 0);
            return 0;
        }
        if (tcp_seq_gt(seg_ack, sock->tcp_snd_una)) {
            uint32_t old_una = sock->tcp_snd_una;
            uint32_t acked = seg_ack - old_una;
            sock->tcp_snd_una = seg_ack;
            tcp_retx_ack(sock, sock->tcp_snd_una);
            tcp_sack_process(sock, sock->tcp_snd_una, sock->tcp_seq, sack_blocks, nsack_blocks);
            tcp_cc_on_ack_progress(sock, acked);
            (void)tcp_update_peer_window(sock, seg_wnd, seg_seq, seg_ack, 1);
        } else if (seg_ack == sock->tcp_snd_una) {
            int dup_qualified = (payload_len == 0u && !tcph->syn && !tcph->fin &&
                                 !tcph->rst &&
                                 seg_wnd == (uint16_t)(sock->tcp_peer_window >> ((sock->tcp_wscale_remote > 14u) ? 14u : sock->tcp_wscale_remote)) &&
                                 tcp_seq_gt(sock->tcp_seq, sock->tcp_snd_una));
            int wnd_ok = tcp_update_peer_window(sock, seg_wnd, seg_seq, seg_ack, 0);
            tcp_sack_process(sock, sock->tcp_snd_una, sock->tcp_seq, sack_blocks, nsack_blocks);
            if (dup_qualified && wnd_ok) {
                tcp_cc_on_dup_ack(sock);
            }
        } else {
            g_tcp_stale_window_updates++;
        }

        if (sock->tcp_fin_sent && sock->tcp_snd_una == sock->tcp_seq) {
            if (sock->tcp_state == TCP_STATE_FIN_WAIT_1) {
                sock->tcp_state = TCP_STATE_FIN_WAIT_2;
                if (g_tcp_clock_fn) {
                    sock->tcp_fin_wait_2_deadline_ms = tcp_deadline_from(tcp_now_ms(), TCP_FIN_WAIT_2_MS);
                    sock->tcp_fin_wait_2_armed = 1;
                } else {
                    sock->tcp_fin_wait_2_deadline_ms = 0;
                    sock->tcp_fin_wait_2_armed = 0;
                }
            } else if (sock->tcp_state == TCP_STATE_CLOSING) {
                tcp_enter_time_wait(sock);
            } else if (sock->tcp_state == TCP_STATE_LAST_ACK) {
                tcp_enter_closed(sock, 0);
                return 0;
            }
        }
    }

    /* Step 6: Segment payload processing (bounded out-of-order reassembly). */
    netbuf_pull(nb, header_len);
    const uint8_t *payload = netbuf_data(nb);
    int need_ack = 0;
    uint32_t seg_end = seg_seq + (uint32_t)payload_len;
    int payload_state_ok = (sock->tcp_state == TCP_STATE_ESTABLISHED ||
                            sock->tcp_state == TCP_STATE_FIN_WAIT_1 ||
                            sock->tcp_state == TCP_STATE_FIN_WAIT_2);

    if (payload_len > 0u && payload_state_ok) {
        if (tcp_seq_le(seg_seq, sock->tcp_ack) && tcp_seq_gt(seg_end, sock->tcp_ack)) {
            /* In-order prefix: deliver incoming bytes and drain queued entries
             * in sequence order. Retained queued bytes always take precedence
             * (first-wins), so a conflicting retransmission cannot overwrite. */
            for (;;) {
                if (!tcp_seq_gt(seg_end, sock->tcp_ack) &&
                    tcp_reasm_find_cover(sock->id, sock->tcp_ack) == NULL) {
                    break;
                }
                uint32_t hits_before = sock->tcp_ooo_hits;
                tcp_reasm_drain(sock, src_ip, src_port);
                if (sock->tcp_ooo_hits != hits_before &&
                    !tcp_seq_gt(seg_end, sock->tcp_ack)) {
                    continue;
                }
                if (!tcp_seq_gt(seg_end, sock->tcp_ack)) {
                    break;
                }
                if (tcp_reasm_find_cover(sock->id, sock->tcp_ack) != NULL) {
                    /* Queue entry still at RCV.NXT (application backpressure). */
                    break;
                }
                uint32_t next_q_seq = 0u;
                int have_next_q = 0;
                for (uint32_t i = 0; i < g_tcp_reasm_pool_capacity; i++) {
                    tcp_reasm_entry_t *qe = &g_reasm_pool[i];
                    if (!qe->in_use || qe->sock_id != sock->id) {
                        continue;
                    }
                    if (tcp_seq_gt(qe->seq, sock->tcp_ack)) {
                        if (!have_next_q || tcp_seq_lt(qe->seq, next_q_seq)) {
                            next_q_seq = qe->seq;
                            have_next_q = 1;
                        }
                    }
                }
                uint32_t limit = seg_end;
                if (have_next_q && tcp_seq_lt(next_q_seq, limit)) {
                    limit = next_q_seq;
                }
                uint32_t wnd = (uint32_t)sock->tcp_window;
                if (wnd == 0u) {
                    break;
                }
                uint32_t wnd_end = sock->tcp_ack + wnd;
                if (!tcp_seq_gt(wnd_end, sock->tcp_ack)) {
                    break;
                }
                if (tcp_seq_gt(limit, wnd_end)) {
                    limit = wnd_end;
                }
                if (!tcp_seq_gt(limit, sock->tcp_ack)) {
                    break;
                }
                uint32_t off = sock->tcp_ack - seg_seq;
                if (off >= (uint32_t)payload_len) {
                    break;
                }
                uint32_t len = limit - sock->tcp_ack;
                if (len > (uint32_t)payload_len - off) {
                    len = (uint32_t)payload_len - off;
                }
                if (len > 0xFFFFu) {
                    len = 0xFFFFu;
                }
                const uint8_t *ptr = payload + off;
                uint16_t accepted = tcp_rx_deliver_app(sock, src_ip, src_port,
                                                       ptr, (uint16_t)len);
                if (accepted == 0u) {
                    break;
                }
                sock->tcp_ack += (uint32_t)accepted;
                if ((uint32_t)accepted < len) {
                    break;
                }
            }
            need_ack = 1;
        } else if (tcp_seq_gt(seg_seq, sock->tcp_ack)) {
            /* Out-of-order payload: validate against the receive window and
             * retain within bounded quotas. Missing bytes stay unacknowledged. */
            uint32_t wnd = (uint32_t)sock->tcp_window;
            if (wnd > 0u) {
                uint32_t wnd_end = sock->tcp_ack + wnd;
                if (tcp_seq_lt(seg_seq, wnd_end)) {
                    uint32_t max_len = wnd_end - seg_seq;
                    uint16_t store_len = payload_len;
                    if ((uint32_t)store_len > max_len) {
                        store_len = (uint16_t)max_len;
                    }
                    if (store_len > 0u) {
                        tcp_reasm_insert(sock, seg_seq, payload, store_len);
                        sock->tcp_sack_last_valid = 1u;
                        sock->tcp_sack_last_seq = seg_seq;
                        sock->tcp_sack_last_len = store_len;
                    }
                }
            }
            need_ack = 1;
        } else {
            /* Entirely old duplicate payload: never store or advance. */
            need_ack = 1;
        }
    }

    /* Step 7: FIN processing, including out-of-order FIN queuing. */
    int sent_fin_ack = 0;
    uint32_t fin_seq = seg_seq + (uint32_t)payload_len;
    if (payload_state_ok) {
        if (tcph->fin) {
            if (fin_seq == sock->tcp_ack) {
                sock->tcp_ooo_fin_pending = 0u;
                sock->tcp_ooo_fin_seq = 0u;
                sent_fin_ack = tcp_rx_apply_fin(sock, dst_ip, dst_port, src_ip, src_port);
            } else if (tcp_seq_gt(fin_seq, sock->tcp_ack)) {
                uint32_t wnd = (uint32_t)sock->tcp_window;
                if (wnd > 0u && tcp_seq_lt(fin_seq, sock->tcp_ack + wnd)) {
                    if (!sock->tcp_ooo_fin_pending) {
                        sock->tcp_ooo_fin_pending = 1u;
                        sock->tcp_ooo_fin_seq = fin_seq;
                        g_tcp_reasm_fin_queued++;
                    }
                }
                need_ack = 1;
            }
        }
        if (sock->tcp_ooo_fin_pending && sock->tcp_ack == sock->tcp_ooo_fin_seq) {
            sock->tcp_ooo_fin_pending = 0u;
            sock->tcp_ooo_fin_seq = 0u;
            if (tcp_rx_apply_fin(sock, dst_ip, dst_port, src_ip, src_port)) {
                sent_fin_ack = 1;
            }
        }
    } else if (tcph->fin && fin_seq == sock->tcp_ack &&
               (sock->tcp_state == TCP_STATE_CLOSE_WAIT ||
                sock->tcp_state == TCP_STATE_CLOSING ||
                sock->tcp_state == TCP_STATE_LAST_ACK)) {
        sent_fin_ack = tcp_rx_apply_fin(sock, dst_ip, dst_port, src_ip, src_port);
    }

    if (need_ack && !sent_fin_ack) {
        (void)tcp_emit_segment(dst_ip, dst_port, src_ip, src_port,
                               sock->tcp_seq, sock->tcp_ack, TCP_FLAG_ACK,
                               sock->tcp_window, NULL, 0);
    }

    return 0;
}

tcp_tx_status_t tcp_tx_ex(int sock_id, uint32_t dst_ip, uint16_t dst_port,
                          const uint8_t *data, uint16_t len) {
    socket_t *sock = socket_get(sock_id);
    if (!sock) {
        return TCP_TX_ERR_INVALID;
    }

    if ((len > 0u && !data) || len > TCP_RETX_MAX_PAYLOAD) {
        return TCP_TX_ERR_INVALID;
    }
    if (dst_ip == 0u || dst_port == 0u) {
        return TCP_TX_ERR_INVALID;
    }
    if (sock->tcp_remote_ip != 0u &&
        (dst_ip != sock->tcp_remote_ip || dst_port != sock->tcp_remote_port)) {
        return TCP_TX_ERR_INVALID;
    }

    if (sock->tcp_app_closed) {
        return TCP_TX_ERR_STATE;
    }

    if (sock->tcp_state == TCP_STATE_CLOSED) {
        if (sock->tcp_timed_out) {
            return TCP_TX_ERR_TIMEOUT;
        }
        if (sock->tcp_rst_received) {
            return sock->tcp_was_established ? TCP_TX_ERR_RESET : TCP_TX_ERR_REFUSED;
        }
        return TCP_TX_ERR_STATE;
    }

    // Only allow payload transmission in ESTABLISHED or half-closed CLOSE_WAIT
    if (sock->tcp_state != TCP_STATE_ESTABLISHED &&
        sock->tcp_state != TCP_STATE_CLOSE_WAIT) {
        return TCP_TX_ERR_STATE;
    }

    uint32_t src_ip = tcp_resolve_src_ip(sock, dst_ip);
    if (src_ip == 0) {
        return TCP_TX_ERR_TRANSPORT;
    }

    if (len > 0u) {
        tcp_cc_check_idle(sock);
        /* Conservative fast recovery: block new data until the recovery
         * boundary is acknowledged; recovery only retransmits missing data. */
        if (sock->tcp_cc_in_recovery) {
            g_tcp_cc_backpressure++;
            sock->tcp_cc_backpressure++;
            return TCP_TX_ERR_BACKPRESSURE;
        }
        uint32_t unacked = sock->tcp_seq - sock->tcp_snd_una;
        uint32_t effective = sock->tcp_peer_window;
        if (sock->tcp_cwnd < effective) {
            effective = sock->tcp_cwnd;
        }
        uint32_t available = (effective > unacked) ? (effective - unacked) : 0u;
        if ((uint32_t)len > available) {
            uint32_t peer_available = (sock->tcp_peer_window > unacked)
                                          ? (uint32_t)(sock->tcp_peer_window - unacked)
                                          : 0u;
            if ((uint32_t)len > peer_available) {
                g_tcp_flow_control_backpressure++;
            } else {
                g_tcp_cc_backpressure++;
                sock->tcp_cc_backpressure++;
            }
            return TCP_TX_ERR_BACKPRESSURE;
        }
    }

    uint8_t flags = TCP_FLAG_ACK | ((len > 0) ? TCP_FLAG_PSH : 0u);
    uint32_t seg_seq = sock->tcp_seq;
    int slot = -1;

    if (len > 0) {
        slot = tcp_retx_enqueue(sock, src_ip, sock->local_port, dst_ip, dst_port,
                                seg_seq, seg_seq + len, flags, data, len);
        if (slot < 0) {
            return TCP_TX_ERR_BACKPRESSURE;
        }
    }

    sock->tcp_seq = seg_seq + len;
    int res = tcp_emit_segment(src_ip, sock->local_port, dst_ip, dst_port,
                               seg_seq, sock->tcp_ack, flags,
                               sock->tcp_window, data, len);
    if (res != 0) {
        if (slot >= 0) {
            tcp_retx_cancel_slot(slot, sock->id, seg_seq);
        }
        sock->tcp_seq = seg_seq;
        return TCP_TX_ERR_TRANSPORT;
    }

    if (len > 0u) {
        uint32_t inflight = sock->tcp_seq - sock->tcp_snd_una;
        if (inflight > sock->tcp_cc_peak_inflight) {
            sock->tcp_cc_peak_inflight = inflight;
        }
        if (g_tcp_clock_fn) {
            sock->tcp_cc_last_tx_ms = tcp_now_ms();
            sock->tcp_cc_last_tx_valid = 1u;
        }
        if (sock->tcp_tx_recovery_pending) {
            g_tcp_tx_after_recovery++;
            sock->tcp_tx_recovery_pending = 0u;
        }
    }

    return TCP_TX_OK;
}

int tcp_tx(int sock_id, uint32_t dst_ip, uint16_t dst_port, const uint8_t *data, uint16_t len) {
    return (tcp_tx_ex(sock_id, dst_ip, dst_port, data, len) == TCP_TX_OK) ? 0 : -1;
}

int tcp_advertise_window(int sock_id, uint32_t window) {
    socket_t *sock = socket_get(sock_id);
    if (!sock) {
        return -1;
    }

    sock->tcp_window = window;

    switch (sock->tcp_state) {
        case TCP_STATE_ESTABLISHED:
        case TCP_STATE_FIN_WAIT_1:
        case TCP_STATE_FIN_WAIT_2:
        case TCP_STATE_CLOSE_WAIT:
        case TCP_STATE_CLOSING:
        case TCP_STATE_LAST_ACK:
        case TCP_STATE_TIME_WAIT:
            break;
        default:
            return 0;
    }

    if (sock->tcp_remote_ip == 0u || sock->tcp_remote_port == 0u) {
        return 0;
    }
    uint32_t src_ip = tcp_resolve_src_ip(sock, sock->tcp_remote_ip);
    if (src_ip == 0u) {
        return 0;
    }
    return tcp_emit_segment(src_ip, sock->local_port,
                            sock->tcp_remote_ip, sock->tcp_remote_port,
                            sock->tcp_seq, sock->tcp_ack, TCP_FLAG_ACK,
                            sock->tcp_window, NULL, 0);
}

int tcp_timer_poll(uint64_t now_ms) {
    int events = 0;
    uint32_t cc_timeout_mask = 0u;

    /* 1. Process pending retransmissions (at most one step per entry per poll). */
    for (uint32_t i = 0; i < g_tcp_retx_pool_capacity; i++) {
        tcp_retx_entry_t *e = &g_retx_pool[i];
        if (!e->in_use) {
            continue;
        }
        if (now_ms < e->deadline_ms) {
            continue;
        }

        socket_t *sock = socket_get(e->sock_id);
        if (!sock || sock->tcp_state == TCP_STATE_CLOSED) {
            e->in_use = 0;
            continue;
        }

        /* One congestion-window reduction per socket per timeout poll. */
        if (e->sock_id >= 0 && e->sock_id < MAX_SOCKETS) {
            uint32_t bit = 1u << (uint32_t)e->sock_id;
            if ((cc_timeout_mask & bit) == 0u) {
                tcp_cc_on_timeout(sock);
                cc_timeout_mask |= bit;
            }
        }

        if (e->retries >= sock->tcp_max_retries) {
            sock->tcp_timed_out = 1;
            sock->tcp_timeout_events++;
            g_tcp_retx_exhausted++;
            g_tcp_timeout_events++;
            tcp_enter_closed(sock, 0);
            events++;
            continue;
        }

        /* Exponential backoff with upper cap before re-emitting. */
        e->retries++;
        e->retransmitted = 1u;
        e->rto_ms = (e->rto_ms >= (TCP_MAX_RTO_MS / 2u))
                        ? TCP_MAX_RTO_MS
                        : (e->rto_ms * 2u);
        if (sock->tcp_rto_ms < e->rto_ms) {
            sock->tcp_rto_ms = e->rto_ms;
        }
        e->deadline_ms = tcp_deadline_from(now_ms, e->rto_ms);
        sock->tcp_retx_count++;
        g_tcp_retransmissions++;
        events++;

        uint32_t ack = (e->flags & TCP_FLAG_ACK) ? sock->tcp_ack : 0u;
        (void)tcp_emit_segment(e->src_ip, e->src_port, e->dst_ip, e->dst_port,
                               e->seq, ack, e->flags, sock->tcp_window,
                               (e->len > 0) ? e->data : NULL, e->len);
    }

    /* 1b. Emit bounded zero-window persist probes. A probe reuses a retained
     * unacknowledged byte when one covers SND.NXT-1; otherwise it is a
     * zero-length ACK probe. It never advances SND.NXT or consumes a retx slot. */
    for (int id = 0; id < MAX_SOCKETS; id++) {
        socket_t *sock = socket_get(id);
        if (!sock || !sock->tcp_persist_armed) {
            continue;
        }
        if (!tcp_tx_state_allows_persist(sock) || sock->tcp_peer_window != 0u) {
            tcp_persist_sync(sock);
            continue;
        }
        if (now_ms < sock->tcp_persist_deadline_ms) {
            continue;
        }
        if (sock->tcp_persist_probes >= sock->tcp_persist_max_probes) {
            sock->tcp_persist_armed = 0u;
            sock->tcp_persist_deadline_ms = 0u;
            continue;
        }
        uint32_t src_ip = tcp_resolve_src_ip(sock, sock->tcp_remote_ip);
        if (src_ip == 0u) {
            sock->tcp_persist_armed = 0u;
            sock->tcp_persist_deadline_ms = 0u;
            continue;
        }
        uint32_t probe_seq = sock->tcp_seq - 1u;
        uint8_t probe_byte = 0u;
        const uint8_t *probe_data = NULL;
        uint16_t probe_len = 0u;
        if (tcp_retx_find_byte(sock->id, probe_seq, &probe_byte, 1)) {
            probe_data = &probe_byte;
            probe_len = 1u;
        }
        int rc = tcp_emit_segment(src_ip, sock->local_port,
                                  sock->tcp_remote_ip, sock->tcp_remote_port,
                                  probe_seq, sock->tcp_ack, TCP_FLAG_ACK,
                                  sock->tcp_window, probe_data, probe_len);
        if (rc == 0) {
            g_tcp_persist_probes++;
        }
        sock->tcp_persist_probes++;
        events++;
        if (sock->tcp_persist_probes >= sock->tcp_persist_max_probes) {
            sock->tcp_persist_armed = 0u;
            sock->tcp_persist_deadline_ms = 0u;
        } else {
            sock->tcp_persist_deadline_ms = tcp_deadline_from(now_ms, sock->tcp_persist_interval_ms);
        }
    }

    /* 2. Expire TIME_WAIT sockets once their monotonic deadline has elapsed. */
    for (int id = 0; id < MAX_SOCKETS; id++) {
        socket_t *sock = socket_get(id);
        if (sock && sock->tcp_state == TCP_STATE_TIME_WAIT &&
            sock->tcp_time_wait_armed && now_ms >= sock->tcp_time_wait_deadline_ms) {
            tcp_enter_closed(sock, 0);
            events++;
        }
    }

    /* 2b. Expire FIN_WAIT_2 sockets whose peer never completes the handshake. */
    for (int id = 0; id < MAX_SOCKETS; id++) {
        socket_t *sock = socket_get(id);
        if (sock && sock->tcp_state == TCP_STATE_FIN_WAIT_2 &&
            sock->tcp_fin_wait_2_armed && now_ms >= sock->tcp_fin_wait_2_deadline_ms) {
            tcp_enter_closed(sock, 0);
            events++;
        }
    }

    /* 3. Release retained slots for application-closed connections that are now fully terminated. */
    for (int id = 0; id < MAX_SOCKETS; id++) {
        socket_t *sock = socket_get(id);
        if (sock && sock->tcp_app_closed && sock->tcp_state == TCP_STATE_CLOSED) {
            g_tcp_deferred_frees++;
            (void)socket_close(id);
            events++;
        }
    }

    return events;
}

int tcp_next_timer_deadline(uint64_t *out_deadline_ms) {
    int found = 0;
    uint64_t earliest = UINT64_MAX;

    for (uint32_t i = 0; i < g_tcp_retx_pool_capacity; i++) {
        const tcp_retx_entry_t *e = &g_retx_pool[i];
        if (!e->in_use) {
            continue;
        }
        if (!found || e->deadline_ms < earliest) {
            earliest = e->deadline_ms;
            found = 1;
        }
    }

    for (int id = 0; id < MAX_SOCKETS; id++) {
        const socket_t *sock = socket_get(id);
        if (sock && sock->tcp_state == TCP_STATE_TIME_WAIT &&
            sock->tcp_time_wait_armed) {
            if (!found || sock->tcp_time_wait_deadline_ms < earliest) {
                earliest = sock->tcp_time_wait_deadline_ms;
                found = 1;
            }
        }
        if (sock && sock->tcp_state == TCP_STATE_FIN_WAIT_2 &&
            sock->tcp_fin_wait_2_armed) {
            if (!found || sock->tcp_fin_wait_2_deadline_ms < earliest) {
                earliest = sock->tcp_fin_wait_2_deadline_ms;
                found = 1;
            }
        }
        if (sock && sock->tcp_persist_armed) {
            if (!found || sock->tcp_persist_deadline_ms < earliest) {
                earliest = sock->tcp_persist_deadline_ms;
                found = 1;
            }
        }
    }

    if (found && out_deadline_ms) {
        *out_deadline_ms = earliest;
    }
    return found;
}

uint64_t tcp_next_wait_ms(void) {
    if (!g_tcp_clock_fn) {
        return UINT64_MAX;
    }
    uint64_t deadline = 0;
    if (!tcp_next_timer_deadline(&deadline)) {
        return UINT64_MAX;
    }
    uint64_t now = g_tcp_clock_fn(g_tcp_clock_ctx);
    if (deadline <= now) {
        return 0;
    }
    return deadline - now;
}

int tcp_timer_tick(void) {
    if (!g_tcp_clock_fn) {
        return 0;
    }
    return tcp_timer_poll(g_tcp_clock_fn(g_tcp_clock_ctx));
}

int tcp_set_rx_capacity(int sock_id, uint32_t capacity) {
    socket_t *sock = socket_get(sock_id);
    if (!sock) {
        return -1;
    }
    sock->tcp_window = capacity;
    return 0;
}

int tcp_set_rx_buffer_capacity(int sock_id, uint32_t capacity) {
    return tcp_set_rx_capacity(sock_id, capacity);
}

int tcp_set_receive_buffer_capacity(int sock_id, uint32_t capacity) {
    return tcp_set_rx_capacity(sock_id, capacity);
}

uint32_t tcp_get_rx_capacity(int sock_id) {
    socket_t *sock = socket_get(sock_id);
    if (!sock) {
        return 0u;
    }
    return sock->tcp_window;
}
