#include "ipv6_route.h"
#include <bharat/runtime/freestanding_string.h>

static ipv6_route_table_t g_default_route_table;
static int g_default_route_ready = 0;

static int is_expired(uint64_t expiry_ms, uint64_t now_ms) {
    return expiry_ms != 0u && now_ms >= expiry_ms;
}

static int prefix_match(const ipv6_addr_t *addr, const ipv6_addr_t *prefix,
                        uint8_t prefix_len) {
    if (prefix_len > 128u) return 0;
    size_t full = (size_t)(prefix_len / 8u);
    uint8_t rem = (uint8_t)(prefix_len % 8u);
    if (memcmp(addr->bytes, prefix->bytes, full) != 0) return 0;
    if (rem != 0u) {
        uint8_t mask = (uint8_t)(0xFFu << (8u - rem));
        if ((addr->bytes[full] & mask) != (prefix->bytes[full] & mask)) {
            return 0;
        }
    }
    return 1;
}

static void prefix_canonicalize(ipv6_addr_t *prefix, uint8_t prefix_len) {
    size_t full = (size_t)(prefix_len / 8u);
    uint8_t rem = (uint8_t)(prefix_len % 8u);
    if (full < 16u) {
        if (rem != 0u) {
            uint8_t mask = (uint8_t)(0xFFu << (8u - rem));
            prefix->bytes[full] &= mask;
            full++;
        }
        for (size_t i = full; i < 16u; i++) prefix->bytes[i] = 0u;
    } else if (full == 16u) {
        /* all bytes retained */
    }
}

static int iface_index(const ipv6_route_table_t *t, uint32_t if_id) {
    if (!t || if_id == 0u) return -1;
    for (uint32_t i = 0; i < IPV6_ROUTE_MAX_INTERFACES; i++) {
        if (t->interfaces[i].in_use && t->interfaces[i].if_id == if_id) {
            return (int)i;
        }
    }
    return -1;
}

static int iface_active(const ipv6_route_table_t *t, uint32_t if_id) {
    int idx = iface_index(t, if_id);
    return idx >= 0 && t->interfaces[idx].up != 0u;
}

int ipv6_route_table_init(ipv6_route_table_t *t, const ipv6_route_config_t *cfg) {
    if (!t) return IPV6_ERR_INVALID;
    memset(t, 0, sizeof(*t));
    uint32_t mi = cfg && cfg->max_interfaces ? cfg->max_interfaces : IPV6_ROUTE_MAX_INTERFACES;
    uint32_t ma = cfg && cfg->max_addresses ? cfg->max_addresses : IPV6_ROUTE_MAX_ADDRESSES;
    uint32_t mr = cfg && cfg->max_routes ? cfg->max_routes : IPV6_ROUTE_MAX_ROUTES;
    uint32_t mn = cfg && cfg->max_neighbors ? cfg->max_neighbors : IPV6_ROUTE_MAX_NEIGHBORS;
    if (mi > IPV6_ROUTE_MAX_INTERFACES || ma > IPV6_ROUTE_MAX_ADDRESSES ||
        mr > IPV6_ROUTE_MAX_ROUTES || mn > IPV6_ROUTE_MAX_NEIGHBORS) {
        return IPV6_ERR_LIMIT;
    }
    t->max_interfaces = mi;
    t->max_addresses = ma;
    t->max_routes = mr;
    t->max_neighbors = mn;
    t->next_if_id = 1u;
    return IPV6_OK;
}

void ipv6_route_table_reset(ipv6_route_table_t *t) {
    if (!t) return;
    (void)ipv6_route_table_init(t, NULL);
}

ipv6_route_table_t *ipv6_route_default_table(void) {
    if (!g_default_route_ready) {
        (void)ipv6_route_table_init(&g_default_route_table, NULL);
        g_default_route_ready = 1;
    }
    return &g_default_route_table;
}

