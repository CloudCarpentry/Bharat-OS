#include "ipv6.h"
#include "icmpv6.h"
#include "ndp.h"
#include "ethernet.h"
#include "checksum.h"
#include "netbuf.h"
#include "loopback.h"
#include <bharat/runtime/freestanding_string.h>

static ipv6_addr_t g_local_ipv6 = { .bytes = {0} };
static int g_local_ipv6_set = 0;

const ipv6_addr_t IPV6_ADDR_UNSPECIFIED = { .bytes = {0} };
const ipv6_addr_t IPV6_ADDR_LOOPBACK = { .bytes = {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1} };
const ipv6_addr_t IPV6_ADDR_ALL_NODES_LINK_LOCAL = {
    .bytes = {0xff,0x02,0,0,0,0,0,0,0,0,0,0,0,0,0,0x01}
};
const ipv6_addr_t IPV6_ADDR_ALL_ROUTERS_LINK_LOCAL = {
    .bytes = {0xff,0x02,0,0,0,0,0,0,0,0,0,0,0,0,0,0x02}
};

void ipv6_addr_copy(ipv6_addr_t *dst, const ipv6_addr_t *src) {
    if (!dst || !src) return;
    *dst = *src;
}

int ipv6_addr_equal(const ipv6_addr_t *a, const ipv6_addr_t *b) {
    if (!a || !b) return 0;
    return memcmp(a->bytes, b->bytes, 16) == 0;
}

int ipv6_addr_compare(const ipv6_addr_t *a, const ipv6_addr_t *b) {
    if (!a || !b) return -1;
    return memcmp(a->bytes, b->bytes, 16);
}

int ipv6_addr_is_unspecified(const ipv6_addr_t *a) {
    if (!a) return 0;
    for (int i = 0; i < 16; i++) if (a->bytes[i]) return 0;
    return 1;
}

int ipv6_addr_is_loopback(const ipv6_addr_t *a) {
    if (!a) return 0;
    if (a->bytes[15] != 1) return 0;
    for (int i = 0; i < 15; i++) if (a->bytes[i]) return 0;
    return 1;
}

int ipv6_addr_is_multicast(const ipv6_addr_t *a) {
    if (!a) return 0;
    return a->bytes[0] == 0xff;
}

int ipv6_addr_is_link_local(const ipv6_addr_t *a) {
    if (!a) return 0;
    return a->bytes[0] == 0xfe && (a->bytes[1] & 0xc0) == 0x80;
}

int ipv6_addr_is_global_unicast(const ipv6_addr_t *a) {
    if (!a) return 0;
    if (ipv6_addr_is_multicast(a)) return 0;
    if (ipv6_addr_is_link_local(a)) return 0;
    if (ipv6_addr_is_loopback(a)) return 0;
    if (ipv6_addr_is_unspecified(a)) return 0;
    return 1;
}

ipv6_addr_t ipv6_solicited_node_multicast(const ipv6_addr_t *addr) {
    ipv6_addr_t out = { .bytes = {0xff,0x02,0,0,0,0,0,0,0,0,0,0x01,0xff,0,0,0} };
    if (addr) {
        out.bytes[13] = addr->bytes[13];
        out.bytes[14] = addr->bytes[14];
        out.bytes[15] = addr->bytes[15];
    }
    return out;
}

int ipv6_addr_is_solicited_node(const ipv6_addr_t *a) {
    if (!a || !ipv6_addr_is_multicast(a)) return 0;
    /* ff02::1:ff00:0/104 */
    if (a->bytes[0] != 0xff || a->bytes[1] != 0x02) return 0;
    for (int i = 2; i < 11; i++) if (a->bytes[i]) return 0;
    if (a->bytes[11] != 0x01) return 0;
    if (a->bytes[12] != 0xff) return 0;
    return 1;
}

ipv6_addr_t ipv6_make_link_local_from_mac(const uint8_t mac[6]) {
    ipv6_addr_t out;
    memset(out.bytes, 0, 16);
    out.bytes[0] = 0xfe;
    out.bytes[1] = 0x80;
    /* EUI-64 */
    out.bytes[8] = mac[0] ^ 0x02;
    out.bytes[9] = mac[1];
    out.bytes[10] = mac[2];
    out.bytes[11] = 0xff;
    out.bytes[12] = 0xfe;
    out.bytes[13] = mac[3];
    out.bytes[14] = mac[4];
    out.bytes[15] = mac[5];
    return out;
}

