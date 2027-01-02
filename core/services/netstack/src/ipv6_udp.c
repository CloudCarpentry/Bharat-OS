#include "ipv6_udp.h"
#include "checksum.h"
#include <bharat/runtime/freestanding_string.h>

static ipv6_udp_table_t g_default_udp_table;
static int g_default_udp_ready = 0;

int ipv6_udp_table_init(ipv6_udp_table_t *t, const ipv6_udp_config_t *cfg) {
    if (!t) return IPV6_ERR_INVALID;
    memset(t, 0, sizeof(*t));
    uint32_t me = cfg && cfg->max_endpoints ? cfg->max_endpoints : IPV6_UDP_MAX_ENDPOINTS;
    uint32_t qd = cfg && cfg->queue_depth ? cfg->queue_depth : IPV6_UDP_QUEUE_DEPTH;
    uint32_t ps = cfg && cfg->pool_size ? cfg->pool_size : IPV6_UDP_POOL_SIZE;
    if (me > IPV6_UDP_MAX_ENDPOINTS || qd > IPV6_UDP_QUEUE_DEPTH ||
        ps > IPV6_UDP_POOL_SIZE) {
        return IPV6_ERR_LIMIT;
    }
    t->max_endpoints = me;
    t->queue_depth = qd;
    t->pool_size = ps;
    return IPV6_OK;
}

void ipv6_udp_table_reset(ipv6_udp_table_t *t) {
    if (!t) return;
    (void)ipv6_udp_table_init(t, NULL);
}

int ipv6_udp_table_endpoint_count(const ipv6_udp_table_t *t) {
    if (!t) return 0;
    uint32_t n = 0;
    for (uint32_t i = 0; i < IPV6_UDP_MAX_ENDPOINTS; i++) {
        if (t->endpoints[i].in_use) n++;
    }
    return (int)n;
}

int ipv6_udp_table_pool_used(const ipv6_udp_table_t *t) {
    if (!t) return 0;
    uint32_t n = 0;
    for (uint32_t i = 0; i < IPV6_UDP_POOL_SIZE; i++) {
        if (t->pool[i].in_use) n++;
    }
    return (int)n;
}

uint32_t ipv6_udp_table_rx_drops(const ipv6_udp_table_t *t) {
    if (!t) return 0u;
    uint32_t drops = 0u;
    for (uint32_t i = 0; i < IPV6_UDP_MAX_ENDPOINTS; i++) {
        if (t->endpoints[i].in_use) drops += t->endpoints[i].rx_dropped;
    }
    return drops;
}

int ipv6_udp_table_queue_count(const ipv6_udp_table_t *t, int endpoint) {
    if (!t || endpoint < 0 || endpoint >= (int)IPV6_UDP_MAX_ENDPOINTS) {
        return IPV6_ERR_INVALID;
    }
    const ipv6_udp_endpoint_t *ep = &t->endpoints[endpoint];
    if (!ep->in_use) return IPV6_ERR_NOTFOUND;
    return (int)ep->q_count;
}