void ipv6_route_default_reset(void) {
    (void)ipv6_route_table_init(&g_default_route_table, NULL);
    g_default_route_ready = 1;
}

int ipv6_route_iface_count(const ipv6_route_table_t *t) {
    if (!t) return 0;
    uint32_t n = 0;
    for (uint32_t i = 0; i < IPV6_ROUTE_MAX_INTERFACES; i++) {
        if (t->interfaces[i].in_use) n++;
    }
    return (int)n;
}

int ipv6_route_iface_add(ipv6_route_table_t *t, const uint8_t mac[6],
                         uint32_t mtu, uint32_t *if_id_out) {
    if (!t) return IPV6_ERR_INVALID;
    if ((uint32_t)ipv6_route_iface_count(t) >= t->max_interfaces) {
        return IPV6_ERR_LIMIT;
    }
    uint32_t m = mtu ? mtu : IPV6_ROUTE_DEFAULT_MTU;
    if (m < IPV6_MIN_MTU) return IPV6_ERR_INVALID;
    int free_idx = -1;
    for (uint32_t i = 0; i < IPV6_ROUTE_MAX_INTERFACES; i++) {
        if (!t->interfaces[i].in_use) { free_idx = (int)i; break; }
    }
    if (free_idx < 0) return IPV6_ERR_NOSPACE;
    ipv6_route_iface_t *iface = &t->interfaces[free_idx];
    memset(iface, 0, sizeof(*iface));
    iface->in_use = 1u;
    iface->if_id = t->next_if_id++;
    if (iface->if_id == 0u) iface->if_id = t->next_if_id++;
    if (mac) memcpy(iface->mac, mac, 6u);
    iface->mtu = m;
    iface->up = 1u;
    if (if_id_out) *if_id_out = iface->if_id;
    return IPV6_OK;
}

static void clear_iface_state(ipv6_route_table_t *t, uint32_t if_id) {
    for (uint32_t i = 0; i < IPV6_ROUTE_MAX_ADDRESSES; i++) {
        if (t->addresses[i].valid && t->addresses[i].if_id == if_id) {
            memset(&t->addresses[i], 0, sizeof(t->addresses[i]));
        }
    }
    for (uint32_t i = 0; i < IPV6_ROUTE_MAX_ROUTES; i++) {
        if (t->routes[i].valid && t->routes[i].if_id == if_id) {
            memset(&t->routes[i], 0, sizeof(t->routes[i]));
        }
    }
    for (uint32_t i = 0; i < IPV6_ROUTE_MAX_NEIGHBORS; i++) {
        if (t->neighbors[i].valid && t->neighbors[i].if_id == if_id) {
            memset(&t->neighbors[i], 0, sizeof(t->neighbors[i]));
        }
    }
}

int ipv6_route_iface_remove(ipv6_route_table_t *t, uint32_t if_id) {
    int idx = iface_index(t, if_id);
    if (idx < 0) return IPV6_ERR_NOTFOUND;
    clear_iface_state(t, if_id);
    memset(&t->interfaces[idx], 0, sizeof(t->interfaces[idx]));
    return IPV6_OK;
}

int ipv6_route_iface_set_up(ipv6_route_table_t *t, uint32_t if_id, int up) {
    int idx = iface_index(t, if_id);
    if (idx < 0) return IPV6_ERR_NOTFOUND;
    t->interfaces[idx].up = up ? 1u : 0u;
    return IPV6_OK;
}

int ipv6_route_iface_get_mtu(const ipv6_route_table_t *t, uint32_t if_id,
                             uint32_t *mtu_out) {
    int idx = iface_index(t, if_id);
    if (idx < 0) return IPV6_ERR_NOTFOUND;
    if (mtu_out) *mtu_out = t->interfaces[idx].mtu;
    return IPV6_OK;
}

