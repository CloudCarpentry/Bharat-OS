#include "netstack_ipc.h"
#include "socket_table.h"
#include "tcp.h"
#include "udp.h"
#include <bharat/runtime/freestanding_string.h>

typedef struct {
    uint8_t  in_use;
    uint8_t  proto;
    uint16_t rx_head;
    uint16_t rx_tail;
    uint16_t rx_count;
    uint32_t owner_id;
    uint32_t generation;
    uint32_t last_src_ip;
    uint16_t last_src_port;
    uint8_t  rx_buf[NETSTACK_IPC_RX_CAP];
} ipc_sock_meta_t;

static ipc_sock_meta_t g_ipc_meta[MAX_SOCKETS];
static uint32_t g_next_gen = 1u;

static uint32_t alloc_generation(void) {
    uint32_t g = g_next_gen++;
    if (g_next_gen == 0u) {
        g_next_gen = 1u;
    }
    return g;
}

static void ipc_rx_callback(int sock_id, uint32_t src_ip, uint16_t src_port,
                            const uint8_t *data, uint16_t len) {
    if (sock_id < 0 || sock_id >= MAX_SOCKETS || !data || len == 0u) {
        return;
    }
    ipc_sock_meta_t *m = &g_ipc_meta[sock_id];
    if (!m->in_use) {
        return;
    }
    m->last_src_ip = src_ip;
    m->last_src_port = src_port;

    for (uint16_t i = 0; i < len; i++) {
        if (m->rx_count >= NETSTACK_IPC_RX_CAP) {
            break; /* Bounded drop on full RX buffer */
        }
        m->rx_buf[m->rx_tail] = data[i];
        m->rx_tail = (uint16_t)((m->rx_tail + 1u) % NETSTACK_IPC_RX_CAP);
        m->rx_count++;
    }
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
    if (m->owner_id != caller->caller_id) {
        return NETSTACK_IPC_ERR_DENIED;
    }
    if (req->cap_generation == 0u || m->generation != req->cap_generation) {
        return NETSTACK_IPC_ERR_DENIED;
    }
    *out_meta = m;
    return NETSTACK_IPC_OK;
}

void netstack_ipc_init(void) {
    memset(g_ipc_meta, 0, sizeof(g_ipc_meta));
    g_next_gen = 1u;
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
            (void)socket_set_rx_callback(sid, ipc_rx_callback);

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
            (void)socket_set_rx_callback(child_id, ipc_rx_callback);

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
            if (tcp_connect(req->sock_id, req->addr, req->port) != 0) {
                resp->status = NETSTACK_IPC_ERR_STATE;
                break;
            }
            resp->status = NETSTACK_IPC_OK;
            resp->sock_id = req->sock_id;
            resp->cap_generation = m->generation;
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
            int rc = -1;
            if (m->proto == NETSTACK_PROTO_UDP) {
                rc = udp_tx(req->sock_id, req->addr, req->port, req->data, req->data_len);
            } else if (m->proto == NETSTACK_PROTO_TCP) {
                rc = tcp_tx(req->sock_id, req->addr, req->port, req->data, req->data_len);
            }
            resp->status = (rc == 0) ? NETSTACK_IPC_OK : NETSTACK_IPC_ERR_STATE;
            resp->sock_id = req->sock_id;
            resp->data_len = (rc == 0) ? req->data_len : 0u;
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
            if (m->rx_count == 0u) {
                resp->status = NETSTACK_IPC_ERR_AGAIN;
                break;
            }
            uint16_t take = (m->rx_count < max_out) ? m->rx_count : max_out;
            for (uint16_t i = 0; i < take; i++) {
                resp->data[i] = m->rx_buf[m->rx_head];
                m->rx_head = (uint16_t)((m->rx_head + 1u) % NETSTACK_IPC_RX_CAP);
                m->rx_count--;
            }
            resp->status = NETSTACK_IPC_OK;
            resp->sock_id = req->sock_id;
            resp->peer_addr = m->last_src_ip;
            resp->peer_port = m->last_src_port;
            resp->data_len = take;
            break;
        }

        case NETSTACK_OP_SOCKET_CLOSE: {
            auth = authorize_socket(caller, req, NETSTACK_RIGHT_CLOSE, &m);
            if (auth != NETSTACK_IPC_OK) {
                resp->status = auth;
                break;
            }
            if (m->proto == NETSTACK_PROTO_TCP) {
                (void)tcp_close(req->sock_id);
            }
            (void)socket_close(req->sock_id);
            reset_meta_slot(req->sock_id);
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
