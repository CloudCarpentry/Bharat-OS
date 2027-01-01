#include "socket_table.h"
#include <stddef.h>

static socket_t sockets[MAX_SOCKETS];

static void socket_reset_tcp(socket_t *s) {
    s->tcp_state = TCP_STATE_CLOSED;
    s->tcp_remote_ip = 0;
    s->tcp_remote_port = 0;
    s->tcp_iss = 0;
    s->tcp_irs = 0;
    s->tcp_snd_una = 0;
    s->tcp_seq = 0;
    s->tcp_ack = 0;
    s->tcp_window = 8192;
    s->tcp_peer_window = 0;
    s->tcp_peer_wl1 = 0;
    s->tcp_peer_wl2 = 0;
    s->tcp_peer_wl_valid = 0;
    s->tcp_zero_window_active = 0;
    s->tcp_persist_armed = 0;
    s->tcp_persist_probes = 0;
    s->tcp_persist_max_probes = TCP_PERSIST_MAX_PROBES;
    s->tcp_tx_recovery_pending = 0;
    s->tcp_persist_interval_ms = TCP_PERSIST_INTERVAL_MS;
    s->tcp_persist_deadline_ms = 0;
    s->tcp_fin_sent = 0;
    s->tcp_fin_received = 0;
    s->tcp_rst_received = 0;
    s->tcp_timed_out = 0;
    s->tcp_was_established = 0;
    s->tcp_max_retries = TCP_MAX_RETRIES;
    s->tcp_time_wait_armed = 0;
    s->tcp_time_wait_deadline_ms = 0;
    s->tcp_fin_wait_2_armed = 0;
    s->tcp_fin_wait_2_deadline_ms = 0;
    s->tcp_app_closed = 0;
    s->tcp_rto_ms = TCP_INITIAL_RTO_MS;
    s->tcp_initial_rto_ms = TCP_INITIAL_RTO_MS;
    s->tcp_srtt_q8 = 0;
    s->tcp_rttvar_q8 = 0;
    s->tcp_rtt_samples = 0;
    s->tcp_rtt_rejected = 0;
    s->tcp_timeout_events = 0;
    s->tcp_rtt_valid = 0;
    s->tcp_retx_count = 0;
    s->tcp_cwnd = TCP_CC_INITIAL_CWND;
    s->tcp_ssthresh = TCP_CC_MAX_CWND;
    s->tcp_cc_acked_bytes = 0;
    s->tcp_dup_acks = 0;
    s->tcp_recover_seq = 0;
    s->tcp_cc_fast_retx = 0;
    s->tcp_cc_recovery_episodes = 0;
    s->tcp_cc_timeout_reductions = 0;
    s->tcp_cc_backpressure = 0;
    s->tcp_cc_peak_inflight = 0;
    s->tcp_cc_last_tx_ms = 0;
    s->tcp_cc_state = TCP_CC_SLOW_START;
    s->tcp_cc_in_recovery = 0;
    s->tcp_cc_last_tx_valid = 0;
    s->tcp_ooo_segments = 0;
    s->tcp_ooo_bytes = 0;
    s->tcp_ooo_fin_pending = 0;
    s->tcp_ooo_fin_reserved = 0;
    s->tcp_ooo_fin_seq = 0;
    s->tcp_ooo_stored_segments = 0;
    s->tcp_ooo_duplicate_segments = 0;
    s->tcp_ooo_overlap_segments = 0;
    s->tcp_ooo_conflicting_overlaps = 0;
    s->tcp_ooo_pool_exhaustions = 0;
    s->tcp_ooo_hits = 0;
    s->tcp_sack_permitted_local = 0;
    s->tcp_sack_permitted_remote = 0;
    s->tcp_sack_last_valid = 0;

    s->tcp_wscale_local = 0;
    s->tcp_wscale_remote = 0;
    s->tcp_wscale_permitted_local = 0;
    s->tcp_wscale_permitted_remote = 0;
    s->tcp_window_scale_local = 0;
    s->tcp_window_scale_remote = 0;
    s->tcp_rcv_wscale = 0;
    s->tcp_snd_wscale = 0;
    s->tcp_window_scale = 0;
    s->tcp_peer_window_scale = 0;
    s->tcp_sack_last_seq = 0;
    s->tcp_sack_last_len = 0;
    s->tcp_sack_blocks_received = 0;
    s->tcp_sack_invalid_blocks = 0;
    s->tcp_parent_id = -1;
    s->tcp_backlog = 0;
    s->tcp_accept_count = 0;
    for (int i = 0; i < TCP_LISTEN_BACKLOG_MAX; i++) {
        s->tcp_accept_queue[i] = -1;
    }
}