uint8_t ipv6_get_version(const ipv6_hdr_t *h) {
    if (!h) return 0;
    return (h->vtc & 0xF0) >> 4;
}

uint8_t ipv6_get_traffic_class(const ipv6_hdr_t *h) {
    if (!h) return 0;
    return ((h->vtc & 0x0F) << 4) | ((h->tcfl & 0xF0) >> 4);
}

uint32_t ipv6_get_flow_label(const ipv6_hdr_t *h) {
    if (!h) return 0;
    return ((uint32_t)(h->tcfl & 0x0F) << 16) | (uint32_t)bnet_ntohs(h->flow);
}

void ipv6_set_version_tc_fl(ipv6_hdr_t *h, uint8_t tc, uint32_t flow_label) {
    if (!h) return;
    flow_label &= 0x000FFFFF;
    h->vtc = (IPV6_VERSION << 4) | ((tc & 0xF0) >> 4);
    h->tcfl = ((tc & 0x0F) << 4) | ((flow_label >> 16) & 0x0F);
    h->flow = bnet_htons((uint16_t)(flow_label & 0xFFFF));
}

int ipv6_set_local_addr(const ipv6_addr_t *addr) {
    if (!addr) return -1;
    if (ipv6_addr_is_unspecified(addr)) { g_local_ipv6_set = 0; memset(g_local_ipv6.bytes,0,16); return 0; }
    g_local_ipv6 = *addr;
    g_local_ipv6_set = 1;
    return 0;
}

ipv6_addr_t ipv6_get_local_addr(void) {
    return g_local_ipv6;
}

int ipv6_is_local_address(const ipv6_addr_t *addr) {
    if (!addr) return 0;
    if (ipv6_addr_is_loopback(addr)) return 1;
    if (g_local_ipv6_set && ipv6_addr_equal(addr, &g_local_ipv6)) return 1;
    return 0;
}

static ipv6_addr_t ipv6_select_source(const ipv6_addr_t *dst) {
    if (dst && ipv6_addr_is_loopback(dst)) return IPV6_ADDR_LOOPBACK;
    if (g_local_ipv6_set) return g_local_ipv6;
    /* link-local destination: derive not possible without MAC; return unspecified */
    return IPV6_ADDR_UNSPECIFIED;
}

uint32_t ipv6_pseudo_csum_partial(const ipv6_addr_t *src, const ipv6_addr_t *dst,
                                  uint8_t next_header, uint32_t l4_len, uint32_t sum) {
    if (src) {
        for (int i = 0; i < 16; i += 2) {
            sum += ((uint32_t)src->bytes[i] << 8) | src->bytes[i+1];
        }
    }
    if (dst) {
        for (int i = 0; i < 16; i += 2) {
            sum += ((uint32_t)dst->bytes[i] << 8) | dst->bytes[i+1];
        }
    }
    sum += (l4_len >> 16) & 0xFFFF;
    sum += l4_len & 0xFFFF;
    sum += next_header;
    while (sum >> 16) {
        sum = (sum & 0xFFFF) + (sum >> 16);
    }
    return sum;
}

int ipv6_skip_ext_headers(const uint8_t *buf, size_t len, size_t *offset_out,
                          uint8_t *next_header_out) {
    if (!buf || !offset_out || !next_header_out) return -1;
    if (len < IPV6_HDR_LEN) return -1;
    size_t off = IPV6_HDR_LEN;
    uint8_t nh = buf[6]; /* next_header field at offset 6 */
    /* Actually buf[6] is next_header */
    int count = 0;
    while (nh == IPV6_NH_HOP_BY_HOP || nh == IPV6_NH_ROUTING ||
           nh == IPV6_NH_DEST_OPTS || nh == IPV6_NH_AUTH || nh == IPV6_NH_FRAGMENT) {
        if (count >= IPV6_MAX_EXT_HEADERS) return -1; /* chain too long */
        if (nh == IPV6_NH_FRAGMENT) return -1; /* unsupported fragments */
        if (off + 2 > len) return -1;
        if (nh == IPV6_NH_AUTH) {
            /* auth header length in 4-byte units, min 2 */
            uint8_t hl = buf[off+1];
            size_t extlen = (hl + 2) * 4;
            if (extlen < 12 || off + extlen > len) return -1;
            nh = buf[off];
            off += extlen;
        } else {
            /* common extension: length in 8-byte units, min 1 */
            uint8_t hl = buf[off+1];
            size_t extlen = (hl + 1) * 8;
            if (extlen < 8 || off + extlen > len) return -1;
            /* parse options for hop-by-hop/dest opts */
            if (nh == IPV6_NH_HOP_BY_HOP || nh == IPV6_NH_DEST_OPTS) {
                size_t o = off + 2;
                size_t end = off + extlen;
                while (o < end) {
                    uint8_t otype = buf[o];
                    if (otype == 0) { o++; continue; } /* pad1 */
                    if (o + 2 > end) return -1;
                    uint8_t olen = buf[o+1];
                    if (o + 2 + olen > end) return -1;
                    /* reject jumbogram option (type 194) */
                    if (otype == 194) return -1;
                    /* reject unknown mandatory options (high 2 bits 11? Actually 10/11) */
                    if ((otype & 0xC0) == 0x80) {
                        /* discard and continue for unknown with 10 */
                    } else if ((otype & 0xC0) == 0xC0) {
                        return -1; /* must drop */
                    }
                    o += 2 + olen;
                }
            }
            nh = buf[off];
            off += extlen;
        }
        count++;
    }
    /* nh now upper-layer or none */
    if (nh == IPV6_NH_FRAGMENT) return -1;
    if (nh == IPV6_NH_NONE) {
        /* no upper layer; accept only if no payload */
    }
    *offset_out = off;
    *next_header_out = nh;
    return 0;
}

