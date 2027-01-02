#include "ndp.h"
#include "icmpv6.h"
#include "ipv6.h"
#include "ethernet.h"
#include "checksum.h"
#include "netbuf.h"
#include <bharat/runtime/freestanding_string.h>

static ndp_neighbor_entry_t g_cache[NDP_CACHE_SIZE];
static ndp_prefix_t g_prefixes[NDP_PREFIX_SIZE];
static int g_prefix_count = 0;

int ndp_init(void) {
    memset(g_cache, 0, sizeof(g_cache));
    memset(g_prefixes, 0, sizeof(g_prefixes));
    g_prefix_count = 0;
    return 0;
}

static int ndp_base_len(uint8_t type, size_t *base) {
    switch (type) {
        case 133: *base = 8u; return 0;
        case 134: *base = 16u; return 0;
        case 135:
        case 136: *base = 24u; return 0;
        default: return -1;
    }
}

int ndp_validate_message(const uint8_t *data, size_t len) {
    if (!data || len == 0u) return -1;
    uint8_t type = data[0];
    size_t base = 0;
    if (ndp_base_len(type, &base) != 0) return -1;
    if (len < base) return -1;
    if (type == 135 || type == 136) {
        ipv6_addr_t target;
        memcpy(target.bytes, data + 8u, 16u);
        if (ipv6_addr_is_multicast(&target) ||
            ipv6_addr_is_unspecified(&target)) {
            return -1;
        }
        if (type == 135 &&
            (data[4] || data[5] || data[6] || data[7])) {
            return -1;
        }
    }
    size_t off = base;
    while (off < len) {
        if (off + 2u > len) return -1;
        uint8_t opt_type = data[off];
        uint8_t opt_len = data[off + 1u];
        if (opt_len == 0u) return -1;
        size_t opt_bytes = (size_t)opt_len * 8u;
        if (opt_bytes < 8u || off + opt_bytes > len) return -1;
        if (type == 135 && opt_type == 1u && opt_len != 1u) return -1;
        if (type == 136 && opt_type == 2u && opt_len != 1u) return -1;
        if (type == 133 && opt_type == 1u && opt_len != 1u) return -1;
        if (type == 134 && opt_type == 3u) {
            if (opt_len != 4u) return -1;
            if (data[off + 2u] > 128u) return -1;
        }
        off += opt_bytes;
    }
    return (off == len) ? 0 : -1;
}

int ndp_message_target(const uint8_t *data, size_t len, ipv6_addr_t *target_out) {
    if (!data || !target_out) return -1;
    if (ndp_validate_message(data, len) != 0) return -1;
    if (data[0] != 135 && data[0] != 136) return -1;
    memcpy(target_out->bytes, data + 8u, 16u);
    return 0;
}

int ndp_message_option_mac(const uint8_t *data, size_t len, uint8_t opt_type,
                           uint8_t mac_out[6]) {
    if (!data) return -1;
    if (ndp_validate_message(data, len) != 0) return -1;
    size_t off = 0;
    if (ndp_base_len(data[0], &off) != 0) return -1;
    while (off < len) {
        uint8_t t = data[off];
        uint8_t l = data[off + 1u];
        size_t opt_bytes = (size_t)l * 8u;
        if (t == opt_type) {
            if (opt_bytes < 8u) return -1;
            if (mac_out) memcpy(mac_out, data + off + 2u, 6u);
            return 0;
        }
        off += opt_bytes;
    }
    return -1;
}

static int cache_find(const ipv6_addr_t *addr) {
    if (!addr) return -1;
    for (int i = 0; i < NDP_CACHE_SIZE; i++) {
        if (g_cache[i].valid && ipv6_addr_equal(&g_cache[i].addr, addr)) return i;
    }
    return -1;
}

static int cache_slot(void) {
    for (int i = 0; i < NDP_CACHE_SIZE; i++) {
        if (!g_cache[i].valid) return i;
    }
    /* evict stale first */
    for (int i = 0; i < NDP_CACHE_SIZE; i++) {
        if (g_cache[i].state == NDP_STATE_STALE) return i;
    }
    return -1;
}