int ipv6_route_iface_set_mtu(ipv6_route_table_t *t, uint32_t if_id,
                             uint32_t mtu) {
    if (mtu < IPV6_MIN_MTU) return IPV6_ERR_INVALID;
    int idx = iface_index(t, if_id);
    if (idx < 0) return IPV6_ERR_NOTFOUND;
    t->interfaces[idx].mtu = mtu;
    return IPV6_OK;
}

int ipv6_route_addr_count(const ipv6_route_table_t *t) {
    if (!t) return 0;
    uint32_t n = 0;
    for (uint32_t i = 0; i < IPV6_ROUTE_MAX_ADDRESSES; i++) {
        if (t->addresses[i].valid) n++;
    }
    return (int)n;
}

int ipv6_route_addr_add(ipv6_route_table_t *t, uint32_t if_id,
                        const ipv6_addr_t *addr, uint8_t prefix_len,
                        uint64_t expiry_ms) {
    if (!t || !addr || prefix_len > 128u) return IPV6_ERR_INVALID;
    if (iface_index(t, if_id) < 0) return IPV6_ERR_IFACE;
    if (ipv6_addr_is_multicast(addr) || ipv6_addr_is_unspecified(addr)) {
        return IPV6_ERR_ADDR;
    }
    for (uint32_t i = 0; i < IPV6_ROUTE_MAX_ADDRESSES; i++) {
        ipv6_route_addr_t *a = &t->addresses[i];
        if (a->valid && a->if_id == if_id && a->prefix_len == prefix_len &&
            ipv6_addr_equal(&a->addr, addr)) {
            a->expiry_ms = expiry_ms;
            return IPV6_OK;
        }
    }
    if ((uint32_t)ipv6_route_addr_count(t) >= t->max_addresses) {
        return IPV6_ERR_LIMIT;
    }
    int free_idx = -1;
    for (uint32_t i = 0; i < IPV6_ROUTE_MAX_ADDRESSES; i++) {
        if (!t->addresses[i].valid) { free_idx = (int)i; break; }
    }
    if (free_idx < 0) return IPV6_ERR_NOSPACE;
    ipv6_route_addr_t *a = &t->addresses[free_idx];
    memset(a, 0, sizeof(*a));
    a->valid = 1u;
    a->if_id = if_id;
    a->addr = *addr;
    a->prefix_len = prefix_len;
    a->expiry_ms = expiry_ms;
    return IPV6_OK;
}

int ipv6_route_addr_remove(ipv6_route_table_t *t, uint32_t if_id,
                           const ipv6_addr_t *addr, uint8_t prefix_len) {
    if (!t || !addr) return IPV6_ERR_INVALID;
    for (uint32_t i = 0; i < IPV6_ROUTE_MAX_ADDRESSES; i++) {
        ipv6_route_addr_t *a = &t->addresses[i];
        if (a->valid && a->if_id == if_id && a->prefix_len == prefix_len &&
            ipv6_addr_equal(&a->addr, addr)) {
            memset(a, 0, sizeof(*a));
            return IPV6_OK;
        }
    }
    return IPV6_ERR_NOTFOUND;
}

int ipv6_route_addr_is_local(const ipv6_route_table_t *t, const ipv6_addr_t *addr,
                             uint64_t now_ms, uint32_t *if_id_out) {
    if (!t || !addr) return IPV6_ERR_INVALID;
    if (ipv6_addr_is_loopback(addr)) {
        if (if_id_out) *if_id_out = 0u;
        return IPV6_OK;
    }
    for (uint32_t i = 0; i < IPV6_ROUTE_MAX_ADDRESSES; i++) {
        const ipv6_route_addr_t *a = &t->addresses[i];
        if (!a->valid || is_expired(a->expiry_ms, now_ms)) {
            continue;
        }
        if (ipv6_addr_equal(&a->addr, addr)) {
            if (if_id_out) *if_id_out = a->if_id;
            return IPV6_OK;
        }
    }
    return IPV6_ERR_NOTFOUND;
}

