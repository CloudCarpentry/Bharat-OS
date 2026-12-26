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
    s->tcp_fin_sent = 0;
    s->tcp_fin_received = 0;
    s->tcp_rst_received = 0;
    s->tcp_timed_out = 0;
    s->tcp_max_retries = TCP_MAX_RETRIES;
    s->tcp_time_wait_armed = 0;
    s->tcp_rto_ms = TCP_INITIAL_RTO_MS;
    s->tcp_retx_count = 0;
    s->tcp_time_wait_deadline_ms = 0;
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
            socket_reset_tcp(&sockets[i]);
            return i;
        }
    }
    return -1; // No free sockets
}

int socket_bind(int id, uint32_t local_ip, uint16_t local_port) {
    if (id < 0 || id >= MAX_SOCKETS || sockets[id].state == SOCK_STATE_CLOSED) {
        return -1; // Invalid socket
    }

    // Check for conflicts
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

int socket_close(int id) {
    if (id < 0 || id >= MAX_SOCKETS) return -1;
    tcp_retx_clear_socket(id);
    sockets[id].state = SOCK_STATE_CLOSED;
    sockets[id].id = -1;
    sockets[id].local_ip = SOCK_ANY_IP;
    sockets[id].local_port = 0;
    sockets[id].flags = 0;
    sockets[id].rx_callback = NULL;
    socket_reset_tcp(&sockets[id]);
    return 0;
}

int socket_set_rx_callback(int id, void (*callback)(int, uint32_t, uint16_t, const uint8_t *, uint16_t)) {
    if (id < 0 || id >= MAX_SOCKETS || sockets[id].state == SOCK_STATE_CLOSED) return -1;
    sockets[id].rx_callback = callback;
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

socket_t *socket_get(int id) {
    if (id < 0 || id >= MAX_SOCKETS || sockets[id].state == SOCK_STATE_CLOSED) return NULL;
    return &sockets[id];
}