int ipv6_udp_table_bind(ipv6_udp_table_t *t, const ipv6_addr_t *local_addr,
                        uint16_t local_port, uint32_t if_scope) {
    if (!t || local_port == 0u) return IPV6_ERR_INVALID;
    ipv6_addr_t addr = IPV6_ADDR_UNSPECIFIED;
    if (local_addr) {
        if (ipv6_addr_is_multicast(local_addr)) return IPV6_ERR_ADDR;
        addr = *local_addr;
    }
    int count = ipv6_udp_table_endpoint_count(t);
    if (count < 0 || (uint32_t)count >= t->max_endpoints) return IPV6_ERR_LIMIT;
    for (uint32_t i = 0; i < IPV6_UDP_MAX_ENDPOINTS; i++) {
        const ipv6_udp_endpoint_t *ep = &t->endpoints[i];
        if (!ep->in_use || ep->local_port != local_port) continue;
        int scope_overlap = (ep->if_scope == 0u || if_scope == 0u ||
                             ep->if_scope == if_scope);
        if (!scope_overlap) continue;
        int addr_overlap = ipv6_addr_is_unspecified(&addr) ||
                           ipv6_addr_is_unspecified(&ep->local_addr) ||
                           ipv6_addr_equal(&addr, &ep->local_addr);
        if (addr_overlap) return IPV6_ERR_INUSE;
    }
    int free_idx = -1;
    for (uint32_t i = 0; i < IPV6_UDP_MAX_ENDPOINTS; i++) {
        if (!t->endpoints[i].in_use) { free_idx = (int)i; break; }
    }
    if (free_idx < 0) return IPV6_ERR_NOSPACE;
    ipv6_udp_endpoint_t *ep = &t->endpoints[free_idx];
    memset(ep, 0, sizeof(*ep));
    ep->in_use = 1u;
    ep->local_addr = addr;
    ep->local_port = local_port;
    ep->if_scope = if_scope;
    return free_idx;
}

int ipv6_udp_table_unbind(ipv6_udp_table_t *t, int endpoint) {
    if (!t || endpoint < 0 || endpoint >= (int)IPV6_UDP_MAX_ENDPOINTS) {
        return IPV6_ERR_INVALID;
    }
    ipv6_udp_endpoint_t *ep = &t->endpoints[endpoint];
    if (!ep->in_use) return IPV6_ERR_NOTFOUND;
    while (ep->q_count > 0u) {
        uint16_t slot = ep->q_slots[ep->q_head];
        if (slot < IPV6_UDP_POOL_SIZE) {
            memset(&t->pool[slot], 0, sizeof(t->pool[slot]));
        }
        ep->q_head = (uint16_t)((ep->q_head + 1u) % t->queue_depth);
        ep->q_count--;
    }
    memset(ep, 0, sizeof(*ep));
    return IPV6_OK;
}

int ipv6_udp_table_lookup(const ipv6_udp_table_t *t, const ipv6_addr_t *dst,
                          uint16_t port, uint32_t if_scope) {
    if (!t || !dst || port == 0u) return IPV6_ERR_INVALID;
    int wildcard_idx = -1;
    for (uint32_t i = 0; i < IPV6_UDP_MAX_ENDPOINTS; i++) {
        const ipv6_udp_endpoint_t *ep = &t->endpoints[i];
        if (!ep->in_use || ep->local_port != port) continue;
        if (ep->if_scope != 0u) {
            if (if_scope == 0u || ep->if_scope != if_scope) continue;
        }
        if (ipv6_addr_is_unspecified(&ep->local_addr)) {
            if (wildcard_idx < 0) wildcard_idx = (int)i;
            continue;
        }
        if (ipv6_addr_equal(&ep->local_addr, dst)) return (int)i;
    }
    return (wildcard_idx >= 0) ? wildcard_idx : IPV6_ERR_NOTFOUND;
}

int ipv6_udp_build_datagram(netbuf_t *nb, const ipv6_addr_t *src,
                            const ipv6_addr_t *dst, uint16_t src_port,
                            uint16_t dst_port, const uint8_t *payload,
                            uint16_t len) {
    if (!nb || !src || !dst) return IPV6_ERR_INVALID;
    if (len > IPV6_UDP_MAX_PAYLOAD) return IPV6_ERR_TOO_LARGE;
    if (len > 0u && !payload) return IPV6_ERR_INVALID;
    if (ipv6_addr_is_unspecified(src) || ipv6_addr_is_multicast(src) ||
        ipv6_addr_is_unspecified(dst)) {
        return IPV6_ERR_ADDR;
    }
    if (src_port == 0u || dst_port == 0u) return IPV6_ERR_INVALID;
    netbuf_init(nb);
    if (len > 0u) {
        uint8_t *p = netbuf_put(nb, len);
        if (!p) return IPV6_ERR_NOSPACE;
        memcpy(p, payload, len);
    }
    udphdr_t *uh = (udphdr_t *)netbuf_push(nb, (uint16_t)sizeof(udphdr_t));
    if (!uh) return IPV6_ERR_NOSPACE;
    uint16_t udp_len = (uint16_t)(sizeof(udphdr_t) + len);
    uh->source = bnet_htons(src_port);
    uh->dest = bnet_htons(dst_port);
    uh->len = bnet_htons(udp_len);
    uh->check = 0;
    uh->check = net_csum_udp_ipv6(uh, udp_len, src->bytes, dst->bytes);
    return IPV6_OK;
}