int ipv6_route_count(const ipv6_route_table_t *t) {
    if (!t) return 0;
    uint32_t n = 0;
    for (uint32_t i = 0; i < IPV6_ROUTE_MAX_ROUTES; i++) {
        if (t->routes[i].valid) n++;
    }
    return (int)n;
}

int ipv6_route_add(ipv6_route_table_t *t, uint32_t if_id,
                   const ipv6_addr_t *prefix, uint8_t prefix_len,
                   const ipv6_addr_t *next_hop, uint32_t metric,
                   uint64_t expiry_ms) {
    if (!t || !prefix || prefix_len > 128u) return IPV6_ERR_INVALID;
    if (iface_index(t, if_id) < 0) return IPV6_ERR_IFACE;
    if (ipv6_addr_is_multicast(prefix)) return IPV6_ERR_ADDR;
    if (next_hop && ipv6_addr_is_multicast(next_hop)) return IPV6_ERR_ADDR;
    ipv6_addr_t canonical = *prefix;
    prefix_canonicalize(&canonical, prefix_len);
    ipv6_addr_t nh = IPV6_ADDR_UNSPECIFIED;
    if (next_hop && !ipv6_addr_is_unspecified(next_hop)) nh = *next_hop;

    for (uint32_t i = 0; i < IPV6_ROUTE_MAX_ROUTES; i++) {
        ipv6_route_entry_t *r = &t->routes[i];
        if (r->valid && r->if_id == if_id && r->prefix_len == prefix_len &&
            ipv6_addr_equal(&r->prefix, &canonical)) {
            r->next_hop = nh;
            r->metric = metric;
            r->expiry_ms = expiry_ms;
            return IPV6_OK;
        }
    }
    if ((uint32_t)ipv6_route_count(t) >= t->max_routes) return IPV6_ERR_LIMIT;
    int free_idx = -1;
    for (uint32_t i = 0; i < IPV6_ROUTE_MAX_ROUTES; i++) {
        if (!t->routes[i].valid) { free_idx = (int)i; break; }
    }
    if (free_idx < 0) return IPV6_ERR_NOSPACE;
    ipv6_route_entry_t *r = &t->routes[free_idx];
    memset(r, 0, sizeof(*r));
    r->valid = 1u;
    r->if_id = if_id;
    r->prefix = canonical;
    r->prefix_len = prefix_len;
    r->next_hop = nh;
    r->metric = metric;
    r->expiry_ms = expiry_ms;
    r->pmtu = 0u;
    return IPV6_OK;
}

int ipv6_route_remove(ipv6_route_table_t *t, uint32_t if_id,
                      const ipv6_addr_t *prefix, uint8_t prefix_len) {
    if (!t || !prefix || prefix_len > 128u) return IPV6_ERR_INVALID;
    ipv6_addr_t canonical = *prefix;
    prefix_canonicalize(&canonical, prefix_len);
    for (uint32_t i = 0; i < IPV6_ROUTE_MAX_ROUTES; i++) {
        ipv6_route_entry_t *r = &t->routes[i];
        if (r->valid && r->if_id == if_id && r->prefix_len == prefix_len &&
            ipv6_addr_equal(&r->prefix, &canonical)) {
            memset(r, 0, sizeof(*r));
            return IPV6_OK;
        }
    }
    return IPV6_ERR_NOTFOUND;
}

