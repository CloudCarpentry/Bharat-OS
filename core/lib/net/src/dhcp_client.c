#include "net/dhcp_client.h"
#include "net/byteorder.h"
#include <string.h>

#define DHCP_OP_BOOTREQUEST 1u
#define DHCP_OP_BOOTREPLY   2u
#define DHCP_HTYPE_ETH      1u

#define DHCP_OPT_PAD            0u
#define DHCP_OPT_SUBNET_MASK    1u
#define DHCP_OPT_ROUTER         3u
#define DHCP_OPT_DNS_SERVER     6u
#define DHCP_OPT_REQUESTED_IP   50u
#define DHCP_OPT_LEASE_TIME     51u
#define DHCP_OPT_MSG_TYPE       53u
#define DHCP_OPT_SERVER_ID      54u
#define DHCP_OPT_PARAM_REQ      55u
#define DHCP_OPT_RENEWAL_T1     58u
#define DHCP_OPT_REBINDING_T2   59u
#define DHCP_OPT_END            255u

static uint32_t read_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) |
           ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) |
           ((uint32_t)p[3]);
}

static void write_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)((v >> 24) & 0xffu);
    p[1] = (uint8_t)((v >> 16) & 0xffu);
    p[2] = (uint8_t)((v >> 8) & 0xffu);
    p[3] = (uint8_t)(v & 0xffu);
}

static int dhcp_send_message(dhcp_client_t *c, uint8_t msg_type,
                             ipv4_addr_t req_ip, ipv4_addr_t server_ip,
                             uint8_t include_ciaddr) {
    if (!c || !c->ni || !c->tx_fn) {
        return -1;
    }

    uint8_t pkt[DHCP_MAX_PACKET_LEN];
    memset(pkt, 0, sizeof(pkt));

    pkt[0] = DHCP_OP_BOOTREQUEST;
    pkt[1] = DHCP_HTYPE_ETH;
    pkt[2] = MAC_ADDR_LEN;
    pkt[3] = 0u; /* hops */
    write_be32(pkt + 4, c->xid);
    pkt[10] = 0x80u; /* broadcast flag */

    if (include_ciaddr) {
        memcpy(pkt + 12, &c->ni->ip_addr.addr, 4);
    }
    memcpy(pkt + 28, c->ni->mac.addr, MAC_ADDR_LEN);

    /* RFC 2131 magic cookie */
    write_be32(pkt + 236, DHCP_MAGIC_COOKIE);

    uint16_t pos = 240u;
    pkt[pos++] = DHCP_OPT_MSG_TYPE;
    pkt[pos++] = 1u;
    pkt[pos++] = msg_type;

    if (msg_type == DHCP_MSG_REQUEST && req_ip.addr != 0u) {
        pkt[pos++] = DHCP_OPT_REQUESTED_IP;
        pkt[pos++] = 4u;
        memcpy(pkt + pos, &req_ip.addr, 4);
        pos += 4u;
    }

    if (msg_type == DHCP_MSG_REQUEST && server_ip.addr != 0u) {
        pkt[pos++] = DHCP_OPT_SERVER_ID;
        pkt[pos++] = 4u;
        memcpy(pkt + pos, &server_ip.addr, 4);
        pos += 4u;
    }

    pkt[pos++] = DHCP_OPT_PARAM_REQ;
    pkt[pos++] = 3u;
    pkt[pos++] = DHCP_OPT_SUBNET_MASK;
    pkt[pos++] = DHCP_OPT_ROUTER;
    pkt[pos++] = DHCP_OPT_DNS_SERVER;

    pkt[pos++] = DHCP_OPT_END;

    return c->tx_fn(pkt, pos, c->tx_ctx);
}

void dhcp_client_init(dhcp_client_t *c, netif_t *ni) {
    if (!c) {
        return;
    }
    memset(c, 0, sizeof(dhcp_client_t));
    c->ni = ni;
    c->state = DHCP_STATE_INIT;
    c->max_retries = DHCP_MAX_RETRIES;
}

void dhcp_client_set_tx(dhcp_client_t *c, dhcp_tx_fn_t tx_fn, void *ctx) {
    if (!c) {
        return;
    }
    c->tx_fn = tx_fn;
    c->tx_ctx = ctx;
}

void dhcp_client_set_rng(dhcp_client_t *c, dhcp_rng_fn_t rng_fn, void *ctx) {
    if (!c) {
        return;
    }
    c->rng_fn = rng_fn;
    c->rng_ctx = ctx;
}