int ipv6_udp_send(const ipv6_addr_t *src, const ipv6_addr_t *dst,
                  uint16_t src_port, uint16_t dst_port,
                  const uint8_t *payload, uint16_t len,
                  ipv6_udp_tx_fn tx, void *ctx) {
    netbuf_t nb;
    int rc = ipv6_udp_build_datagram(&nb, src, dst, src_port, dst_port,
                                     payload, len);
    if (rc != IPV6_OK) return rc;
    if (tx) return tx(&nb, src, dst, ctx);
    return ipv6_tx(&nb, dst, IPV6_NH_UDP);
}

int ipv6_udp_table_rx(ipv6_udp_table_t *t, netbuf_t *nb,
                      const ipv6_addr_t *src, const ipv6_addr_t *dst,
                      uint32_t if_scope) {
    if (!t || !nb || !src || !dst) return IPV6_ERR_INVALID;
    uint16_t total = netbuf_len(nb);
    if (total < (uint16_t)sizeof(udphdr_t)) return IPV6_ERR_TRUNCATED;
    udphdr_t *uh = (udphdr_t *)netbuf_data(nb);
    if (!uh) return IPV6_ERR_INVALID;
    uint16_t udp_len = bnet_ntohs(uh->len);
    if (udp_len < (uint16_t)sizeof(udphdr_t)) return IPV6_ERR_INVALID;
    if (udp_len > total) return IPV6_ERR_TRUNCATED;
    if ((uint16_t)(udp_len - (uint16_t)sizeof(udphdr_t)) > IPV6_UDP_MAX_PAYLOAD) {
        return IPV6_ERR_TOO_LARGE;
    }
    uint16_t orig_check = uh->check;
    if (orig_check == 0u) return IPV6_ERR_CHECKSUM;
    uh->check = 0;
    uint16_t calc = net_csum_udp_ipv6(uh, udp_len, src->bytes, dst->bytes);
    uh->check = orig_check;
    if (calc != orig_check) return IPV6_ERR_CHECKSUM;

    uint16_t src_port = bnet_ntohs(uh->source);
    uint16_t dst_port = bnet_ntohs(uh->dest);
    int ep_idx = ipv6_udp_table_lookup(t, dst, dst_port, if_scope);
    if (ep_idx < 0 || ep_idx >= (int)IPV6_UDP_MAX_ENDPOINTS) {
        /* Attribute a missing-port drop to the first endpoint is not useful;
         * callers can observe the explicit NOTFOUND result. */
        return IPV6_ERR_NOTFOUND;
    }
    ipv6_udp_endpoint_t *ep = &t->endpoints[ep_idx];
    if (ep->q_count >= t->queue_depth) {
        ep->rx_dropped++;
        return IPV6_ERR_QUEUE_FULL;
    }
    int slot = -1;
    for (uint32_t i = 0; i < IPV6_UDP_POOL_SIZE; i++) {
        if (!t->pool[i].in_use) { slot = (int)i; break; }
    }
    if (slot < 0) {
        ep->rx_dropped++;
        return IPV6_ERR_QUEUE_FULL;
    }
    ipv6_udp_datagram_t *dg = &t->pool[slot];
    memset(dg, 0, sizeof(*dg));
    dg->in_use = 1u;
    uint16_t payload_len = (uint16_t)(udp_len - (uint16_t)sizeof(udphdr_t));
    dg->len = payload_len;
    dg->src_port = src_port;
    dg->dst_port = dst_port;
    dg->src_addr = *src;
    dg->dst_addr = *dst;
    if (payload_len > 0u) {
        const uint8_t *payload = netbuf_data(nb) + sizeof(udphdr_t);
        memcpy(dg->data, payload, payload_len);
    }
    ep->q_slots[ep->q_tail] = (uint16_t)slot;
    ep->q_tail = (uint16_t)((ep->q_tail + 1u) % t->queue_depth);
    ep->q_count++;
    ep->rx_delivered++;
    return IPV6_OK;
}