int ipv6_route_lookup(const ipv6_route_table_t *t, const ipv6_addr_t *dst,
                      uint32_t if_scope, uint64_t now_ms,
                      ipv6_route_result_t *out) {
    if (!t || !dst) return IPV6_ERR_INVALID;
    int link_local = ipv6_addr_is_link_local(dst);
    if (link_local && if_scope == 0u) return IPV6_ERR_SCOPE;

    int best_idx = -1;
    uint8_t best_plen = 0u;
    uint32_t best_metric = 0u;
    uint32_t best_if = 0u;
    for (uint32_t i = 0; i < IPV6_ROUTE_MAX_ROUTES; i++) {
        const ipv6_route_entry_t *r = &t->routes[i];
        if (!r->valid) continue;
        if (is_expired(r->expiry_ms, now_ms)) continue;
        if (!iface_active(t, r->if_id)) continue;
        if (link_local) {
            if (r->if_id != if_scope) continue;
        } else if (if_scope != 0u && r->if_id != if_scope) {
            continue;
        }
        if (!prefix_match(dst, &r->prefix, r->prefix_len)) continue;
        int better = 0;
        if (best_idx < 0) better = 1;
        else if (r->prefix_len > best_plen) better = 1;
        else if (r->prefix_len == best_plen && r->metric < best_metric) better = 1;
        else if (r->prefix_len == best_plen && r->metric == best_metric &&
                 r->if_id < best_if) better = 1;
        if (better) {
            best_idx = (int)i;
            best_plen = r->prefix_len;
            best_metric = r->metric;
            best_if = r->if_id;
        }
    }
    if (best_idx < 0) return IPV6_ERR_NOROUTE;
    const ipv6_route_entry_t *r = &t->routes[best_idx];
    int ifidx = iface_index(t, r->if_id);
    if (ifidx < 0) return IPV6_ERR_NOROUTE;
    uint32_t eff = t->interfaces[ifidx].mtu;
    if (r->pmtu != 0u && r->pmtu < eff) eff = r->pmtu;
    if (out) {
        out->if_id = r->if_id;
        out->prefix = r->prefix;
        out->prefix_len = r->prefix_len;
        out->next_hop = r->next_hop;
        out->metric = r->metric;
        out->pmtu = eff;
        out->route_slot = best_idx;
    }
    return IPV6_OK;
}

int ipv6_route_neighbor_count(const ipv6_route_table_t *t) {
    if (!t) return 0;
    uint32_t n = 0;
    for (uint32_t i = 0; i < IPV6_ROUTE_MAX_NEIGHBORS; i++) {
        if (t->neighbors[i].valid) n++;
    }
    return (int)n;
}

int ipv6_route_neighbor_add(ipv6_route_table_t *t, uint32_t if_id,
                            const ipv6_addr_t *addr, const uint8_t mac[6],
                            uint8_t state, uint64_t now_ms, uint64_t expiry_ms) {
    if (!t || !addr || !mac) return IPV6_ERR_INVALID;
    if (iface_index(t, if_id) < 0) return IPV6_ERR_IFACE;
    if (ipv6_addr_is_multicast(addr) || ipv6_addr_is_unspecified(addr)) {
        return IPV6_ERR_ADDR;
    }
    if (state > IPV6_NEIGHBOR_PERMANENT) return IPV6_ERR_INVALID;
    for (uint32_t i = 0; i < IPV6_ROUTE_MAX_NEIGHBORS; i++) {
        ipv6_route_neighbor_t *n = &t->neighbors[i];
        if (n->valid && n->if_id == if_id && ipv6_addr_equal(&n->addr, addr)) {
            memcpy(n->mac, mac, 6u);
            n->state = state;
            n->updated_ms = now_ms;
            n->expiry_ms = expiry_ms;
            return IPV6_OK;
        }
    }
    for (uint32_t i = 0; i < IPV6_ROUTE_MAX_NEIGHBORS; i++) {
        if (t->neighbors[i].valid &&
            is_expired(t->neighbors[i].expiry_ms, now_ms)) {
            memset(&t->neighbors[i], 0, sizeof(t->neighbors[i]));
        }
    }
    if ((uint32_t)ipv6_route_neighbor_count(t) >= t->max_neighbors) {
        return IPV6_ERR_LIMIT;
    }
    int free_idx = -1;
    for (uint32_t i = 0; i < IPV6_ROUTE_MAX_NEIGHBORS; i++) {
        if (!t->neighbors[i].valid) { free_idx = (int)i; break; }
    }
    if (free_idx < 0) return IPV6_ERR_NOSPACE;
    ipv6_route_neighbor_t *n = &t->neighbors[free_idx];
    memset(n, 0, sizeof(*n));
    n->valid = 1u;
    n->if_id = if_id;
    n->addr = *addr;
    memcpy(n->mac, mac, 6u);
    n->state = state;
    n->updated_ms = now_ms;
    n->expiry_ms = expiry_ms;
    return IPV6_OK;
}

