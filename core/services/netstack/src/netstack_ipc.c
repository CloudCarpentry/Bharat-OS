#include "netstack_ipc.h"
#include "socket_table.h"
#include "tcp.h"
#include "udp.h"
#include <bharat/runtime/freestanding_string.h>

typedef struct {
    uint16_t len;
    uint32_t src_ip;
    uint16_t src_port;
    uint8_t  data[NETSTACK_IPC_MAX_PAYLOAD];
} ipc_udp_dgram_t;

typedef struct {
    ipc_udp_dgram_t items[NETSTACK_IPC_UDP_QUEUE_DEPTH];
    uint16_t head;
    uint16_t tail;
    uint16_t count;
    uint32_t dropped;
} ipc_udp_rx_queue_t;

typedef struct {
    uint8_t  in_use;
    uint8_t  closing;
    uint8_t  proto;
    uint32_t rx_head;
    uint32_t rx_tail;
    uint32_t rx_count;
    uint64_t owner_id;
    uint32_t generation;
    uint32_t last_src_ip;
    uint16_t last_src_port;
    uint8_t  connect_started;
    uint32_t connect_addr;
    uint16_t connect_port;
    union {
        uint8_t stream[NETSTACK_IPC_RX_CAP];
        ipc_udp_rx_queue_t udp;
    } rx;
} ipc_sock_meta_t;

static ipc_sock_meta_t g_ipc_meta[MAX_SOCKETS];
static uint32_t g_next_gen = 1u;
static uint32_t g_ipc_rx_capacity = NETSTACK_IPC_RX_CAP;
static uint32_t g_ipc_close_ok = 0u;
static uint32_t g_ipc_close_deferred = 0u;
static uint32_t g_ipc_close_backpressure = 0u;
static uint32_t g_ipc_close_denied = 0u;

static uint32_t alloc_generation(void) {
    uint32_t g = g_next_gen++;
    if (g_next_gen == 0u) {
        g_next_gen = 1u;
    }
    return g;
}

static void udp_queue_drop(ipc_sock_meta_t *m) {
    if (m->rx.udp.dropped != UINT32_MAX) {
        m->rx.udp.dropped++;
    }
}

/* UDP datagram delivery: one bounded queue entry per datagram, keeping the
 * sender IP/port with that datagram. Oversized datagrams and queue overflow
 * are dropped whole (tail drop), never partially copied or merged. */
static void ipc_rx_callback(int sock_id, uint32_t src_ip, uint16_t src_port,
                            const uint8_t *data, uint16_t len) {
    if (sock_id < 0 || sock_id >= MAX_SOCKETS) {
        return;
    }
    ipc_sock_meta_t *m = &g_ipc_meta[sock_id];
    if (!m->in_use || m->proto != NETSTACK_PROTO_UDP) {
        return;
    }
    if (len > 0u && !data) {
        udp_queue_drop(m);
        return;
    }
    if (len > NETSTACK_IPC_MAX_PAYLOAD ||
        m->rx.udp.count >= NETSTACK_IPC_UDP_QUEUE_DEPTH) {
        udp_queue_drop(m);
        return;
    }

    ipc_udp_dgram_t *d = &m->rx.udp.items[m->rx.udp.tail];
    d->len = len;
    d->src_ip = src_ip;
    d->src_port = src_port;
    if (len > 0u) {
        memcpy(d->data, data, len);
    }
    m->rx.udp.tail = (uint16_t)((m->rx.udp.tail + 1u) % NETSTACK_IPC_UDP_QUEUE_DEPTH);
    m->rx.udp.count++;
}

/* TCP stream delivery: accept as much as fits in the bounded ring and report
 * remaining receive window. The TCP layer advances RCV.NXT only for accepted
 * bytes, so unaccepted bytes are retransmitted instead of silently dropped. */