int ipv6_udp_table_recv(ipv6_udp_table_t *t, int endpoint, uint8_t *buf,
                        uint16_t cap, ipv6_udp_rx_info_t *info) {
    if (!t || endpoint < 0 || endpoint >= (int)IPV6_UDP_MAX_ENDPOINTS) {
        return IPV6_ERR_INVALID;
    }
    if (cap > 0u && !buf) return IPV6_ERR_INVALID;
    ipv6_udp_endpoint_t *ep = &t->endpoints[endpoint];
    if (!ep->in_use) return IPV6_ERR_INVALID;
    if (ep->q_count == 0u) return IPV6_ERR_AGAIN;
    uint16_t slot = ep->q_slots[ep->q_head];
    if (slot >= IPV6_UDP_POOL_SIZE) return IPV6_ERR_INVALID;
    ipv6_udp_datagram_t *dg = &t->pool[slot];
    if (!dg->in_use) return IPV6_ERR_INVALID;
    uint16_t copied = (dg->len < cap) ? dg->len : cap;
    if (copied > 0u) memcpy(buf, dg->data, copied);
    if (info) {
        memset(info, 0, sizeof(*info));
        info->src_addr = dg->src_addr;
        info->dst_addr = dg->dst_addr;
        info->src_port = dg->src_port;
        info->dst_port = dg->dst_port;
        info->len = dg->len;
        info->copied = copied;
        info->truncated = (copied < dg->len) ? 1u : 0u;
    }
    memset(dg, 0, sizeof(*dg));
    ep->q_head = (uint16_t)((ep->q_head + 1u) % t->queue_depth);
    ep->q_count--;
    return IPV6_OK;
}

ipv6_udp_table_t *ipv6_udp_default_table(void) {
    if (!g_default_udp_ready) {
        (void)ipv6_udp_table_init(&g_default_udp_table, NULL);
        g_default_udp_ready = 1;
    }
    return &g_default_udp_table;
}

void ipv6_udp_reset(void) {
    (void)ipv6_udp_table_init(&g_default_udp_table, NULL);
    g_default_udp_ready = 1;
}

int ipv6_udp_bind(const ipv6_addr_t *local_addr, uint16_t local_port,
                  uint32_t if_scope) {
    return ipv6_udp_table_bind(ipv6_udp_default_table(), local_addr,
                               local_port, if_scope);
}

int ipv6_udp_unbind(int endpoint) {
    return ipv6_udp_table_unbind(ipv6_udp_default_table(), endpoint);
}

int ipv6_udp_lookup(const ipv6_addr_t *dst, uint16_t port, uint32_t if_scope) {
    return ipv6_udp_table_lookup(ipv6_udp_default_table(), dst, port, if_scope);
}

int ipv6_udp_rx(netbuf_t *nb, const ipv6_addr_t *src,
                const ipv6_addr_t *dst) {
    return ipv6_udp_table_rx(ipv6_udp_default_table(), nb, src, dst, 0u);
}

int ipv6_udp_recv(int endpoint, uint8_t *buf, uint16_t cap,
                  ipv6_udp_rx_info_t *info) {
    return ipv6_udp_table_recv(ipv6_udp_default_table(), endpoint, buf, cap, info);
}