int ipv6_route_neighbor_remove(ipv6_route_table_t *t, uint32_t if_id,
                               const ipv6_addr_t *addr) {
    if (!t || !addr) return IPV6_ERR_INVALID;
    for (uint32_t i = 0; i < IPV6_ROUTE_MAX_NEIGHBORS; i++) {
        ipv6_route_neighbor_t *n = &t->neighbors[i];
        if (n->valid && n->if_id == if_id && ipv6_addr_equal(&n->addr, addr)) {
            memset(n, 0, sizeof(*n));
            return IPV6_OK;
        }
    }
    return IPV6_ERR_NOTFOUND;
}

int ipv6_route_neighbor_lookup(const ipv6_route_table_t *t, uint32_t if_id,
                               const ipv6_addr_t *addr, uint64_t now_ms,
                               uint8_t mac_out[6]) {
    if (!t || !addr) return IPV6_ERR_INVALID;
    if (iface_index(t, if_id) < 0) return IPV6_ERR_IFACE;
    for (uint32_t i = 0; i < IPV6_ROUTE_MAX_NEIGHBORS; i++) {
        const ipv6_route_neighbor_t *n = &t->neighbors[i];
        if (!n->valid || n->if_id != if_id) continue;
        if (is_expired(n->expiry_ms, now_ms)) continue;
        if (n->state == IPV6_NEIGHBOR_INCOMPLETE) continue;
        if (ipv6_addr_equal(&n->addr, addr)) {
            if (mac_out) memcpy(mac_out, n->mac, 6u);
            return IPV6_OK;
        }
    }
    return IPV6_ERR_NEIGHBOR;
}

int ipv6_route_resolve_next_hop(const ipv6_route_table_t *t,
                                const ipv6_addr_t *dst, uint32_t if_scope,
                                uint64_t now_ms, ipv6_route_result_t *route_out,
                                uint8_t mac_out[6]) {
    ipv6_route_result_t res;
    int rc = ipv6_route_lookup(t, dst, if_scope, now_ms, &res);
    if (rc != IPV6_OK) return rc;
    const ipv6_addr_t *target = dst;
    if (!ipv6_addr_is_unspecified(&res.next_hop)) target = &res.next_hop;
    rc = ipv6_route_neighbor_lookup(t, res.if_id, target, now_ms, mac_out);
    if (rc != IPV6_OK) return rc;
    if (route_out) *route_out = res;
    return IPV6_OK;
}