int ipv6_parse(netbuf_t *nb, ipv6_hdr_t **hdr_out) {
    if (!nb || netbuf_len(nb) < IPV6_HDR_LEN) return -1;
    ipv6_hdr_t *h = (ipv6_hdr_t *)netbuf_data(nb);
    if (ipv6_get_version(h) != IPV6_VERSION) return -1;
    uint16_t payload_len = bnet_ntohs(h->payload_len);
    if (payload_len > netbuf_len(nb) - IPV6_HDR_LEN) return -1;
    /* reject fragments/ext chains handled in rx; parse basic only */
    if (hdr_out) *hdr_out = h;
    return 0;
}

static int ipv6_addr_scope_ok(const ipv6_addr_t *src, const ipv6_addr_t *dst) {
    (void)src; (void)dst;
    return 1;
}

int ipv6_rx(netbuf_t *nb) {
    if (!nb || netbuf_len(nb) < IPV6_HDR_LEN) return -1;
    ipv6_hdr_t *iph = (ipv6_hdr_t *)netbuf_data(nb);
    if (ipv6_get_version(iph) != IPV6_VERSION) return -1;

    uint16_t payload_len = bnet_ntohs(iph->payload_len);
    if (payload_len > netbuf_len(nb) - IPV6_HDR_LEN) return -1;
    /* jumbogram: payload_len 0 with hop-by-hop jumbo option */
    if (payload_len == 0 && iph->next_header == IPV6_NH_HOP_BY_HOP) {
        /* check jumbo option in first ext header */
        /* reject explicitly */
        return -1;
    }

    /* reject if hop limit 0? allow parse but maybe drop; accept */
    ipv6_addr_t src = iph->src;
    ipv6_addr_t dst = iph->dst;
    uint8_t nh = iph->next_header;
    size_t off = IPV6_HDR_LEN;

    /* extension traversal if needed */
    if (nh == IPV6_NH_HOP_BY_HOP || nh == IPV6_NH_ROUTING ||
        nh == IPV6_NH_DEST_OPTS || nh == IPV6_NH_AUTH || nh == IPV6_NH_FRAGMENT) {
        if (ipv6_skip_ext_headers(netbuf_data(nb), netbuf_len(nb), &off, &nh) != 0)
            return -1;
        if (nh == IPV6_NH_FRAGMENT) return -1;
    }

    /* trim trailing padding */
    if (IPV6_HDR_LEN + payload_len < netbuf_len(nb)) {
        nb->tail -= (netbuf_len(nb) - (IPV6_HDR_LEN + payload_len));
    }

    /* address check */
    if (!ipv6_is_local_address(&dst) && !ipv6_addr_is_multicast(&dst) &&
        !ipv6_addr_is_loopback(&dst)) {
        return 0; /* not for us */
    }

    /* pull headers */
    netbuf_pull(nb, (uint16_t)off);

    switch (nh) {
        case IPV6_NH_ICMPV6:
            return icmpv6_rx(nb, &src, &dst);
        case IPV6_NH_UDP:
            /* isolated UDP checksum verification if possible */
            return 0; /* transport not fully implemented */
        case IPV6_NH_TCP:
            return 0;
        case IPV6_NH_NONE:
            return 0;
        default:
            return -1;
    }
}