static uint32_t ipc_tcp_rx_deliver(int sock_id, uint32_t src_ip, uint16_t src_port,
                                   const uint8_t *data, uint16_t len,
                                   uint32_t *out_window) {
    if (out_window) {
        *out_window = 0u;
    }
    if (sock_id < 0 || sock_id >= MAX_SOCKETS || !data || len == 0u) {
        return 0u;
    }
    ipc_sock_meta_t *m = &g_ipc_meta[sock_id];
    if (!m->in_use) {
        return 0u;
    }
    m->last_src_ip = src_ip;
    m->last_src_port = src_port;

    uint32_t capacity = g_ipc_rx_capacity;
    uint32_t free_bytes = (capacity > m->rx_count) ? (capacity - m->rx_count) : 0u;
    uint32_t take32 = (len < free_bytes) ? (uint32_t)len : free_bytes;
    if (take32 > (uint32_t)UINT16_MAX) {
        take32 = (uint32_t)UINT16_MAX;
    }
    uint16_t take = (uint16_t)take32;
    for (uint16_t i = 0; i < take; i++) {
        m->rx.stream[m->rx_tail] = data[i];
        m->rx_tail++;
        if (capacity != 0u && m->rx_tail >= capacity) {
            m->rx_tail = 0u;
        }
        m->rx_count++;
    }
    if (out_window) {
        *out_window = (capacity > m->rx_count) ? (capacity - m->rx_count) : 0u;
    }
    return take;
}

static void reset_meta_slot(int sock_id) {
    if (sock_id < 0 || sock_id >= MAX_SOCKETS) {
        return;
    }
    memset(&g_ipc_meta[sock_id], 0, sizeof(ipc_sock_meta_t));
}

static int32_t authorize_socket(const netstack_ipc_caller_t *caller,
                                const netstack_ipc_req_t *req,
                                uint32_t required_right,
                                ipc_sock_meta_t **out_meta) {
    if (!caller || caller->caller_id == 0u) {
        return NETSTACK_IPC_ERR_DENIED;
    }
    if ((caller->cap_rights & required_right) != required_right) {
        return NETSTACK_IPC_ERR_DENIED;
    }
    if (req->sock_id < 0 || req->sock_id >= MAX_SOCKETS) {
        return NETSTACK_IPC_ERR_INVALID;
    }
    ipc_sock_meta_t *m = &g_ipc_meta[req->sock_id];
    if (!m->in_use) {
        return NETSTACK_IPC_ERR_STATE;
    }
    if (m->closing) {
        return NETSTACK_IPC_ERR_STATE;
    }
    if (m->owner_id != caller->caller_id) {
        return NETSTACK_IPC_ERR_DENIED;
    }
    if (req->cap_generation == 0u || m->generation != req->cap_generation) {
        return NETSTACK_IPC_ERR_DENIED;
    }
    *out_meta = m;
    return NETSTACK_IPC_OK;
}

static int32_t ipc_tcp_closed_status(const socket_t *sock) {
    if (!sock) {
        return NETSTACK_IPC_ERR_STATE;
    }
    if (sock->tcp_timed_out) {
        return NETSTACK_IPC_ERR_TIMEOUT;
    }
    if (sock->tcp_rst_received) {
        return sock->tcp_was_established ? NETSTACK_IPC_ERR_RESET
                                         : NETSTACK_IPC_ERR_REFUSED;
    }
    return NETSTACK_IPC_ERR_STATE;
}

static int ipc_tcp_is_connected_state(tcp_state_t state) {
    return state == TCP_STATE_ESTABLISHED ||
           state == TCP_STATE_CLOSE_WAIT ||
           state == TCP_STATE_FIN_WAIT_1 ||
           state == TCP_STATE_FIN_WAIT_2 ||
           state == TCP_STATE_CLOSING ||
           state == TCP_STATE_LAST_ACK ||
           state == TCP_STATE_TIME_WAIT;
}

static int32_t ipc_tcp_recv_empty_status(const socket_t *sock) {
    if (!sock) {
        return NETSTACK_IPC_ERR_STATE;
    }
    if (sock->tcp_rst_received || sock->tcp_timed_out) {
        return ipc_tcp_closed_status(sock);
    }
    if (sock->tcp_fin_received ||
        sock->tcp_state == TCP_STATE_CLOSE_WAIT ||
        sock->tcp_state == TCP_STATE_CLOSING ||
        sock->tcp_state == TCP_STATE_LAST_ACK ||
        sock->tcp_state == TCP_STATE_TIME_WAIT ||
        (sock->tcp_state == TCP_STATE_CLOSED && sock->tcp_was_established)) {
        return NETSTACK_IPC_ERR_EOF;
    }
    if (sock->tcp_state == TCP_STATE_ESTABLISHED ||
        sock->tcp_state == TCP_STATE_FIN_WAIT_1 ||
        sock->tcp_state == TCP_STATE_FIN_WAIT_2) {
        return NETSTACK_IPC_ERR_AGAIN;
    }
    return NETSTACK_IPC_ERR_STATE;
}