int dhcp_client_start(dhcp_client_t *c) {
    if (!c || !c->ni || !c->tx_fn || !c->rng_fn) {
        return -1; /* Fail closed: require interface, TX callback, and XID RNG */
    }

    uint32_t xid = 0u;
    if (c->rng_fn(&xid, c->rng_ctx) != 0 || xid == 0u) {
        return -1;
    }

    c->xid = xid;
    c->offered_ip.addr = 0u;
    c->offered_mask.addr = 0u;
    c->offered_gw.addr = 0u;
    c->dns_server.addr = 0u;
    c->server_ip.addr = 0u;
    c->lease_time = 0u;
    c->t1 = 0u;
    c->t2 = 0u;
    c->retries = 0u;
    c->state = DHCP_STATE_SELECTING;
    c->state_enter_tick = c->ticks;
    c->next_retry_tick = c->ticks + DHCP_DEFAULT_RETRY_TICKS;

    ipv4_addr_t zero = {0};
    if (dhcp_send_message(c, DHCP_MSG_DISCOVER, zero, zero, 0u) != 0) {
        c->state = DHCP_STATE_INIT;
        return -1;
    }

    return 0;
}

void dhcp_client_stop(dhcp_client_t *c) {
    if (!c) {
        return;
    }
    c->state = DHCP_STATE_INIT;
    c->retries = 0u;
    c->xid = 0u;
}

void dhcp_client_tick(dhcp_client_t *c) {
    if (!c || c->state == DHCP_STATE_INIT) {
        return;
    }

    c->ticks++;

    if (c->state == DHCP_STATE_BOUND) {
        uint32_t elapsed = c->ticks - c->state_enter_tick;
        if (c->t1 > 0u && elapsed >= c->t1) {
            c->state = DHCP_STATE_RENEWING;
            c->retries = 0u;
            c->next_retry_tick = c->ticks + DHCP_DEFAULT_RETRY_TICKS;
            ipv4_addr_t zero = {0};
            (void)dhcp_send_message(c, DHCP_MSG_REQUEST, zero, c->server_ip, 1u);
        }
        return;
    }

    if (c->state == DHCP_STATE_RENEWING) {
        uint32_t elapsed = c->ticks - c->state_enter_tick;
        if (c->t2 > 0u && elapsed >= c->t2) {
            c->state = DHCP_STATE_REBINDING;
            c->retries = 0u;
            c->next_retry_tick = c->ticks + DHCP_DEFAULT_RETRY_TICKS;
            ipv4_addr_t zero = {0};
            (void)dhcp_send_message(c, DHCP_MSG_REQUEST, zero, zero, 1u);
            return;
        }
    }

    if (c->ticks < c->next_retry_tick) {
        return;
    }

    uint8_t limit = (c->max_retries > 0u) ? c->max_retries : DHCP_MAX_RETRIES;
    if (c->retries >= limit) {
        c->state = DHCP_STATE_INIT;
        return;
    }

    c->retries++;
    uint32_t backoff = DHCP_DEFAULT_RETRY_TICKS << (c->retries > 4u ? 4u : c->retries);
    c->next_retry_tick = c->ticks + backoff;

    ipv4_addr_t zero = {0};
    if (c->state == DHCP_STATE_SELECTING) {
        (void)dhcp_send_message(c, DHCP_MSG_DISCOVER, zero, zero, 0u);
    } else if (c->state == DHCP_STATE_REQUESTING) {
        (void)dhcp_send_message(c, DHCP_MSG_REQUEST, c->offered_ip, c->server_ip, 0u);
    } else if (c->state == DHCP_STATE_RENEWING) {
        (void)dhcp_send_message(c, DHCP_MSG_REQUEST, zero, c->server_ip, 1u);
    } else if (c->state == DHCP_STATE_REBINDING) {
        (void)dhcp_send_message(c, DHCP_MSG_REQUEST, zero, zero, 1u);
    }
}