int ndp_neighbor_lookup(const ipv6_addr_t *addr, uint8_t *mac_out) {
    int i = cache_find(addr);
    if (i < 0) return -1;
    if (g_cache[i].state == NDP_STATE_INCOMPLETE) return -1;
    if (mac_out) memcpy(mac_out, g_cache[i].mac, 6);
    return 0;
}

int ndp_neighbor_add(const ipv6_addr_t *addr, const uint8_t *mac, uint8_t state) {
    if (!addr) return -1;
    int i = cache_find(addr);
    if (i < 0) {
        i = cache_slot();
        if (i < 0) return -1;
        memset(&g_cache[i], 0, sizeof(g_cache[i]));
        g_cache[i].addr = *addr;
        g_cache[i].valid = 1;
    }
    if (mac) memcpy(g_cache[i].mac, mac, 6);
    g_cache[i].state = state;
    g_cache[i].last_update_ms = 0;
    g_cache[i].probes = 0;
    return 0;
}

int ndp_neighbor_remove(const ipv6_addr_t *addr) {
    int i = cache_find(addr);
    if (i < 0) return -1;
    memset(&g_cache[i], 0, sizeof(g_cache[i]));
    return 0;
}

int ndp_neighbor_set_state(const ipv6_addr_t *addr, uint8_t state) {
    int i = cache_find(addr);
    if (i < 0) return -1;
    g_cache[i].state = state;
    return 0;
}

int ndp_neighbor_count(void) {
    int n = 0;
    for (int i = 0; i < NDP_CACHE_SIZE; i++) if (g_cache[i].valid) n++;
    return n;
}

void ndp_cache_flush(void) {
    memset(g_cache, 0, sizeof(g_cache));
}

void ndp_cache_age(uint32_t now_ms) {
    for (int i = 0; i < NDP_CACHE_SIZE; i++) {
        if (!g_cache[i].valid) continue;
        if (g_cache[i].state == NDP_STATE_REACHABLE) {
            if (now_ms - g_cache[i].last_update_ms > NDP_REACHABLE_TIME_MS) {
                g_cache[i].state = NDP_STATE_STALE;
            }
        }
        g_cache[i].last_update_ms = g_cache[i].last_update_ms; /* keep */
    }
    (void)now_ms;
}

static uint8_t *ndp_find_option(netbuf_t *nb, uint8_t opt_type, int *out_len) {
    /* options start at offset 24 for NS/NA */
    if (!nb || netbuf_len(nb) < 24) return NULL;
    size_t off = 24;
    uint8_t *data = netbuf_data(nb);
    size_t len = netbuf_len(nb);
    while (off + 2 <= len) {
        uint8_t t = data[off];
        uint8_t l = data[off+1];
        if (l == 0) break;
        size_t optlen = (size_t)l * 8;
        if (off + optlen > len) break;
        if (t == opt_type) {
            if (out_len) *out_len = (int)optlen;
            return &data[off];
        }
        off += optlen;
    }
    return NULL;
}

int ndp_process_ns(netbuf_t *nb, const ipv6_addr_t *src, const ipv6_addr_t *dst) {
    if (!nb || !src || !dst) return -1;
    if (netbuf_len(nb) < 24) return -1;
    uint8_t *data = netbuf_data(nb);
    /* type check */
    if (data[0] != 135) return -1; /* NS */
    if (ndp_validate_message(data, netbuf_len(nb)) != 0) return -1;
    uint8_t ll_mac[6];
    int has_ll = (ndp_message_option_mac(data, netbuf_len(nb), 1, ll_mac) == 0);
    if (has_ll && ipv6_addr_is_unspecified(src)) return -1;
    /* target address at offset 8? Wait: type(1)+code(1)+cksum(2)+reserved(4)=8, target at 8, length 16 => 24. yes target at 8 */
    ipv6_addr_t target;
    memcpy(target.bytes, &data[8], 16);

    /* If target is our address, respond with NA */
    if (ipv6_is_local_address(&target)) {
        /* find source link-layer option */
        uint8_t mac[6] = {0};
        int olen = 0;
        uint8_t *opt = ndp_find_option(nb, 1, &olen);
        if (opt && olen >= 8) {
            memcpy(mac, &opt[2], 6);
            ndp_neighbor_add(src, mac, NDP_STATE_REACHABLE);
        }
        ndp_send_na(&target, NULL, 1);
    }
    return 0;
}