int ipv6_route_select_source(const ipv6_route_table_t *t,
                             const ipv6_addr_t *dst, uint32_t if_scope,
                             uint64_t now_ms, ipv6_addr_t *src_out,
                             uint32_t *if_id_out) {
    if (!t || !dst || !src_out) return IPV6_ERR_INVALID;
    if (ipv6_addr_is_loopback(dst)) {
        *src_out = IPV6_ADDR_LOOPBACK;
        if (if_id_out) *if_id_out = 0u;
        return IPV6_OK;
    }
    ipv6_route_result_t res;
    int rc = ipv6_route_lookup(t, dst, if_scope, now_ms, &res);
    if (rc != IPV6_OK) return rc;
    uint32_t egress = res.if_id;
    int want_link_local = ipv6_addr_is_link_local(dst);
    if (ipv6_addr_is_multicast(dst) && (dst->bytes[1] & 0x0Fu) == 0x02u) {
        want_link_local = 1;
    }
    int best_idx = -1;
    uint8_t best_plen = 0u;
    int have_match = 0;
    int have_fallback = 0;
    int fallback_idx = -1;
    for (uint32_t i = 0; i < IPV6_ROUTE_MAX_ADDRESSES; i++) {
        const ipv6_route_addr_t *a = &t->addresses[i];
        if (!a->valid || a->if_id != egress) continue;
        if (is_expired(a->expiry_ms, now_ms)) continue;
        if (ipv6_addr_is_multicast(&a->addr) || ipv6_addr_is_unspecified(&a->addr)) {
            continue;
        }
        int ll = ipv6_addr_is_link_local(&a->addr);
        if (want_link_local) {
            if (!ll) continue;
            *src_out = a->addr;
            if (if_id_out) *if_id_out = egress;
            return IPV6_OK;
        }
        if (ll) continue;
        if (!have_fallback) { have_fallback = 1; fallback_idx = (int)i; }
        if (prefix_match(dst, &a->addr, a->prefix_len)) {
            if (!have_match || a->prefix_len > best_plen) {
                have_match = 1;
                best_plen = a->prefix_len;
                best_idx = (int)i;
            }
        }
    }
    if (have_match && best_idx >= 0) {
        *src_out = t->addresses[best_idx].addr;
        if (if_id_out) *if_id_out = egress;
        return IPV6_OK;
    }
    if (have_fallback && fallback_idx >= 0) {
        *src_out = t->addresses[fallback_idx].addr;
        if (if_id_out) *if_id_out = egress;
        return IPV6_OK;
    }
    return IPV6_ERR_ADDR;
}

int ipv6_route_apply_ptb(ipv6_route_table_t *t, const ipv6_addr_t *dst,
                         uint32_t if_scope, uint32_t mtu, uint64_t now_ms) {
    if (!t || !dst) return IPV6_ERR_INVALID;
    if (mtu < IPV6_MIN_MTU) return IPV6_ERR_MTU;
    ipv6_route_result_t res;
    int rc = ipv6_route_lookup(t, dst, if_scope, now_ms, &res);
    if (rc != IPV6_OK) return rc;
    if (res.route_slot < 0 || res.route_slot >= (int)IPV6_ROUTE_MAX_ROUTES) {
        return IPV6_ERR_INVALID;
    }
    ipv6_route_entry_t *r = &t->routes[res.route_slot];
    uint32_t current = res.pmtu;
    if (current == 0u || mtu < current) r->pmtu = mtu;
    return IPV6_OK;
}

uint32_t ipv6_route_effective_mtu(const ipv6_route_table_t *t,
                                  const ipv6_route_result_t *route) {
    if (!t || !route) return 0u;
    int idx = iface_index(t, route->if_id);
    if (idx < 0) return 0u;
    uint32_t mtu = t->interfaces[idx].mtu;
    if (route->pmtu != 0u && route->pmtu < mtu) mtu = route->pmtu;
    if (mtu < IPV6_MIN_MTU) mtu = IPV6_MIN_MTU;
    return mtu;
}

void ipv6_route_table_age(ipv6_route_table_t *t, uint64_t now_ms) {
    if (!t) return;
    for (uint32_t i = 0; i < IPV6_ROUTE_MAX_ADDRESSES; i++) {
        if (t->addresses[i].valid &&
            is_expired(t->addresses[i].expiry_ms, now_ms)) {
            memset(&t->addresses[i], 0, sizeof(t->addresses[i]));
        }
    }
    for (uint32_t i = 0; i < IPV6_ROUTE_MAX_ROUTES; i++) {
        if (t->routes[i].valid && is_expired(t->routes[i].expiry_ms, now_ms)) {
            memset(&t->routes[i], 0, sizeof(t->routes[i]));
        }
    }
    for (uint32_t i = 0; i < IPV6_ROUTE_MAX_NEIGHBORS; i++) {
        if (t->neighbors[i].valid &&
            is_expired(t->neighbors[i].expiry_ms, now_ms)) {
            memset(&t->neighbors[i], 0, sizeof(t->neighbors[i]));
        }
    }
}