int ipv6_tx(netbuf_t *nb, const ipv6_addr_t *dst, uint8_t next_header) {
    if (!nb || !dst) return -1;
    if (netbuf_len(nb) > (NETBUF_MAX_SIZE - IPV6_HDR_LEN)) return -1;

    ipv6_addr_t src = ipv6_select_source(dst);
    if (!ipv6_addr_is_loopback(dst) && ipv6_addr_is_unspecified(&src)) return -1;

    /* multicast mac resolution */
    uint8_t dest_mac[6];
    int is_mcast = ipv6_addr_is_multicast(dst);
    if (is_mcast) {
        dest_mac[0] = 0x33; dest_mac[1] = 0x33;
        dest_mac[2] = dst->bytes[12];
        dest_mac[3] = dst->bytes[13];
        dest_mac[4] = dst->bytes[14];
        dest_mac[5] = dst->bytes[15];
    } else if (ipv6_addr_is_loopback(dst) || ipv6_is_local_address(dst)) {
        /* loopback path */
        ipv6_hdr_t *iph = (ipv6_hdr_t *)netbuf_push(nb, IPV6_HDR_LEN);
        if (!iph) return -1;
        ipv6_set_version_tc_fl(iph, 0, 0);
        iph->payload_len = bnet_htons((uint16_t)netbuf_len(nb)); /* after push? len excludes header */
        /* fix payload len: netbuf_len now includes header; compute before? */
        /* We'll set correctly below by recomputing */
        iph->next_header = next_header;
        iph->hop_limit = IPV6_HOP_LIMIT_DEFAULT;
        iph->src = src;
        iph->dst = *dst;
        /* payload len should be len before push */
        /* Recompute: */
        uint16_t plen = (uint16_t)(netbuf_len(nb) - IPV6_HDR_LEN);
        iph->payload_len = bnet_htons(plen);
        /* loopback: deliver directly */
        netbuf_t copy = *nb;
        return ipv6_rx(&copy);
    } else {
        /* neighbor resolution */
        if (ndp_neighbor_lookup(dst, dest_mac) != 0) {
            /* send NS and fail (pending) */
            ndp_send_ns(dst, &src);
            return -1;
        }
    }

    ipv6_hdr_t *iph = (ipv6_hdr_t *)netbuf_push(nb, IPV6_HDR_LEN);
    if (!iph) return -1;
    ipv6_set_version_tc_fl(iph, 0, 0);
    iph->payload_len = bnet_htons((uint16_t)(netbuf_len(nb) - IPV6_HDR_LEN));
    iph->next_header = next_header;
    iph->hop_limit = IPV6_HOP_LIMIT_DEFAULT;
    iph->src = src;
    iph->dst = *dst;

    /* L4 checksum handling if partial */
    /* (left to callers; isolated UDP checksum available) */

    return ethernet_tx(nb, dest_mac, ETH_P_IPV6);
}

int ipv6_build_hdr(netbuf_t *nb, const ipv6_addr_t *src, const ipv6_addr_t *dst,
                   uint8_t next_header, uint16_t payload_len, uint8_t hop_limit) {
    if (!nb || !src || !dst) return -1;
    ipv6_hdr_t *iph = (ipv6_hdr_t *)netbuf_push(nb, IPV6_HDR_LEN);
    if (!iph) return -1;
    ipv6_set_version_tc_fl(iph, 0, 0);
    iph->payload_len = bnet_htons(payload_len);
    iph->next_header = next_header;
    iph->hop_limit = hop_limit ? hop_limit : IPV6_HOP_LIMIT_DEFAULT;
    iph->src = *src;
    iph->dst = *dst;
    return 0;
}

#include "udp.h"

int ipv6_udp_verify_checksum(netbuf_t *nb, const ipv6_addr_t *src, const ipv6_addr_t *dst) {
    if (!nb || !src || !dst) return -1;
    if (netbuf_len(nb) < sizeof(udphdr_t)) return -1;
    udphdr_t *udph = (udphdr_t *)netbuf_data(nb);
    uint16_t udp_len = bnet_ntohs(udph->len);
    if (udp_len < sizeof(udphdr_t) || udp_len > netbuf_len(nb)) return -1;
    uint16_t orig = udph->check;
    if (orig == 0) {
        /* zero checksum not allowed in IPv6 UDP */
        return -1;
    }
    udph->check = 0;
    uint16_t calc = net_csum_udp_ipv6(udph, udp_len, src->bytes, dst->bytes);
    udph->check = orig;
    return (calc == orig) ? 0 : -1;
}