int ndp_process_na(netbuf_t *nb, const ipv6_addr_t *src, const ipv6_addr_t *dst) {
    (void)dst;
    if (!nb || !src) return -1;
    if (netbuf_len(nb) < 24) return -1;
    uint8_t *data = netbuf_data(nb);
    if (data[0] != 136) return -1; /* NA */
    if (ndp_validate_message(data, netbuf_len(nb)) != 0) return -1;
    ipv6_addr_t target;
    memcpy(target.bytes, &data[8], 16);

    uint8_t mac[6] = {0};
    int olen = 0;
    uint8_t *opt = ndp_find_option(nb, 2, &olen);
    if (opt && olen >= 8) {
        memcpy(mac, &opt[2], 6);
    }
    /* flags at bytes 4-7; bit 0 (router), bit 1 (solicited), bit 2 (override) */
    ndp_neighbor_add(&target, mac, NDP_STATE_REACHABLE);
    return 0;
}

int ndp_process_rs(netbuf_t *nb, const ipv6_addr_t *src, const ipv6_addr_t *dst) {
    (void)src; (void)dst;
    if (!nb) return -1;
    uint8_t *data = netbuf_data(nb);
    if (!data || data[0] != 133) return -1;
    if (ndp_validate_message(data, netbuf_len(nb)) != 0) return -1;
    /* A host may respond with RA; not implemented fully. Accept. */
    return 0;
}

int ndp_process_ra(netbuf_t *nb, const ipv6_addr_t *src, const ipv6_addr_t *dst) {
    (void)dst;
    if (!nb || !src) return -1;
    if (netbuf_len(nb) < 16) return -1;
    uint8_t *data = netbuf_data(nb);
    if (data[0] != 134) return -1; /* RA */
    if (ndp_validate_message(data, netbuf_len(nb)) != 0) return -1;
    /* Parse prefix info options (type 3) */
    size_t off = 16; /* RA base: type,code,cksum,curhoplimit,m,o,routerlifetime,retrans,reachable */
    /* Actually RA header is 16 bytes? type(1) code(1) cksum(2) curhop(1) flags(1) routerlt(2) reachable(4) retrans(4)=16 */
    size_t len = netbuf_len(nb);
    while (off + 2 <= len) {
        uint8_t t = data[off];
        uint8_t l = data[off+1];
        if (l == 0) break;
        size_t optlen = (size_t)l * 8;
        if (off + optlen > len) break;
        if (t == 3 && optlen >= 32) {
            /* prefix info option */
            uint8_t prefix_len = data[off+2];
            /* valid lifetime at off+4 (4 bytes), preferred at off+8 */
            uint32_t valid_lt = (data[off+4]<<24)|(data[off+5]<<16)|(data[off+6]<<8)|data[off+7];
            uint32_t pref_lt = (data[off+8]<<24)|(data[off+9]<<16)|(data[off+10]<<8)|data[off+11];
            ndp_prefix_t p;
            memset(&p,0,sizeof(p));
            memcpy(p.prefix.bytes, &data[off+16], 16);
            p.prefix_len = prefix_len;
            p.valid_lifetime = valid_lt;
            p.preferred_lifetime = pref_lt;
            p.valid = 1;
            if (ndp_prefix_validate(&p) == 0) {
                (void)ndp_prefix_add(&p);
            }
        }
        off += optlen;
    }
    return 0;
}