static int32_t ipc_tcp_tx_status_to_ipc(tcp_tx_status_t tx) {
    switch (tx) {
        case TCP_TX_OK:             return NETSTACK_IPC_OK;
        case TCP_TX_ERR_INVALID:    return NETSTACK_IPC_ERR_INVALID;
        case TCP_TX_ERR_STATE:      return NETSTACK_IPC_ERR_STATE;
        case TCP_TX_ERR_BACKPRESSURE: return NETSTACK_IPC_ERR_AGAIN;
        case TCP_TX_ERR_RESET:      return NETSTACK_IPC_ERR_RESET;
        case TCP_TX_ERR_TIMEOUT:    return NETSTACK_IPC_ERR_TIMEOUT;
        case TCP_TX_ERR_TRANSPORT:  return NETSTACK_IPC_ERR_TRANSPORT;
        case TCP_TX_ERR_REFUSED:    return NETSTACK_IPC_ERR_REFUSED;
        default:                    return NETSTACK_IPC_ERR_STATE;
    }
}

void netstack_ipc_init(void) {
    memset(g_ipc_meta, 0, sizeof(g_ipc_meta));
    g_next_gen = 1u;
    g_ipc_close_ok = 0u;
    g_ipc_close_deferred = 0u;
    g_ipc_close_backpressure = 0u;
    g_ipc_close_denied = 0u;
    g_ipc_rx_capacity = NETSTACK_IPC_RX_CAP;
}

static int netstack_ipc_set_rx_capacity_impl(uint32_t capacity) {
    if (capacity > (uint32_t)NETSTACK_IPC_RX_CAP) {
        return -1;
    }
    g_ipc_rx_capacity = capacity;
    for (int i = 0; i < MAX_SOCKETS; i++) {
        if (g_ipc_meta[i].in_use && g_ipc_meta[i].proto == NETSTACK_PROTO_TCP) {
            socket_t *s = socket_get(i);
            if (s) {
                s->tcp_window = capacity;
            }
        }
    }
    return 0;
}

int netstack_ipc_set_rx_capacity(uint32_t capacity) {
    return netstack_ipc_set_rx_capacity_impl(capacity);
}
uint32_t netstack_ipc_get_rx_capacity(void) {
    return g_ipc_rx_capacity;
}
int netstack_ipc_set_rx_buffer_capacity(uint32_t capacity) {
    return netstack_ipc_set_rx_capacity_impl(capacity);
}
uint32_t netstack_ipc_get_rx_buffer_capacity(void) {
    return g_ipc_rx_capacity;
}
int netstack_ipc_set_receive_buffer_capacity(uint32_t capacity) {
    return netstack_ipc_set_rx_capacity_impl(capacity);
}
uint32_t netstack_ipc_get_receive_buffer_capacity(void) {
    return g_ipc_rx_capacity;
}

void netstack_ipc_get_diagnostics(netstack_ipc_diagnostics_t *out) {
    if (!out) {
        return;
    }
    memset(out, 0, sizeof(*out));
    for (int i = 0; i < MAX_SOCKETS; i++) {
        if (g_ipc_meta[i].in_use) {
            out->sockets_active++;
        }
        if (g_ipc_meta[i].closing) {
            out->sockets_closing++;
        }
    }
    out->close_ok = g_ipc_close_ok;
    out->close_deferred = g_ipc_close_deferred;
    out->close_backpressure = g_ipc_close_backpressure;
    out->close_denied = g_ipc_close_denied;
}