void socket_table_init(void) {
    tcp_retx_reset_all();
    for (int i = 0; i < MAX_SOCKETS; i++) {
        sockets[i].id = -1;
        sockets[i].state = SOCK_STATE_CLOSED;
        sockets[i].local_ip = SOCK_ANY_IP;
        sockets[i].local_port = 0;
        sockets[i].flags = 0;
        sockets[i].rx_callback = NULL;
        sockets[i].tcp_rx_deliver = NULL;
        socket_reset_tcp(&sockets[i]);
    }
}

int socket_create(void) {
    for (int i = 0; i < MAX_SOCKETS; i++) {
        if (sockets[i].state == SOCK_STATE_CLOSED) {
            sockets[i].id = i;
            sockets[i].state = SOCK_STATE_BOUND; // Simplified for Phase 2: Create = Bind
            sockets[i].local_ip = SOCK_ANY_IP;
            sockets[i].local_port = 0;
            sockets[i].flags = 0;
            sockets[i].rx_callback = NULL;
            sockets[i].tcp_rx_deliver = NULL;
            socket_reset_tcp(&sockets[i]);
            return i;
        }
    }
    return -1; // No free sockets
}

int socket_create_child(int parent_id, uint32_t local_ip, uint16_t local_port,
                        uint32_t remote_ip, uint16_t remote_port) {
    socket_t *parent = socket_get(parent_id);
    if (!parent) {
        return -1;
    }
    int id = socket_create();
    if (id < 0) {
        return -1;
    }
    socket_t *child = &sockets[id];
    child->local_ip = local_ip;
    child->local_port = local_port;
    child->tcp_remote_ip = remote_ip;
    child->tcp_remote_port = remote_port;
    child->tcp_window = parent->tcp_window;
    child->tcp_wscale_local = parent->tcp_wscale_local;
    child->tcp_wscale_remote = parent->tcp_wscale_remote;
    child->tcp_wscale_permitted_local = parent->tcp_wscale_permitted_local;
    child->tcp_wscale_permitted_remote = parent->tcp_wscale_permitted_remote;
    child->tcp_window_scale_local = parent->tcp_window_scale_local;
    child->tcp_window_scale_remote = parent->tcp_window_scale_remote;
    child->tcp_rcv_wscale = parent->tcp_rcv_wscale;
    child->tcp_snd_wscale = parent->tcp_snd_wscale;
    child->tcp_window_scale = parent->tcp_window_scale;
    child->tcp_peer_window_scale = parent->tcp_peer_window_scale;
    child->tcp_initial_rto_ms = parent->tcp_initial_rto_ms;
    child->tcp_rto_ms = child->tcp_initial_rto_ms;
    child->tcp_max_retries = parent->tcp_max_retries;
    child->rx_callback = parent->rx_callback;
    child->tcp_rx_deliver = parent->tcp_rx_deliver;
    child->tcp_parent_id = parent_id;
    return id;
}

int socket_bind(int id, uint32_t local_ip, uint16_t local_port) {
    if (id < 0 || id >= MAX_SOCKETS || sockets[id].state == SOCK_STATE_CLOSED) {
        return -1; // Invalid socket
    }

    // Check for conflicts against other standalone sockets
    for (int i = 0; i < MAX_SOCKETS; i++) {
        if (i != id && sockets[i].state == SOCK_STATE_BOUND &&
            sockets[i].local_port == local_port &&
            (sockets[i].local_ip == SOCK_ANY_IP || local_ip == SOCK_ANY_IP || sockets[i].local_ip == local_ip)) {
            return -1; // Port in use
        }
    }

    sockets[id].local_ip = local_ip;
    sockets[id].local_port = local_port;
    return 0;
}