int ndp_send_ns(const ipv6_addr_t *target, const ipv6_addr_t *src) {
    if (!target) return -1;
    netbuf_t nb;
    netbuf_init(&nb);
    /* NS: type 135, code 0, checksum, reserved 4, target 16 */
    uint8_t *p = netbuf_put(&nb, 24);
    if (!p) return -1;
    memset(p, 0, 24);
    p[0] = 135;
    memcpy(&p[8], target->bytes, 16);
    /* checksum */
    icmpv6_hdr_t *icmph = (icmpv6_hdr_t *)p;
    ipv6_addr_t s = src ? *src : IPV6_ADDR_UNSPECIFIED;
    if (ipv6_addr_is_unspecified(&s)) {
        /* unspecified source for DAD */
        s = IPV6_ADDR_UNSPECIFIED;
    }
    ipv6_addr_t d = ipv6_solicited_node_multicast(target);
    icmph->checksum = 0;
    uint32_t sum = ipv6_pseudo_csum_partial(&s, &d, IPV6_NH_ICMPV6, netbuf_len(&nb), 0);
    sum = net_csum_partial(p, netbuf_len(&nb), sum);
    icmph->checksum = net_csum_finalize(sum);

    ipv6_addr_t dst = d;
    /* source selection */
    ipv6_addr_t srcaddr = s;
    if (ipv6_addr_is_unspecified(&srcaddr)) {
        /* DAD uses unspecified; okay */
    }
    /* call ipv6_tx with src override? ipv6_tx selects source. For DAD unspecified source, ipv6_tx fails if unspecified. 
       We'll bypass by directly building IP header. */
    /* Build manually */
    netbuf_t pkt = nb;
    ipv6_hdr_t *iph = (ipv6_hdr_t *)netbuf_push(&pkt, IPV6_HDR_LEN);
    if (!iph) return -1;
    ipv6_set_version_tc_fl(iph, 0, 0);
    iph->payload_len = bnet_htons((uint16_t)netbuf_len(&nb));
    iph->next_header = IPV6_NH_ICMPV6;
    iph->hop_limit = 255;
    iph->src = srcaddr;
    iph->dst = dst;
    /* multicast mac */
    uint8_t mac[6] = {0x33,0x33, target->bytes[12], target->bytes[13], target->bytes[14], target->bytes[15]};
    mac[0]=0x33; mac[1]=0x33; mac[2]=0xff; mac[3]=target->bytes[13]; mac[4]=target->bytes[14]; mac[5]=target->bytes[15];
    return ethernet_tx(&pkt, mac, ETH_P_IPV6);
}

int ndp_send_na(const ipv6_addr_t *target, const uint8_t *mac, int solicited) {
    if (!target) return -1;
    netbuf_t nb;
    netbuf_init(&nb);
    uint8_t *p = netbuf_put(&nb, 24);
    if (!p) return -1;
    memset(p, 0, 24);
    p[0] = 136; /* NA */
    /* flags: solicited bit (0x40000000) in 4 bytes at offset 4 */
    uint32_t flags = 0;
    if (solicited) flags |= 0x40000000;
    flags |= 0x20000000; /* override */
    p[4] = (flags >> 24) & 0xff;
    p[5] = (flags >> 16) & 0xff;
    p[6] = (flags >> 8) & 0xff;
    p[7] = flags & 0xff;
    memcpy(&p[8], target->bytes, 16);

    /* add target link-layer option (type 2) */
    uint8_t *opt = netbuf_put(&nb, 8);
    if (opt) {
        memset(opt,0,8);
        opt[0] = 2;
        opt[1] = 1;
        if (mac) memcpy(&opt[2], mac, 6);
        else {
            /* use local mac? unknown; zero */
        }
    }

    icmpv6_hdr_t *icmph = (icmpv6_hdr_t *)netbuf_data(&nb);
    ipv6_addr_t src = *target; /* NA source is target address */
    ipv6_addr_t dst;
    /* if solicited, dst = original src; unknown -> all-nodes? We'll send to all-nodes link-local */
    if (solicited) dst = IPV6_ADDR_ALL_NODES_LINK_LOCAL; /* simplified */
    else dst = IPV6_ADDR_ALL_NODES_LINK_LOCAL;

    icmph->checksum = 0;
    uint32_t sum = ipv6_pseudo_csum_partial(&src, &dst, IPV6_NH_ICMPV6, netbuf_len(&nb), 0);
    sum = net_csum_partial(netbuf_data(&nb), netbuf_len(&nb), sum);
    icmph->checksum = net_csum_finalize(sum);

    /* build IP header */
    ipv6_hdr_t *iph = (ipv6_hdr_t *)netbuf_push(&nb, IPV6_HDR_LEN);
    if (!iph) return -1;
    ipv6_set_version_tc_fl(iph, 0, 0);
    iph->payload_len = bnet_htons((uint16_t)(netbuf_len(&nb) - IPV6_HDR_LEN));
    iph->next_header = IPV6_NH_ICMPV6;
    iph->hop_limit = 255;
    iph->src = src;
    iph->dst = dst;

    uint8_t dmac[6] = {0x33,0x33,0x00,0x00,0x00,0x01};
    return ethernet_tx(&nb, dmac, ETH_P_IPV6);
}