int dhcp_client_input(dhcp_client_t *c, const uint8_t *pkt, uint16_t len) {
    if (!c || !c->ni || !pkt || len < DHCP_MIN_PACKET_LEN) {
        return -1;
    }
    if (c->state == DHCP_STATE_INIT) {
        return -1;
    }
    if (pkt[0] != DHCP_OP_BOOTREPLY || pkt[1] != DHCP_HTYPE_ETH || pkt[2] != MAC_ADDR_LEN) {
        return -1;
    }
    if (read_be32(pkt + 4) != c->xid) {
        return -1;
    }
    if (memcmp(pkt + 28, c->ni->mac.addr, MAC_ADDR_LEN) != 0) {
        return -1;
    }
    if (read_be32(pkt + 236) != DHCP_MAGIC_COOKIE) {
        return -1;
    }

    uint8_t msg_type = 0u;
    ipv4_addr_t mask = {0};
    ipv4_addr_t gw = {0};
    ipv4_addr_t dns = {0};
    ipv4_addr_t server_id = {0};
    uint32_t lease = 0u;
    uint32_t t1 = 0u;
    uint32_t t2 = 0u;
    int saw_end = 0;

    uint16_t pos = 240u;
    while (pos < len) {
        uint8_t opt = pkt[pos++];
        if (opt == DHCP_OPT_PAD) {
            continue;
        }
        if (opt == DHCP_OPT_END) {
            saw_end = 1;
            break;
        }
        if (pos >= len) {
            return -1; /* Truncated option length byte */
        }
        uint8_t opt_len = pkt[pos++];
        if (opt_len > (uint16_t)(len - pos)) {
            return -1; /* Option extends past end of packet */
        }

        const uint8_t *val = pkt + pos;
        switch (opt) {
            case DHCP_OPT_MSG_TYPE:
                if (opt_len != 1u) return -1;
                msg_type = val[0];
                break;
            case DHCP_OPT_SUBNET_MASK:
                if (opt_len != 4u) return -1;
                memcpy(&mask.addr, val, 4);
                break;
            case DHCP_OPT_ROUTER:
                if (opt_len < 4u || (opt_len % 4u) != 0u) return -1;
                memcpy(&gw.addr, val, 4);
                break;
            case DHCP_OPT_DNS_SERVER:
                if (opt_len < 4u || (opt_len % 4u) != 0u) return -1;
                memcpy(&dns.addr, val, 4);
                break;
            case DHCP_OPT_LEASE_TIME:
                if (opt_len != 4u) return -1;
                lease = read_be32(val);
                break;
            case DHCP_OPT_SERVER_ID:
                if (opt_len != 4u) return -1;
                memcpy(&server_id.addr, val, 4);
                break;
            case DHCP_OPT_RENEWAL_T1:
                if (opt_len != 4u) return -1;
                t1 = read_be32(val);
                break;
            case DHCP_OPT_REBINDING_T2:
                if (opt_len != 4u) return -1;
                t2 = read_be32(val);
                break;
            default:
                break;
        }
        pos = (uint16_t)(pos + opt_len);
    }

    if (!saw_end || msg_type == 0u) {
        return -1;
    }

    ipv4_addr_t yiaddr;
    memcpy(&yiaddr.addr, pkt + 16, 4);

    if (c->state == DHCP_STATE_SELECTING && msg_type == DHCP_MSG_OFFER) {
        if (yiaddr.addr == 0u || server_id.addr == 0u) {
            return -1;
        }
        c->offered_ip = yiaddr;
        c->offered_mask = mask;
        c->offered_gw = gw;
        c->dns_server = dns;
        c->server_ip = server_id;
        c->retries = 0u;
        c->state = DHCP_STATE_REQUESTING;
        c->next_retry_tick = c->ticks + DHCP_DEFAULT_RETRY_TICKS;
        return dhcp_send_message(c, DHCP_MSG_REQUEST, yiaddr, server_id, 0u);
    }

    if ((c->state == DHCP_STATE_REQUESTING ||
         c->state == DHCP_STATE_RENEWING ||
         c->state == DHCP_STATE_REBINDING)) {
        if (msg_type == DHCP_MSG_NAK) {
            c->state = DHCP_STATE_INIT;
            c->offered_ip.addr = 0u;
            c->server_ip.addr = 0u;
            return 0;
        }
        if (msg_type == DHCP_MSG_ACK) {
            if (yiaddr.addr == 0u) {
                return -1;
            }
            c->offered_ip = yiaddr;
            if (mask.addr != 0u) c->offered_mask = mask;
            if (gw.addr != 0u) c->offered_gw = gw;
            if (dns.addr != 0u) c->dns_server = dns;
            if (server_id.addr != 0u) c->server_ip = server_id;
            c->lease_time = lease;
            c->t1 = (t1 > 0u) ? t1 : (lease / 2u);
            c->t2 = (t2 > 0u) ? t2 : ((lease / 8u) * 7u);
            c->state_enter_tick = c->ticks;
            c->retries = 0u;
            c->state = DHCP_STATE_BOUND;
            netif_set_ip(c->ni, c->offered_ip, c->offered_mask, c->offered_gw);
            return 0;
        }
    }

    return -1;
}