static void detach_from_parent(socket_t *s) {
    if (s->tcp_parent_id < 0 || s->tcp_parent_id >= MAX_SOCKETS) {
        return;
    }
    socket_t *parent = &sockets[s->tcp_parent_id];
    for (uint8_t i = 0; i < parent->tcp_accept_count; i++) {
        if (parent->tcp_accept_queue[i] == s->id) {
            for (uint8_t j = i; j + 1 < parent->tcp_accept_count; j++) {
                parent->tcp_accept_queue[j] = parent->tcp_accept_queue[j + 1];
            }
            parent->tcp_accept_count--;
            parent->tcp_accept_queue[parent->tcp_accept_count] = -1;
            break;
        }
    }
    s->tcp_parent_id = -1;
}

int socket_close(int id) {
    if (id < 0 || id >= MAX_SOCKETS) return -1;
    socket_t *s = &sockets[id];

    /* Clean up any unaccepted child sockets owned by this listener. */
    while (s->tcp_accept_count > 0) {
        int child_id = s->tcp_accept_queue[0];
        if (child_id >= 0 && child_id < MAX_SOCKETS && child_id != id) {
            sockets[child_id].tcp_parent_id = -1;
            (void)socket_close(child_id);
        }
        for (uint8_t j = 0; j + 1 < s->tcp_accept_count; j++) {
            s->tcp_accept_queue[j] = s->tcp_accept_queue[j + 1];
        }
        s->tcp_accept_count--;
        s->tcp_accept_queue[s->tcp_accept_count] = -1;
    }

    detach_from_parent(s);
    tcp_reasm_clear_socket(id);
    tcp_retx_clear_socket(id);
    s->state = SOCK_STATE_CLOSED;
    s->id = -1;
    s->local_ip = SOCK_ANY_IP;
    s->local_port = 0;
    s->flags = 0;
    s->rx_callback = NULL;
    s->tcp_rx_deliver = NULL;
    socket_reset_tcp(s);
    return 0;
}

int socket_set_rx_callback(int id, void (*callback)(int, uint32_t, uint16_t, const uint8_t *, uint16_t)) {
    if (id < 0 || id >= MAX_SOCKETS || sockets[id].state == SOCK_STATE_CLOSED) return -1;
    sockets[id].rx_callback = callback;
    return 0;
}

int socket_set_tcp_rx_deliver(int id, uint32_t (*callback)(int, uint32_t, uint16_t,
                                                             const uint8_t *, uint16_t, uint32_t *)) {
    if (id < 0 || id >= MAX_SOCKETS || sockets[id].state == SOCK_STATE_CLOSED) return -1;
    sockets[id].tcp_rx_deliver = callback;
    return 0;
}

socket_t *socket_lookup(uint32_t local_ip, uint16_t local_port) {
    for (int i = 0; i < MAX_SOCKETS; i++) {
        if (sockets[i].state == SOCK_STATE_BOUND && sockets[i].local_port == local_port) {
            if (sockets[i].local_ip == SOCK_ANY_IP || sockets[i].local_ip == local_ip) {
                return &sockets[i];
            }
        }
    }
    return NULL;
}

socket_t *socket_lookup_tcp(uint32_t local_ip, uint16_t local_port,
                            uint32_t remote_ip, uint16_t remote_port) {
    socket_t *listen_match = NULL;
    socket_t *unbound_active_match = NULL;
    socket_t *closed_match = NULL;

    for (int i = 0; i < MAX_SOCKETS; i++) {
        socket_t *s = &sockets[i];
        if (s->state != SOCK_STATE_BOUND || s->local_port != local_port) {
            continue;
        }
        if (s->local_ip != SOCK_ANY_IP && s->local_ip != local_ip) {
            continue;
        }

        if (s->tcp_state == TCP_STATE_LISTEN) {
            if (!listen_match) {
                listen_match = s;
            }
        } else if (s->tcp_state == TCP_STATE_CLOSED) {
            if (!closed_match) {
                closed_match = s;
            }
        } else if (s->tcp_remote_ip == remote_ip && s->tcp_remote_port == remote_port) {
            return s; /* Exact 4-tuple match takes highest priority */
        } else if (s->tcp_remote_ip == 0 && !unbound_active_match) {
            unbound_active_match = s;
        }
    }

    if (unbound_active_match) {
        return unbound_active_match;
    }
    if (listen_match) {
        return listen_match;
    }
    return closed_match;
}

socket_t *socket_get(int id) {
    if (id < 0 || id >= MAX_SOCKETS || sockets[id].state == SOCK_STATE_CLOSED) return NULL;
    return &sockets[id];
}