int ndp_send_rs(void) {
    netbuf_t nb;
    netbuf_init(&nb);
    uint8_t *p = netbuf_put(&nb, 8);
    if (!p) return -1;
    memset(p,0,8);
    p[0] = 133; /* RS */
    /* checksum */
    icmpv6_hdr_t *icmph = (icmpv6_hdr_t *)p;
    ipv6_addr_t src = IPV6_ADDR_UNSPECIFIED;
    ipv6_addr_t dst = IPV6_ADDR_ALL_ROUTERS_LINK_LOCAL;
    icmph->checksum = 0;
    uint32_t sum = ipv6_pseudo_csum_partial(&src, &dst, IPV6_NH_ICMPV6, netbuf_len(&nb), 0);
    sum = net_csum_partial(p, netbuf_len(&nb), sum);
    icmph->checksum = net_csum_finalize(sum);

    ipv6_hdr_t *iph = (ipv6_hdr_t *)netbuf_push(&nb, IPV6_HDR_LEN);
    if (!iph) return -1;
    ipv6_set_version_tc_fl(iph, 0, 0);
    iph->payload_len = bnet_htons((uint16_t)(netbuf_len(&nb) - IPV6_HDR_LEN));
    iph->next_header = IPV6_NH_ICMPV6;
    iph->hop_limit = 255;
    iph->src = src;
    iph->dst = dst;

    uint8_t dmac[6] = {0x33,0x33,0x00,0x00,0x00,0x02};
    return ethernet_tx(&nb, dmac, ETH_P_IPV6);
}

int ndp_dad_start(const ipv6_addr_t *addr) {
    if (!addr) return -1;
    /* send NS with unspecified source */
    ndp_send_ns(addr, NULL);
    /* check if already in cache */
    if (ndp_dad_is_duplicate(addr)) return -1;
    return 0;
}

int ndp_dad_is_duplicate(const ipv6_addr_t *addr) {
    if (!addr) return 0;
    /* if any neighbor cache entry has same address with different mac? simplified: duplicate if present */
    int i = cache_find(addr);
    if (i >= 0) return 1;
    return 0;
}

int ndp_prefix_add(const ndp_prefix_t *p) {
    if (!p || !p->valid) return -1;
    if (g_prefix_count >= NDP_PREFIX_SIZE) return -1;
    g_prefixes[g_prefix_count++] = *p;
    return 0;
}

int ndp_prefix_validate(const ndp_prefix_t *p) {
    if (!p || !p->valid) return -1;
    if (p->prefix_len > 128) return -1;
    if (p->valid_lifetime == 0) return -1;
    if (p->preferred_lifetime > p->valid_lifetime) return -1;
    return 0;
}

int ndp_prefix_count(void) {
    return g_prefix_count;
}

int ndp_slaac_generate(const ipv6_addr_t *prefix, uint8_t prefix_len,
                       const uint8_t mac[6], ipv6_addr_t *out_addr) {
    if (!prefix || !mac || !out_addr) return -1;
    if (prefix_len > 64) return -1;
    /* copy prefix, then interface id from mac (EUI-64) */
    memset(out_addr->bytes, 0, 16);
    /* copy prefix bytes */
    int bytes = prefix_len / 8;
    int bits = prefix_len % 8;
    memcpy(out_addr->bytes, prefix->bytes, bytes);
    if (bits) {
        uint8_t mask = (uint8_t)(0xFF << (8 - bits));
        out_addr->bytes[bytes] = prefix->bytes[bytes] & mask;
    }
    /* EUI-64 in last 8 bytes */
    out_addr->bytes[8] = mac[0] ^ 0x02;
    out_addr->bytes[9] = mac[1];
    out_addr->bytes[10] = mac[2];
    out_addr->bytes[11] = 0xff;
    out_addr->bytes[12] = 0xfe;
    out_addr->bytes[13] = mac[3];
    out_addr->bytes[14] = mac[4];
    out_addr->bytes[15] = mac[5];
    return 0;
}