int32_t netstack_ipc_handle(const netstack_ipc_caller_t *caller,
                            const netstack_ipc_req_t *req,
                            netstack_ipc_resp_t *resp) {
    if (!req || !resp) {
        return NETSTACK_IPC_ERR_INVALID;
    }
    memset(resp, 0, sizeof(*resp));
    resp->sock_id = -1;

    if (!caller || caller->caller_id == 0u) {
        resp->status = NETSTACK_IPC_ERR_DENIED;
        return resp->status;
    }

    ipc_sock_meta_t *m = NULL;
    int32_t auth = NETSTACK_IPC_OK;

    switch (req->opcode) {
        case NETSTACK_OP_SOCKET_CREATE: {
            if ((caller->cap_rights & NETSTACK_RIGHT_CREATE) == 0u) {
                resp->status = NETSTACK_IPC_ERR_DENIED;
                break;
            }
            if (req->proto != NETSTACK_PROTO_UDP && req->proto != NETSTACK_PROTO_TCP) {
                resp->status = NETSTACK_IPC_ERR_INVALID;
                break;
            }
            int sid = socket_create();
            if (sid < 0 || sid >= MAX_SOCKETS) {
                resp->status = NETSTACK_IPC_ERR_NO_MEM;
                break;
            }
            reset_meta_slot(sid);
            g_ipc_meta[sid].in_use = 1u;
            g_ipc_meta[sid].proto = (uint8_t)req->proto;
            g_ipc_meta[sid].owner_id = caller->caller_id;
            g_ipc_meta[sid].generation = alloc_generation();
            if (req->proto == NETSTACK_PROTO_TCP) {
                socket_t *s = socket_get(sid);
                if (s) {
                    s->tcp_window = g_ipc_rx_capacity;
                }
                (void)socket_set_tcp_rx_deliver(sid, ipc_tcp_rx_deliver);
            } else {
                (void)socket_set_rx_callback(sid, ipc_rx_callback);
            }

            resp->status = NETSTACK_IPC_OK;
            resp->sock_id = sid;
            resp->cap_generation = g_ipc_meta[sid].generation;
            break;
        }

        case NETSTACK_OP_SOCKET_BIND: {
            auth = authorize_socket(caller, req, NETSTACK_RIGHT_BIND, &m);
            if (auth != NETSTACK_IPC_OK) {
                resp->status = auth;
                break;
            }
            if (req->port == 0u) {
                resp->status = NETSTACK_IPC_ERR_INVALID;
                break;
            }
            if (req->port < NETSTACK_PRIV_PORT_LIMIT &&
                (caller->cap_rights & NETSTACK_RIGHT_PRIV_PORT) == 0u) {
                resp->status = NETSTACK_IPC_ERR_DENIED;
                break;
            }
            if (socket_bind(req->sock_id, req->addr, req->port) != 0) {
                resp->status = NETSTACK_IPC_ERR_STATE;
                break;
            }
            resp->status = NETSTACK_IPC_OK;
            resp->sock_id = req->sock_id;
            resp->cap_generation = m->generation;
            break;
        }

        case NETSTACK_OP_SOCKET_LISTEN: {
            auth = authorize_socket(caller, req, NETSTACK_RIGHT_BIND, &m);
            if (auth != NETSTACK_IPC_OK) {
                resp->status = auth;
                break;
            }
            if (m->proto != NETSTACK_PROTO_TCP) {
                resp->status = NETSTACK_IPC_ERR_INVALID;
                break;
            }
            uint8_t backlog = (uint8_t)(req->proto & 0xFFu);
            if (tcp_listen_backlog(req->sock_id, backlog) != 0) {
                resp->status = NETSTACK_IPC_ERR_STATE;
                break;
            }
            resp->status = NETSTACK_IPC_OK;
            resp->sock_id = req->sock_id;
            resp->cap_generation = m->generation;
            break;
        }

        case NETSTACK_OP_SOCKET_ACCEPT: {
            auth = authorize_socket(caller, req, NETSTACK_RIGHT_CONNECT, &m);
            if (auth != NETSTACK_IPC_OK) {
                resp->status = auth;
                break;
            }
            if (m->proto != NETSTACK_PROTO_TCP) {
                resp->status = NETSTACK_IPC_ERR_INVALID;
                break;
            }
            int child_id = tcp_accept(req->sock_id);
            if (child_id < 0 || child_id >= MAX_SOCKETS) {
                resp->status = NETSTACK_IPC_ERR_AGAIN;
                break;
            }
            socket_t *child = socket_get(child_id);
            reset_meta_slot(child_id);
            g_ipc_meta[child_id].in_use = 1u;
            g_ipc_meta[child_id].proto = NETSTACK_PROTO_TCP;
            g_ipc_meta[child_id].owner_id = caller->caller_id;
            g_ipc_meta[child_id].generation = alloc_generation();
            (void)socket_set_tcp_rx_deliver(child_id, ipc_tcp_rx_deliver);
            if (child) {
                if (child->tcp_window != g_ipc_rx_capacity) {
                    /* Reopen a window that was closed while data arrived before accept. */
                    (void)tcp_advertise_window(child_id, g_ipc_rx_capacity);
                }
            }

            resp->status = NETSTACK_IPC_OK;
            resp->sock_id = child_id;
            resp->cap_generation = g_ipc_meta[child_id].generation;
            if (child) {
                resp->peer_addr = child->tcp_remote_ip;
                resp->peer_port = child->tcp_remote_port;
            }
            break;
        }

        case NETSTACK_OP_SOCKET_CONNECT: {
            auth = authorize_socket(caller, req, NETSTACK_RIGHT_CONNECT, &m);
            if (auth != NETSTACK_IPC_OK) {
                resp->status = auth;
                break;
            }
            if (m->proto != NETSTACK_PROTO_TCP) {
                resp->status = NETSTACK_IPC_ERR_INVALID;
                break;
            }
            if (req->addr == 0u || req->port == 0u) {
                resp->status = NETSTACK_IPC_ERR_INVALID;
                break;
            }
            if (!m->connect_started) {
                if (tcp_connect(req->sock_id, req->addr, req->port) != 0) {
                    socket_t *s = socket_get(req->sock_id);
                    resp->status = ipc_tcp_closed_status(s);
                    break;
                }
                m->connect_started = 1u;
                m->connect_addr = req->addr;
                m->connect_port = req->port;
            } else if (req->addr != m->connect_addr || req->port != m->connect_port) {
                resp->status = NETSTACK_IPC_ERR_INVALID;
                break;
            }

            socket_t *s = socket_get(req->sock_id);
            if (!s) {
                resp->status = NETSTACK_IPC_ERR_STATE;
                break;
            }
            resp->sock_id = req->sock_id;
            resp->cap_generation = m->generation;
            if (ipc_tcp_is_connected_state(s->tcp_state)) {
                resp->status = NETSTACK_IPC_OK;
                resp->peer_addr = s->tcp_remote_ip;
                resp->peer_port = s->tcp_remote_port;
            } else if (s->tcp_state == TCP_STATE_SYN_SENT ||
                       s->tcp_state == TCP_STATE_SYN_RECEIVED) {
                resp->status = NETSTACK_IPC_ERR_AGAIN;
            } else if (s->tcp_state == TCP_STATE_CLOSED) {
                resp->status = ipc_tcp_closed_status(s);
            } else {
                resp->status = NETSTACK_IPC_ERR_STATE;
            }
            break;
        }

        case NETSTACK_OP_SOCKET_SEND: {
            auth = authorize_socket(caller, req, NETSTACK_RIGHT_SEND, &m);
            if (auth != NETSTACK_IPC_OK) {
                resp->status = auth;
                break;
            }
            if (req->data_len > NETSTACK_IPC_MAX_PAYLOAD) {
                resp->status = NETSTACK_IPC_ERR_INVALID;
                break;
            }
            resp->sock_id = req->sock_id;
            if (m->proto == NETSTACK_PROTO_UDP) {
                int rc = udp_tx(req->sock_id, req->addr, req->port, req->data, req->data_len);
                resp->status = (rc == 0) ? NETSTACK_IPC_OK : NETSTACK_IPC_ERR_STATE;
                resp->data_len = (rc == 0) ? req->data_len : 0u;
            } else if (m->proto == NETSTACK_PROTO_TCP) {
                tcp_tx_status_t tx = tcp_tx_ex(req->sock_id, req->addr, req->port,
                                               req->data, req->data_len);
                resp->status = ipc_tcp_tx_status_to_ipc(tx);
                resp->data_len = (tx == TCP_TX_OK) ? req->data_len : 0u;
                socket_t *s = socket_get(req->sock_id);
                if (s) {
                    resp->peer_addr = s->tcp_remote_ip;
                    resp->peer_port = s->tcp_remote_port;
                }
            } else {
                resp->status = NETSTACK_IPC_ERR_INVALID;
            }
            break;
        }

        case NETSTACK_OP_SOCKET_RECV: {
            auth = authorize_socket(caller, req, NETSTACK_RIGHT_RECV, &m);
            if (auth != NETSTACK_IPC_OK) {
                resp->status = auth;
                break;
            }
            uint16_t max_out = req->data_len;
            if (max_out == 0u || max_out > NETSTACK_IPC_MAX_PAYLOAD) {
                max_out = NETSTACK_IPC_MAX_PAYLOAD;
            }
            if (m->proto == NETSTACK_PROTO_UDP) {
                if (m->rx.udp.count == 0u) {
                    resp->status = NETSTACK_IPC_ERR_AGAIN;
                    resp->sock_id = req->sock_id;
                    resp->cap_generation = m->generation;
                    break;
                }
                ipc_udp_dgram_t *d = &m->rx.udp.items[m->rx.udp.head];
                uint16_t take = (d->len < max_out) ? d->len : max_out;
                if (take > 0u) {
                    memcpy(resp->data, d->data, take);
                }
                resp->status = NETSTACK_IPC_OK;
                resp->sock_id = req->sock_id;
                resp->cap_generation = m->generation;
                resp->peer_addr = d->src_ip;
                resp->peer_port = d->src_port;
                resp->data_len = take;
                /* A short receive buffer truncates and discards the rest of
                 * this datagram; the next RECV starts at the next datagram. */
                m->rx.udp.head = (uint16_t)((m->rx.udp.head + 1u) % NETSTACK_IPC_UDP_QUEUE_DEPTH);
                m->rx.udp.count--;
                break;
            }
            if (m->rx_count == 0u) {
                resp->status = ipc_tcp_recv_empty_status(socket_get(req->sock_id));
                resp->sock_id = req->sock_id;
                resp->cap_generation = m->generation;
                break;
            }
            uint32_t take32 = (m->rx_count < (uint32_t)max_out) ? m->rx_count : (uint32_t)max_out;
            if (take32 > (uint32_t)UINT16_MAX) {
                take32 = (uint32_t)UINT16_MAX;
            }
            uint16_t take = (uint16_t)take32;
            for (uint16_t i = 0; i < take; i++) {
                resp->data[i] = m->rx.stream[m->rx_head];
                m->rx_head++;
                if (g_ipc_rx_capacity != 0u && m->rx_head >= g_ipc_rx_capacity) {
                    m->rx_head = 0u;
                }
                m->rx_count--;
            }
            resp->status = NETSTACK_IPC_OK;
            resp->sock_id = req->sock_id;
            resp->cap_generation = m->generation;
            resp->peer_addr = m->last_src_ip;
            resp->peer_port = m->last_src_port;
            resp->data_len = take;
            /* Advertise newly available receive capacity. */
            (void)tcp_advertise_window(req->sock_id,
                                       g_ipc_rx_capacity > m->rx_count
                                           ? (g_ipc_rx_capacity - m->rx_count)
                                           : 0u);
            break;
        }

        case NETSTACK_OP_SOCKET_CLOSE: {
            auth = authorize_socket(caller, req, NETSTACK_RIGHT_CLOSE, &m);
            if (auth != NETSTACK_IPC_OK) {
                g_ipc_close_denied++;
                resp->status = auth;
                break;
            }
            if (m->proto == NETSTACK_PROTO_UDP) {
                (void)socket_close(req->sock_id);
                reset_meta_slot(req->sock_id);
                g_ipc_close_ok++;
                resp->status = NETSTACK_IPC_OK;
                resp->sock_id = req->sock_id;
                break;
            }

            /* TCP: initiate graceful close without destroying protocol state. */
            int tcp_rc = tcp_close(req->sock_id);
            socket_t *s = socket_get(req->sock_id);
            if (tcp_rc != 0 && !(s && s->tcp_state == TCP_STATE_CLOSED)) {
                /* Graceful-close initiation failed (e.g. retransmission pool full).
                 * Do not report success or destroy the connection. */
                g_ipc_close_backpressure++;
                resp->status = NETSTACK_IPC_ERR_AGAIN;
                break;
            }

            s = socket_get(req->sock_id);
            if (!s || s->tcp_state == TCP_STATE_CLOSED) {
                /* Protocol already terminated (or never established): release slot now. */
                (void)socket_close(req->sock_id);
                reset_meta_slot(req->sock_id);
                g_ipc_close_ok++;
                resp->status = NETSTACK_IPC_OK;
                resp->sock_id = req->sock_id;
                break;
            }

            /* Defer slot release until TCP teardown completes. */
            s->tcp_app_closed = 1;
            m->closing = 1u;
            m->in_use = 0u;
            g_ipc_close_ok++;
            g_ipc_close_deferred++;
            resp->status = NETSTACK_IPC_OK;
            resp->sock_id = req->sock_id;
            break;
        }

        default:
            resp->status = NETSTACK_IPC_ERR_INVALID;
            break;
    }

    return resp->status;
}
