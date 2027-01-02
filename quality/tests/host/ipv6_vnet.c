#include "ipv6_vnet.h"
#include "ipv6.h"
#include "ipv6_route.h"
#include "ipv6_udp.h"
#include "ndp.h"
#include "icmpv6.h"
#include "checksum.h"
#include "netbuf.h"
#include <bharat/runtime/freestanding_string.h>

static uint16_t vbe16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}
static void vput_be16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}
static uint32_t vbe32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}
static void vput_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}
static void vput_csum(uint8_t *p, uint16_t host_sum) {
    memcpy(p, &host_sum, 2u);
}
static uint16_t v_icmpv6_csum(const uint8_t *data, size_t len,
                              const ipv6_addr_t *src, const ipv6_addr_t *dst) {
    uint32_t sum = ipv6_pseudo_csum_partial(src, dst, IPV6_NH_ICMPV6,
                                             (uint32_t)len, 0u);
    sum = net_csum_partial(data, len, sum);
    return net_csum_finalize(sum);
}
static int v_verify_icmpv6(uint8_t *data, size_t len,
                           const ipv6_addr_t *src, const ipv6_addr_t *dst) {
    if (len < sizeof(icmpv6_hdr_t)) return IPV6_ERR_TRUNCATED;
    icmpv6_hdr_t *h = (icmpv6_hdr_t *)data;
    uint16_t orig = h->checksum;
    if (orig == 0u) return IPV6_ERR_CHECKSUM;
    h->checksum = 0;
    uint16_t calc = v_icmpv6_csum(data, len, src, dst);
    h->checksum = orig;
    return (calc == orig) ? IPV6_OK : IPV6_ERR_CHECKSUM;
}
static void vbuild_ipv6(uint8_t *pkt, const ipv6_addr_t *src,
                        const ipv6_addr_t *dst, uint8_t next_header,
                        uint16_t payload_len, uint8_t hop_limit) {
    memset(pkt, 0, IPV6_HDR_LEN);
    pkt[0] = 0x60u;
    pkt[4] = (uint8_t)(payload_len >> 8);
    pkt[5] = (uint8_t)payload_len;
    pkt[6] = next_header;
    pkt[7] = hop_limit;
    memcpy(pkt + 8u, src->bytes, 16u);
    memcpy(pkt + 24u, dst->bytes, 16u);
}

static int vnet_find_iface_idx(const vnet_device_t *dev, uint32_t if_id) {
    for (int i = 0; i < VNET_MAX_IFACES_PER_DEV; i++) {
        if (dev->ifaces[i].active && dev->ifaces[i].if_id == if_id) return i;
    }
    return -1;
}

static int vnet_find_iface_by_mac(const vnet_network_t *net, uint32_t if_id,
                                  int dev_idx, int *if_idx_out) {
    if (dev_idx < 0 || dev_idx >= VNET_MAX_DEVICES) return -1;
    int idx = vnet_find_iface_idx(&net->devices[dev_idx], if_id);
    if (idx < 0) return -1;
    if (if_idx_out) *if_idx_out = idx;
    return 0;
}

void vnet_init(vnet_network_t *net) {
    if (!net) return;
    memset(net, 0, sizeof(*net));
    net->initialized = 1;
}

int vnet_segment_add(vnet_network_t *net, const char *name, uint32_t mtu) {
    if (!net || !name) return IPV6_ERR_INVALID;
    for (int i = 0; i < VNET_MAX_SEGMENTS; i++) {
        if (!net->segments[i].used) {
            memset(&net->segments[i], 0, sizeof(net->segments[i]));
            net->segments[i].used = 1;
            net->segments[i].mtu = mtu ? mtu : 1500u;
            size_t n = strlen(name);
            if (n >= sizeof(net->segments[i].name)) n = sizeof(net->segments[i].name) - 1u;
            memcpy(net->segments[i].name, name, n);
            return i;
        }
    }
    return IPV6_ERR_NOSPACE;
}

int vnet_device_add(vnet_network_t *net, const char *name, int is_router) {
    if (!net || !name) return IPV6_ERR_INVALID;
    for (int i = 0; i < VNET_MAX_DEVICES; i++) {
        if (!net->devices[i].used) {
            vnet_device_t *dev = &net->devices[i];
            memset(dev, 0, sizeof(*dev));
            dev->used = 1;
            dev->is_router = is_router ? 1 : 0;
            size_t n = strlen(name);
            if (n >= sizeof(dev->name)) n = sizeof(dev->name) - 1u;
            memcpy(dev->name, name, n);
            (void)ipv6_route_table_init(&dev->routes, NULL);
            (void)ipv6_udp_table_init(&dev->udp, NULL);
            return i;
        }
    }
    return IPV6_ERR_NOSPACE;
}

static void v_segment_add_member(vnet_segment_t *seg, int dev_idx, int if_idx) {
    if (!seg || seg->member_count >= VNET_MAX_SEGMENT_MEMBERS) return;
    seg->members[seg->member_count].dev_idx = dev_idx;
    seg->members[seg->member_count].if_idx = if_idx;
    seg->member_count++;
}

static void v_segment_remove_member(vnet_segment_t *seg, int dev_idx, int if_idx) {
    if (!seg) return;
    for (uint32_t i = 0; i < seg->member_count; i++) {
        if (seg->members[i].dev_idx == dev_idx &&
            seg->members[i].if_idx == if_idx) {
            for (uint32_t j = i + 1u; j < seg->member_count; j++) {
                seg->members[j - 1u] = seg->members[j];
            }
            seg->member_count--;
            return;
        }
    }
}

int vnet_iface_add(vnet_network_t *net, int dev_idx, int seg_idx,
                   const uint8_t mac[6], uint32_t mtu, uint32_t *if_id_out) {
    if (!net || !mac || dev_idx < 0 || dev_idx >= VNET_MAX_DEVICES ||
        seg_idx < 0 || seg_idx >= VNET_MAX_SEGMENTS) {
        return IPV6_ERR_INVALID;
    }
    if (!net->devices[dev_idx].used || !net->segments[seg_idx].used) {
        return IPV6_ERR_INVALID;
    }
    vnet_device_t *dev = &net->devices[dev_idx];
    int free_idx = -1;
    for (int i = 0; i < VNET_MAX_IFACES_PER_DEV; i++) {
        if (!dev->ifaces[i].active) { free_idx = i; break; }
    }
    if (free_idx < 0) return IPV6_ERR_LIMIT;
    uint32_t eff_mtu = mtu ? mtu : net->segments[seg_idx].mtu;
    if (eff_mtu > net->segments[seg_idx].mtu) eff_mtu = net->segments[seg_idx].mtu;
    uint32_t if_id = 0u;
    int rc = ipv6_route_iface_add(&dev->routes, mac, eff_mtu, &if_id);
    if (rc != IPV6_OK) return rc;
    vnet_iface_t *iface = &dev->ifaces[free_idx];
    memset(iface, 0, sizeof(*iface));
    iface->active = 1;
    iface->if_id = if_id;
    iface->segment = seg_idx;
    iface->mtu = eff_mtu;
    memcpy(iface->mac, mac, 6u);
    v_segment_add_member(&net->segments[seg_idx], dev_idx, free_idx);
    if (if_id_out) *if_id_out = if_id;
    return IPV6_OK;
}

int vnet_iface_remove(vnet_network_t *net, int dev_idx, uint32_t if_id) {
    if (!net || dev_idx < 0 || dev_idx >= VNET_MAX_DEVICES) {
        return IPV6_ERR_INVALID;
    }
    vnet_device_t *dev = &net->devices[dev_idx];
    int idx = vnet_find_iface_idx(dev, if_id);
    if (idx < 0) return IPV6_ERR_NOTFOUND;
    int seg_idx = dev->ifaces[idx].segment;
    (void)ipv6_route_iface_remove(&dev->routes, if_id);
    v_segment_remove_member(&net->segments[seg_idx], dev_idx, idx);
    memset(&dev->ifaces[idx], 0, sizeof(dev->ifaces[idx]));
    return IPV6_OK;
}

int vnet_addr_add(vnet_network_t *net, int dev_idx, uint32_t if_id,
                  const ipv6_addr_t *addr, uint8_t prefix_len) {
    if (!net || dev_idx < 0 || dev_idx >= VNET_MAX_DEVICES || !addr) {
        return IPV6_ERR_INVALID;
    }
    return ipv6_route_addr_add(&net->devices[dev_idx].routes, if_id, addr,
                               prefix_len, 0u);
}

int vnet_route_add(vnet_network_t *net, int dev_idx, uint32_t if_id,
                   const ipv6_addr_t *prefix, uint8_t prefix_len,
                   const ipv6_addr_t *next_hop, uint32_t metric,
                   uint64_t expiry_ms) {
    if (!net || dev_idx < 0 || dev_idx >= VNET_MAX_DEVICES) {
        return IPV6_ERR_INVALID;
    }
    return ipv6_route_add(&net->devices[dev_idx].routes, if_id, prefix,
                          prefix_len, next_hop, metric, expiry_ms);
}

int vnet_route_remove(vnet_network_t *net, int dev_idx, uint32_t if_id,
                      const ipv6_addr_t *prefix, uint8_t prefix_len) {
    if (!net || dev_idx < 0 || dev_idx >= VNET_MAX_DEVICES) {
        return IPV6_ERR_INVALID;
    }
    return ipv6_route_remove(&net->devices[dev_idx].routes, if_id, prefix,
                             prefix_len);
}

int vnet_tick(vnet_network_t *net, uint64_t now_ms) {
    if (!net) return IPV6_ERR_INVALID;
    net->now_ms = now_ms;
    for (int i = 0; i < VNET_MAX_DEVICES; i++) {
        if (net->devices[i].used) {
            ipv6_route_table_age(&net->devices[i].routes, now_ms);
        }
    }
    return IPV6_OK;
}

void vnet_set_faults(vnet_network_t *net, uint32_t loss_every,
                     uint32_t duplicate_every) {
    if (!net) return;
    net->loss_every = loss_every;
    net->duplicate_every = duplicate_every;
    net->fault_counter = 0u;
}

void vnet_clear_faults(vnet_network_t *net) {
    vnet_set_faults(net, 0u, 0u);
}

static int v_prefix_match(const ipv6_addr_t *addr, const ipv6_addr_t *prefix,
                          uint8_t prefix_len) {
    if (prefix_len > 128u) return 0;
    size_t full = (size_t)(prefix_len / 8u);
    uint8_t rem = (uint8_t)(prefix_len % 8u);
    if (memcmp(addr->bytes, prefix->bytes, full) != 0) return 0;
    if (rem != 0u) {
        uint8_t mask = (uint8_t)(0xFFu << (8u - rem));
        if ((addr->bytes[full] & mask) != (prefix->bytes[full] & mask)) return 0;
    }
    return 1;
}

static int v_expired(uint64_t expiry_ms, uint64_t now_ms) {
    return expiry_ms != 0u && now_ms >= expiry_ms;
}

static int v_iface_addr(const vnet_device_t *dev, uint32_t if_id,
                        uint64_t now_ms, int want_link_local,
                        const ipv6_addr_t *match, ipv6_addr_t *out) {
    int best_idx = -1;
    uint8_t best_len = 0u;
    int fallback = -1;
    for (uint32_t i = 0; i < IPV6_ROUTE_MAX_ADDRESSES; i++) {
        const ipv6_route_addr_t *a = &dev->routes.addresses[i];
        if (!a->valid || a->if_id != if_id) continue;
        if (v_expired(a->expiry_ms, now_ms)) continue;
        if (ipv6_addr_is_multicast(&a->addr) ||
            ipv6_addr_is_unspecified(&a->addr)) continue;
        int ll = ipv6_addr_is_link_local(&a->addr);
        if (want_link_local) {
            if (ll) { if (out) *out = a->addr; return IPV6_OK; }
            continue;
        }
        if (ll) continue;
        if (fallback < 0) fallback = (int)i;
        if (match && v_prefix_match(match, &a->addr, a->prefix_len)) {
            if (best_idx < 0 || a->prefix_len > best_len) {
                best_idx = (int)i;
                best_len = a->prefix_len;
            }
        }
    }
    if (best_idx >= 0) {
        if (out) *out = dev->routes.addresses[best_idx].addr;
        return IPV6_OK;
    }
    if (fallback >= 0) {
        if (out) *out = dev->routes.addresses[fallback].addr;
        return IPV6_OK;
    }
    return IPV6_ERR_ADDR;
}

static int v_address_matches(const vnet_device_t *dev, uint32_t if_id,
                             const ipv6_addr_t *addr, uint64_t now_ms) {
    for (uint32_t i = 0; i < IPV6_ROUTE_MAX_ADDRESSES; i++) {
        const ipv6_route_addr_t *a = &dev->routes.addresses[i];
        if (!a->valid || a->if_id != if_id) continue;
        if (v_expired(a->expiry_ms, now_ms)) continue;
        if (ipv6_addr_equal(&a->addr, addr)) return 1;
    }
    return 0;
}

static int v_solicited_match_device(const vnet_device_t *dev, uint32_t if_id,
                                    const ipv6_addr_t *mc, uint64_t now_ms) {
    for (uint32_t i = 0; i < IPV6_ROUTE_MAX_ADDRESSES; i++) {
        const ipv6_route_addr_t *a = &dev->routes.addresses[i];
        if (!a->valid || a->if_id != if_id) continue;
        if (v_expired(a->expiry_ms, now_ms)) continue;
        ipv6_addr_t sn = ipv6_solicited_node_multicast(&a->addr);
        if (ipv6_addr_equal(&sn, mc)) return 1;
    }
    return 0;
}

static int v_segment_send(vnet_network_t *net, int seg_idx, int src_dev,
                          int src_if_idx, const uint8_t src_mac[6],
                          const uint8_t dst_mac[6], const uint8_t *pkt,
                          size_t len);
static int v_device_ingress(vnet_network_t *net, int dev_idx, int if_idx,
                            int seg_idx, uint8_t *pkt, size_t len,
                            const uint8_t src_mac[6],
                            const uint8_t dst_mac[6]);

static int v_send_ns(vnet_network_t *net, int dev_idx, uint32_t if_id,
                     const ipv6_addr_t *target, const ipv6_addr_t *src,
                     uint64_t now_ms) {
    int if_idx = -1;
    if (vnet_find_iface_by_mac(net, if_id, dev_idx, &if_idx) != 0) {
        return IPV6_ERR_IFACE;
    }
    vnet_iface_t *iface = &net->devices[dev_idx].ifaces[if_idx];
    ipv6_addr_t dst = ipv6_solicited_node_multicast(target);
    uint8_t icmp[32];
    memset(icmp, 0, sizeof(icmp));
    icmp[0] = 135u;
    memcpy(icmp + 8u, target->bytes, 16u);
    icmp[24] = 1u; /* source link-layer option */
    icmp[25] = 1u;
    memcpy(icmp + 26u, iface->mac, 6u);
    uint16_t csum = v_icmpv6_csum(icmp, sizeof(icmp), src, &dst);
    vput_csum(icmp + 2u, csum);
    uint8_t pkt[VNET_MAX_FRAME];
    vbuild_ipv6(pkt, src, &dst, IPV6_NH_ICMPV6, (uint16_t)sizeof(icmp), 255u);
    memcpy(pkt + IPV6_HDR_LEN, icmp, sizeof(icmp));
    uint8_t dst_mac[6] = { 0x33, 0x33, 0xff, 0u, 0u, 0u };
    dst_mac[3] = target->bytes[13];
    dst_mac[4] = target->bytes[14];
    dst_mac[5] = target->bytes[15];
    net->now_ms = now_ms;
    return v_segment_send(net, iface->segment, dev_idx, if_idx, iface->mac,
                          dst_mac, pkt, IPV6_HDR_LEN + sizeof(icmp));
}

static int v_send_na(vnet_network_t *net, int dev_idx, uint32_t if_id,
                     const ipv6_addr_t *target, const ipv6_addr_t *dst,
                     const uint8_t dst_mac[6], uint64_t now_ms) {
    int if_idx = -1;
    if (vnet_find_iface_by_mac(net, if_id, dev_idx, &if_idx) != 0) {
        return IPV6_ERR_IFACE;
    }
    vnet_iface_t *iface = &net->devices[dev_idx].ifaces[if_idx];
    uint8_t icmp[32];
    memset(icmp, 0, sizeof(icmp));
    icmp[0] = 136u;
    icmp[4] = 0x60u; /* solicited + override */
    memcpy(icmp + 8u, target->bytes, 16u);
    icmp[24] = 2u; /* target link-layer option */
    icmp[25] = 1u;
    memcpy(icmp + 26u, iface->mac, 6u);
    uint16_t csum = v_icmpv6_csum(icmp, sizeof(icmp), target, dst);
    vput_csum(icmp + 2u, csum);
    uint8_t pkt[VNET_MAX_FRAME];
    vbuild_ipv6(pkt, target, dst, IPV6_NH_ICMPV6, (uint16_t)sizeof(icmp), 255u);
    memcpy(pkt + IPV6_HDR_LEN, icmp, sizeof(icmp));
    net->now_ms = now_ms;
    return v_segment_send(net, iface->segment, dev_idx, if_idx, iface->mac,
                          dst_mac, pkt, IPV6_HDR_LEN + sizeof(icmp));
}

static int v_handle_ns(vnet_network_t *net, int dev_idx, uint32_t if_id,
                       const uint8_t *icmp, size_t len, const ipv6_addr_t *src,
                       const uint8_t frame_src_mac[6], uint64_t now_ms) {
    vnet_device_t *dev = &net->devices[dev_idx];
    ipv6_addr_t target;
    if (ndp_message_target(icmp, len, &target) != 0) return IPV6_ERR_INVALID;
    uint8_t opt_mac[6];
    int has_ll = (ndp_message_option_mac(icmp, len, 1u, opt_mac) == 0);
    if (ipv6_addr_is_unspecified(src) && has_ll) return IPV6_ERR_INVALID;
    if (!ipv6_addr_is_unspecified(src) && has_ll) {
        (void)ipv6_route_neighbor_add(&dev->routes, if_id, src, opt_mac,
                                      IPV6_NEIGHBOR_REACHABLE, now_ms,
                                      now_ms + 30000u);
    } else if (!ipv6_addr_is_unspecified(src) && frame_src_mac) {
        (void)ipv6_route_neighbor_add(&dev->routes, if_id, src, frame_src_mac,
                                      IPV6_NEIGHBOR_REACHABLE, now_ms,
                                      now_ms + 30000u);
    }
    if (!v_address_matches(dev, if_id, &target, now_ms)) return IPV6_OK;
    ipv6_addr_t reply_dst = *src;
    uint8_t reply_mac[6];
    if (has_ll) memcpy(reply_mac, opt_mac, 6u);
    else if (frame_src_mac) memcpy(reply_mac, frame_src_mac, 6u);
    else return IPV6_ERR_INVALID;
    if (ipv6_addr_is_unspecified(src)) {
        reply_dst = IPV6_ADDR_ALL_NODES_LINK_LOCAL;
        uint8_t all_nodes_mac[6] = { 0x33, 0x33, 0, 0, 0, 1 };
        memcpy(reply_mac, all_nodes_mac, 6u);
    }
    return v_send_na(net, dev_idx, if_id, &target, &reply_dst, reply_mac, now_ms);
}

static int v_handle_na(vnet_network_t *net, int dev_idx, uint32_t if_id,
                       const uint8_t *icmp, size_t len,
                       const uint8_t frame_src_mac[6], uint64_t now_ms) {
    vnet_device_t *dev = &net->devices[dev_idx];
    ipv6_addr_t target;
    if (ndp_message_target(icmp, len, &target) != 0) return IPV6_ERR_INVALID;
    uint8_t opt_mac[6];
    const uint8_t *mac = NULL;
    if (ndp_message_option_mac(icmp, len, 2u, opt_mac) == 0) mac = opt_mac;
    else if (frame_src_mac) mac = frame_src_mac;
    if (!mac) return IPV6_ERR_INVALID;
    return ipv6_route_neighbor_add(&dev->routes, if_id, &target, mac,
                                   IPV6_NEIGHBOR_REACHABLE, now_ms,
                                   now_ms + 30000u);
}

static int v_handle_ra(vnet_network_t *net, int dev_idx, uint32_t if_id,
                       const uint8_t *icmp, size_t len, const ipv6_addr_t *src,
                       uint64_t now_ms) {
    if (ndp_validate_message(icmp, len) != 0) return IPV6_ERR_INVALID;
    if (!ipv6_addr_is_link_local(src)) return IPV6_ERR_SCOPE;
    vnet_device_t *dev = &net->devices[dev_idx];
    if (dev->is_router) return IPV6_OK;
    uint16_t lifetime_s = vbe16(icmp + 6u);
    uint64_t expiry = lifetime_s ? now_ms + (uint64_t)lifetime_s * 1000u : 0u;
    ipv6_addr_t any = IPV6_ADDR_UNSPECIFIED;
    if (lifetime_s == 0u) {
        (void)ipv6_route_remove(&dev->routes, if_id, &any, 0u);
    } else {
        (void)ipv6_route_add(&dev->routes, if_id, &any, 0u, src, 100u, expiry);
    }
    size_t off = 16u;
    while (off < len) {
        uint8_t opt_type = icmp[off];
        uint8_t opt_len = icmp[off + 1u];
        size_t opt_bytes = (size_t)opt_len * 8u;
        if (opt_type == 3u && opt_len == 4u) {
            uint8_t plen = icmp[off + 2u];
            uint32_t valid_lt = vbe32(icmp + off + 4u);
            ipv6_addr_t prefix;
            memcpy(prefix.bytes, icmp + off + 16u, 16u);
            uint64_t pexp = valid_lt ? now_ms + (uint64_t)valid_lt * 1000u : 0u;
            if (plen <= 128u) {
                (void)ipv6_route_add(&dev->routes, if_id, &prefix, plen,
                                     NULL, 10u, pexp);
            }
        }
        off += opt_bytes;
    }
    return IPV6_OK;
}

static int v_send_ptb(vnet_network_t *net, int router_dev, int in_if_idx,
                      const uint8_t *orig_pkt, size_t orig_len,
                      const uint8_t frame_src_mac[6], uint32_t mtu,
                      uint64_t now_ms) {
    vnet_device_t *dev = &net->devices[router_dev];
    vnet_iface_t *in_iface = &dev->ifaces[in_if_idx];
    ipv6_addr_t orig_src;
    memcpy(orig_src.bytes, orig_pkt + 8u, 16u);
    ipv6_addr_t router_src;
    int want_ll = ipv6_addr_is_link_local(&orig_src);
    if (v_iface_addr(dev, in_iface->if_id, now_ms, want_ll, &orig_src,
                     &router_src) != IPV6_OK) {
        if (v_iface_addr(dev, in_iface->if_id, now_ms, 1, NULL,
                         &router_src) != IPV6_OK) {
            return IPV6_ERR_ADDR;
        }
    }
    size_t quote = orig_len < 64u ? orig_len : 64u;
    uint8_t icmp[8u + 64u];
    memset(icmp, 0, sizeof(icmp));
    icmp[0] = ICMPV6_PACKET_TOO_BIG;
    vput_be32(icmp + 4u, mtu);
    memcpy(icmp + 8u, orig_pkt, quote);
    size_t icmp_len = 8u + quote;
    uint16_t csum = v_icmpv6_csum(icmp, icmp_len, &router_src, &orig_src);
    vput_csum(icmp + 2u, csum);
    uint8_t pkt[VNET_MAX_FRAME];
    vbuild_ipv6(pkt, &router_src, &orig_src, IPV6_NH_ICMPV6,
                (uint16_t)icmp_len, 64u);
    memcpy(pkt + IPV6_HDR_LEN, icmp, icmp_len);
    return v_segment_send(net, in_iface->segment, router_dev, in_if_idx,
                          in_iface->mac, frame_src_mac, pkt,
                          IPV6_HDR_LEN + icmp_len);
}

static int v_forward_packet(vnet_network_t *net, int dev_idx, int in_if_idx,
                            uint8_t *pkt, size_t total,
                            const ipv6_addr_t *dst,
                            const uint8_t frame_src_mac[6]) {
    vnet_device_t *dev = &net->devices[dev_idx];
    ipv6_route_result_t rr;
    int rc = ipv6_route_lookup(&dev->routes, dst, 0u, net->now_ms, &rr);
    if (rc != IPV6_OK) {
        dev->dropped_no_route++;
        return rc;
    }
    int egress_idx = vnet_find_iface_idx(dev, rr.if_id);
    if (egress_idx < 0) {
        dev->dropped_no_route++;
        return IPV6_ERR_NOROUTE;
    }
    if ((uint32_t)total > rr.pmtu) {
        return v_send_ptb(net, dev_idx, in_if_idx, pkt, total,
                          frame_src_mac, rr.pmtu, net->now_ms);
    }
    if (pkt[7] <= 1u) return IPV6_OK;
    const ipv6_addr_t *target = dst;
    if (!ipv6_addr_is_unspecified(&rr.next_hop)) target = &rr.next_hop;
    uint8_t next_mac[6];
    if (ipv6_route_neighbor_lookup(&dev->routes, rr.if_id, target,
                                   net->now_ms, next_mac) != IPV6_OK) {
        dev->dropped_no_neighbor++;
        return IPV6_ERR_NEIGHBOR;
    }
    pkt[7] = (uint8_t)(pkt[7] - 1u);
    dev->forwarded++;
    vnet_iface_t *egress = &dev->ifaces[egress_idx];
    return v_segment_send(net, egress->segment, dev_idx, egress_idx,
                          egress->mac, next_mac, pkt, total);
}

static int v_device_ingress(vnet_network_t *net, int dev_idx, int if_idx,
                            int seg_idx, uint8_t *pkt, size_t len,
                            const uint8_t src_mac[6],
                            const uint8_t dst_mac[6]) {
    if (!net || dev_idx < 0 || dev_idx >= VNET_MAX_DEVICES ||
        if_idx < 0 || if_idx >= VNET_MAX_IFACES_PER_DEV || !pkt) {
        return IPV6_ERR_INVALID;
    }
    (void)dst_mac;
    vnet_device_t *dev = &net->devices[dev_idx];
    vnet_iface_t *iface = &dev->ifaces[if_idx];
    if (!dev->used || !iface->active) return IPV6_OK;
    dev->rx_frames++;
    if (len < IPV6_HDR_LEN) { dev->dropped_malformed++; return IPV6_ERR_TRUNCATED; }
    if ((pkt[0] >> 4) != IPV6_VERSION) {
        dev->dropped_malformed++;
        return IPV6_ERR_INVALID;
    }
    uint16_t payload_len = vbe16(pkt + 4u);
    if ((size_t)payload_len > len - IPV6_HDR_LEN) {
        dev->dropped_malformed++;
        return IPV6_ERR_TRUNCATED;
    }
    size_t total = IPV6_HDR_LEN + (size_t)payload_len;
    uint8_t next_header = pkt[6];
    uint8_t hop_limit = pkt[7];
    if (hop_limit == 0u) {
        dev->dropped_malformed++;
        return IPV6_OK;
    }
    ipv6_addr_t src;
    ipv6_addr_t dst;
    memcpy(src.bytes, pkt + 8u, 16u);
    memcpy(dst.bytes, pkt + 24u, 16u);
    uint32_t if_id = iface->if_id;
    int multicast = ipv6_addr_is_multicast(&dst);
    int for_us = 0;
    if (!multicast) {
        uint32_t local_if = 0u;
        int rc = ipv6_route_addr_is_local(&dev->routes, &dst, net->now_ms,
                                          &local_if);
        if (rc == IPV6_OK && (local_if == if_id || local_if == 0u)) for_us = 1;
    } else if (ipv6_addr_equal(&dst, &IPV6_ADDR_ALL_NODES_LINK_LOCAL)) {
        for_us = 1;
    } else if (ipv6_addr_equal(&dst, &IPV6_ADDR_ALL_ROUTERS_LINK_LOCAL)) {
        for_us = dev->is_router;
    } else if (ipv6_addr_is_solicited_node(&dst) &&
               v_solicited_match_device(dev, if_id, &dst, net->now_ms)) {
        for_us = 1;
    }
    if (!for_us) {
        if (dev->is_router && !multicast) {
            return v_forward_packet(net, dev_idx, if_idx, pkt, total,
                                    &dst, src_mac);
        }
        return IPV6_OK;
    }
    dev->rx_ipv6++;
    if (next_header == IPV6_NH_ICMPV6) {
        uint8_t *icmp = pkt + IPV6_HDR_LEN;
        int csum_rc = v_verify_icmpv6(icmp, payload_len, &src, &dst);
        if (csum_rc != IPV6_OK) {
            dev->dropped_checksum++;
            return csum_rc;
        }
        if (payload_len < 4u) {
            dev->dropped_malformed++;
            return IPV6_ERR_TRUNCATED;
        }
        dev->rx_icmpv6++;
        uint8_t type = icmp[0];
        if (type >= 133u && type <= 136u) {
            if (ndp_validate_message(icmp, payload_len) != 0) {
                dev->dropped_malformed++;
                return IPV6_ERR_INVALID;
            }
            if (type == 135u) {
                return v_handle_ns(net, dev_idx, if_id, icmp, payload_len,
                                   &src, src_mac, net->now_ms);
            }
            if (type == 136u) {
                return v_handle_na(net, dev_idx, if_id, icmp, payload_len,
                                   src_mac, net->now_ms);
            }
            if (type == 134u) {
                return v_handle_ra(net, dev_idx, if_id, icmp, payload_len,
                                   &src, net->now_ms);
            }
            return IPV6_OK; /* validated RS */
        }
        if (type == ICMPV6_PACKET_TOO_BIG) {
            if (payload_len < sizeof(icmpv6_hdr_t) + IPV6_HDR_LEN) {
                dev->dropped_malformed++;
                return IPV6_ERR_TRUNCATED;
            }
            const uint8_t *quoted = icmp + sizeof(icmpv6_hdr_t);
            if ((quoted[0] >> 4) != IPV6_VERSION) {
                dev->dropped_malformed++;
                return IPV6_ERR_INVALID;
            }
            uint32_t mtu = vbe32(icmp + 4u);
            if (mtu < IPV6_MIN_MTU) return IPV6_OK;
            ipv6_addr_t quoted_dst;
            memcpy(quoted_dst.bytes, quoted + 24u, 16u);
            (void)ipv6_route_apply_ptb(&dev->routes, &quoted_dst, 0u, mtu,
                                       net->now_ms);
            return IPV6_OK;
        }
        return IPV6_OK;
    }
    if (next_header == IPV6_NH_UDP) {
        dev->rx_udp++;
        netbuf_t nb;
        netbuf_init(&nb);
        uint8_t *p = netbuf_put(&nb, payload_len);
        if (!p) return IPV6_ERR_NOSPACE;
        memcpy(p, pkt + IPV6_HDR_LEN, payload_len);
        int rc = ipv6_udp_table_rx(&dev->udp, &nb, &src, &dst, if_id);
        return rc;
    }
    (void)seg_idx;
    return IPV6_OK;
}

static int v_segment_send(vnet_network_t *net, int seg_idx, int src_dev,
                          int src_if_idx, const uint8_t src_mac[6],
                          const uint8_t dst_mac[6], const uint8_t *pkt,
                          size_t len) {
    if (!net || !pkt || !src_mac || !dst_mac || seg_idx < 0 ||
        seg_idx >= VNET_MAX_SEGMENTS) return IPV6_ERR_INVALID;
    if (len > VNET_MAX_FRAME) return IPV6_ERR_TOO_LARGE;
    vnet_segment_t *seg = &net->segments[seg_idx];
    if (!seg->used) return IPV6_ERR_INVALID;
    net->frames_sent++;
    net->fault_counter++;
    if (net->loss_every != 0u &&
        (net->fault_counter % net->loss_every) == 0u) {
        net->frames_dropped++;
        return IPV6_OK;
    }
    int copies = 1;
    if (net->duplicate_every != 0u &&
        (net->fault_counter % net->duplicate_every) == 0u) {
        copies = 2;
        net->frames_duplicated++;
    }
    int result = IPV6_OK;
    for (int c = 0; c < copies; c++) {
        for (uint32_t m = 0; m < seg->member_count; m++) {
            int dev_idx = seg->members[m].dev_idx;
            int if_idx = seg->members[m].if_idx;
            if (dev_idx < 0 || dev_idx >= VNET_MAX_DEVICES) continue;
            if (if_idx < 0 || if_idx >= VNET_MAX_IFACES_PER_DEV) continue;
            vnet_device_t *dev = &net->devices[dev_idx];
            if (!dev->used || !dev->ifaces[if_idx].active) continue;
            if (dev_idx == src_dev && if_idx == src_if_idx) continue;
            int is_mcast = (dst_mac[0] == 0x33u && dst_mac[1] == 0x33u) ||
                           (dst_mac[0] == 0xFFu && dst_mac[1] == 0xFFu &&
                            dst_mac[2] == 0xFFu && dst_mac[3] == 0xFFu &&
                            dst_mac[4] == 0xFFu && dst_mac[5] == 0xFFu);
            if (!is_mcast && memcmp(dev->ifaces[if_idx].mac, dst_mac, 6u) != 0) {
                continue;
            }
            if (net->rx_depth >= VNET_MAX_RX_DEPTH) return IPV6_ERR_LIMIT;
            uint8_t copy[VNET_MAX_FRAME];
            memcpy(copy, pkt, len);
            net->rx_depth++;
            net->frames_delivered++;
            int rc = v_device_ingress(net, dev_idx, if_idx, seg_idx, copy, len,
                                      src_mac, dst_mac);
            net->rx_depth--;
            if (rc != IPV6_OK) result = rc;
        }
    }
    return result;
}

typedef struct {
    vnet_network_t *net;
    int dev_idx;
    uint32_t if_scope;
    uint64_t now_ms;
} v_tx_ctx_t;

static int v_udp_tx_cb(netbuf_t *nb, const ipv6_addr_t *src,
                       const ipv6_addr_t *dst, void *ctxp) {
    v_tx_ctx_t *ctx = (v_tx_ctx_t *)ctxp;
    if (!ctx || !ctx->net || !nb || !src || !dst) return IPV6_ERR_INVALID;
    vnet_network_t *net = ctx->net;
    if (ctx->dev_idx < 0 || ctx->dev_idx >= VNET_MAX_DEVICES) {
        return IPV6_ERR_INVALID;
    }
    vnet_device_t *dev = &net->devices[ctx->dev_idx];
    if (!dev->used) return IPV6_ERR_INVALID;
    net->now_ms = ctx->now_ms;
    uint16_t udp_len = netbuf_len(nb);
    if (ipv6_addr_is_loopback(dst)) {
        return ipv6_udp_table_rx(&dev->udp, nb, src, dst, 0u);
    }
    uint32_t local_if = 0u;
    if (ipv6_route_addr_is_local(&dev->routes, dst, ctx->now_ms,
                                 &local_if) == IPV6_OK) {
        return ipv6_udp_table_rx(&dev->udp, nb, src, dst, local_if);
    }
    ipv6_route_result_t rr;
    int rc = ipv6_route_lookup(&dev->routes, dst, ctx->if_scope,
                               ctx->now_ms, &rr);
    if (rc != IPV6_OK) return rc;
    if ((uint32_t)udp_len + IPV6_HDR_LEN > rr.pmtu) return IPV6_ERR_MTU;
    if ((size_t)udp_len + IPV6_HDR_LEN > VNET_MAX_FRAME) return IPV6_ERR_TOO_LARGE;
    int if_idx = -1;
    if (vnet_find_iface_by_mac(net, rr.if_id, ctx->dev_idx, &if_idx) != 0) {
        return IPV6_ERR_IFACE;
    }
    const ipv6_addr_t *target = dst;
    if (!ipv6_addr_is_unspecified(&rr.next_hop)) target = &rr.next_hop;
    uint8_t mac[6];
    if (ipv6_route_neighbor_lookup(&dev->routes, rr.if_id, target,
                                   ctx->now_ms, mac) != IPV6_OK) {
        return IPV6_ERR_NEIGHBOR;
    }
    ipv6_hdr_t *h = (ipv6_hdr_t *)netbuf_push(nb, IPV6_HDR_LEN);
    if (!h) return IPV6_ERR_NOSPACE;
    ipv6_set_version_tc_fl(h, 0u, 0u);
    h->payload_len = bnet_htons(udp_len);
    h->next_header = IPV6_NH_UDP;
    h->hop_limit = IPV6_HOP_LIMIT_DEFAULT;
    h->src = *src;
    h->dst = *dst;
    vnet_iface_t *iface = &dev->ifaces[if_idx];
    return v_segment_send(net, iface->segment, ctx->dev_idx, if_idx,
                          iface->mac, mac, netbuf_data(nb), netbuf_len(nb));
}

int vnet_udp_send(vnet_network_t *net, int dev_idx, uint32_t if_scope,
                  const ipv6_addr_t *src_addr, const ipv6_addr_t *dst_addr,
                  uint16_t src_port, uint16_t dst_port,
                  const uint8_t *payload, uint16_t len, uint64_t now_ms) {
    if (!net || !dst_addr || dev_idx < 0 || dev_idx >= VNET_MAX_DEVICES) {
        return IPV6_ERR_INVALID;
    }
    if (!net->devices[dev_idx].used) return IPV6_ERR_INVALID;
    vnet_device_t *dev = &net->devices[dev_idx];
    net->now_ms = now_ms;
    ipv6_addr_t src;
    if (src_addr) {
        src = *src_addr;
    } else if (ipv6_addr_is_loopback(dst_addr)) {
        src = IPV6_ADDR_LOOPBACK;
    } else {
        uint32_t selected_if = 0u;
        int rc = ipv6_route_select_source(&dev->routes, dst_addr, if_scope,
                                          now_ms, &src, &selected_if);
        if (rc != IPV6_OK) return rc;
        if (if_scope == 0u) if_scope = selected_if;
    }
    v_tx_ctx_t ctx;
    ctx.net = net;
    ctx.dev_idx = dev_idx;
    ctx.if_scope = if_scope;
    ctx.now_ms = now_ms;
    return ipv6_udp_send(&src, dst_addr, src_port, dst_port, payload, len,
                         v_udp_tx_cb, &ctx);
}

int vnet_ndp_discover(vnet_network_t *net, int dev_idx, uint32_t if_id,
                      const ipv6_addr_t *target, uint64_t now_ms) {
    if (!net || !target || dev_idx < 0 || dev_idx >= VNET_MAX_DEVICES) {
        return IPV6_ERR_INVALID;
    }
    if (!net->devices[dev_idx].used) return IPV6_ERR_INVALID;
    vnet_device_t *dev = &net->devices[dev_idx];
    net->now_ms = now_ms;
    ipv6_addr_t src;
    uint32_t used_if = 0u;
    int rc = ipv6_route_select_source(&dev->routes, target, if_id, now_ms,
                                      &src, &used_if);
    if (rc != IPV6_OK) return rc;
    rc = v_send_ns(net, dev_idx, if_id, target, &src, now_ms);
    if (rc != IPV6_OK) return rc;
    uint8_t mac[6];
    return ipv6_route_neighbor_lookup(&dev->routes, if_id, target, now_ms, mac);
}

int vnet_router_advertise(vnet_network_t *net, int router_dev, uint32_t if_id,
                          uint16_t lifetime_s, const ipv6_addr_t *prefix,
                          uint8_t prefix_len, uint64_t now_ms) {
    if (!net || router_dev < 0 || router_dev >= VNET_MAX_DEVICES) {
        return IPV6_ERR_INVALID;
    }
    if (prefix && prefix_len > 128u) return IPV6_ERR_INVALID;
    vnet_device_t *dev = &net->devices[router_dev];
    if (!dev->used || !dev->is_router) return IPV6_ERR_INVALID;
    int if_idx = -1;
    if (vnet_find_iface_by_mac(net, if_id, router_dev, &if_idx) != 0) {
        return IPV6_ERR_IFACE;
    }
    vnet_iface_t *iface = &dev->ifaces[if_idx];
    net->now_ms = now_ms;
    ipv6_addr_t src;
    if (v_iface_addr(dev, if_id, now_ms, 1, NULL, &src) != IPV6_OK) {
        return IPV6_ERR_ADDR;
    }
    uint8_t icmp[48];
    size_t icmp_len = prefix ? 48u : 16u;
    memset(icmp, 0, sizeof(icmp));
    icmp[0] = 134u;
    icmp[4] = IPV6_HOP_LIMIT_DEFAULT;
    vput_be16(icmp + 6u, lifetime_s);
    if (prefix) {
        uint8_t *opt = icmp + 16u;
        opt[0] = 3u;
        opt[1] = 4u;
        opt[2] = prefix_len;
        opt[3] = 0xC0u; /* on-link + autonomous */
        uint32_t valid_lt = (uint32_t)lifetime_s * 3u;
        vput_be32(opt + 4u, valid_lt);
        vput_be32(opt + 8u, lifetime_s);
        memcpy(opt + 16u, prefix->bytes, 16u);
    }
    ipv6_addr_t dst = IPV6_ADDR_ALL_NODES_LINK_LOCAL;
    uint16_t csum = v_icmpv6_csum(icmp, icmp_len, &src, &dst);
    vput_csum(icmp + 2u, csum);
    uint8_t pkt[VNET_MAX_FRAME];
    vbuild_ipv6(pkt, &src, &dst, IPV6_NH_ICMPV6, (uint16_t)icmp_len, 255u);
    memcpy(pkt + IPV6_HDR_LEN, icmp, icmp_len);
    uint8_t dst_mac[6] = { 0x33, 0x33, 0, 0, 0, 1 };
    return v_segment_send(net, iface->segment, router_dev, if_idx,
                          iface->mac, dst_mac, pkt, IPV6_HDR_LEN + icmp_len);
}

int vnet_inject_ipv6(vnet_network_t *net, int dev_idx, uint32_t if_id,
                     const uint8_t *packet, size_t len,
                     const uint8_t src_mac[6], const uint8_t dst_mac[6],
                     uint64_t now_ms) {
    if (!net || !packet || !src_mac || !dst_mac) return IPV6_ERR_INVALID;
    if (dev_idx < 0 || dev_idx >= VNET_MAX_DEVICES) return IPV6_ERR_INVALID;
    int if_idx = -1;
    if (vnet_find_iface_by_mac(net, if_id, dev_idx, &if_idx) != 0) {
        return IPV6_ERR_IFACE;
    }
    net->now_ms = now_ms;
    vnet_iface_t *iface = &net->devices[dev_idx].ifaces[if_idx];
    return v_segment_send(net, iface->segment, -1, -1, src_mac, dst_mac,
                          packet, len);
}

int vnet_setup_demo_topology(vnet_network_t *net, uint64_t now_ms,
                             vnet_demo_t *topo) {
    if (!net) return IPV6_ERR_INVALID;
    vnet_init(net);
    net->now_ms = now_ms;
    int seg_a = vnet_segment_add(net, "seg-a", 1500u);
    int seg_b = vnet_segment_add(net, "seg-b", 1500u);
    if (seg_a < 0 || seg_b < 0) return IPV6_ERR_NOSPACE;
    int host_a = vnet_device_add(net, "host-a", 0);
    int host_b = vnet_device_add(net, "host-b", 0);
    int host_c = vnet_device_add(net, "host-c", 0);
    int router = vnet_device_add(net, "router", 1);
    if (host_a < 0 || host_b < 0 || host_c < 0 || router < 0) {
        return IPV6_ERR_NOSPACE;
    }
    uint8_t mac_a[6]   = { 0x02, 0, 0, 0, 0, 0x01 };
    uint8_t mac_b[6]   = { 0x02, 0, 0, 0, 0, 0x02 };
    uint8_t mac_c[6]   = { 0x02, 0, 0, 0, 0, 0x03 };
    uint8_t mac_ra[6]  = { 0x02, 0, 0, 0, 0x01, 0x01 };
    uint8_t mac_rb[6]  = { 0x02, 0, 0, 0, 0x01, 0x02 };
    ipv6_addr_t a_global = { .bytes = { 0x20,0x01,0x0d,0xb8,0,0x01,0,0,0,0,0,0,0,0,0,0x10 } };
    ipv6_addr_t b_global = { .bytes = { 0x20,0x01,0x0d,0xb8,0,0x02,0,0,0,0,0,0,0,0,0,0x20 } };
    ipv6_addr_t c_global = { .bytes = { 0x20,0x01,0x0d,0xb8,0,0x02,0,0,0,0,0,0,0,0,0,0x30 } };
    ipv6_addr_t r_global_a = { .bytes = { 0x20,0x01,0x0d,0xb8,0,0x01,0,0,0,0,0,0,0,0,0,0x01 } };
    ipv6_addr_t r_global_b = { .bytes = { 0x20,0x01,0x0d,0xb8,0,0x02,0,0,0,0,0,0,0,0,0,0x01 } };
    ipv6_addr_t a_prefix = { .bytes = { 0x20,0x01,0x0d,0xb8,0,0x01,0,0,0,0,0,0,0,0,0,0 } };
    ipv6_addr_t b_prefix = { .bytes = { 0x20,0x01,0x0d,0xb8,0,0x02,0,0,0,0,0,0,0,0,0,0 } };
    ipv6_addr_t ll_prefix = { .bytes = { 0xfe,0x80,0,0,0,0,0,0,0,0,0,0,0,0,0,0 } };
    ipv6_addr_t a_link = ipv6_make_link_local_from_mac(mac_a);
    ipv6_addr_t b_link = ipv6_make_link_local_from_mac(mac_b);
    ipv6_addr_t c_link = ipv6_make_link_local_from_mac(mac_c);
    ipv6_addr_t r_link_a = ipv6_make_link_local_from_mac(mac_ra);
    ipv6_addr_t r_link_b = ipv6_make_link_local_from_mac(mac_rb);
    uint32_t a_if = 0u, b_if = 0u, c_if = 0u, r_if_a = 0u, r_if_b = 0u;
    if (vnet_iface_add(net, host_a, seg_a, mac_a, 1500u, &a_if) != IPV6_OK ||
        vnet_iface_add(net, router, seg_a, mac_ra, 1500u, &r_if_a) != IPV6_OK ||
        vnet_iface_add(net, host_b, seg_b, mac_b, 1500u, &b_if) != IPV6_OK ||
        vnet_iface_add(net, host_c, seg_b, mac_c, 1500u, &c_if) != IPV6_OK ||
        vnet_iface_add(net, router, seg_b, mac_rb, 1500u, &r_if_b) != IPV6_OK) {
        return IPV6_ERR_NOSPACE;
    }
    const ipv6_addr_t *host_addrs[] = { &a_link, &a_global, &b_link, &b_global, &c_link, &c_global };
    int host_devs[] = { host_a, host_a, host_b, host_b, host_c, host_c };
    uint32_t host_ifs[] = { a_if, a_if, b_if, b_if, c_if, c_if };
    uint8_t host_plens[] = { 64u, 64u, 64u, 64u, 64u, 64u };
    for (int i = 0; i < 6; i++) {
        if (vnet_addr_add(net, host_devs[i], host_ifs[i], host_addrs[i],
                          host_plens[i]) != IPV6_OK) return IPV6_ERR_NOSPACE;
    }
    if (vnet_addr_add(net, router, r_if_a, &r_link_a, 64u) != IPV6_OK ||
        vnet_addr_add(net, router, r_if_a, &r_global_a, 64u) != IPV6_OK ||
        vnet_addr_add(net, router, r_if_b, &r_link_b, 64u) != IPV6_OK ||
        vnet_addr_add(net, router, r_if_b, &r_global_b, 64u) != IPV6_OK) {
        return IPV6_ERR_NOSPACE;
    }
    if (vnet_route_add(net, host_a, a_if, &ll_prefix, 10u, NULL, 10u, 0u) != IPV6_OK ||
        vnet_route_add(net, host_a, a_if, &a_prefix, 64u, NULL, 10u, 0u) != IPV6_OK ||
        vnet_route_add(net, host_b, b_if, &ll_prefix, 10u, NULL, 10u, 0u) != IPV6_OK ||
        vnet_route_add(net, host_b, b_if, &b_prefix, 64u, NULL, 10u, 0u) != IPV6_OK ||
        vnet_route_add(net, host_c, c_if, &ll_prefix, 10u, NULL, 10u, 0u) != IPV6_OK ||
        vnet_route_add(net, host_c, c_if, &b_prefix, 64u, NULL, 10u, 0u) != IPV6_OK ||
        vnet_route_add(net, router, r_if_a, &ll_prefix, 10u, NULL, 10u, 0u) != IPV6_OK ||
        vnet_route_add(net, router, r_if_a, &a_prefix, 64u, NULL, 10u, 0u) != IPV6_OK ||
        vnet_route_add(net, router, r_if_b, &ll_prefix, 10u, NULL, 10u, 0u) != IPV6_OK ||
        vnet_route_add(net, router, r_if_b, &b_prefix, 64u, NULL, 10u, 0u) != IPV6_OK) {
        return IPV6_ERR_NOSPACE;
    }
    if (topo) {
        memset(topo, 0, sizeof(*topo));
        topo->router_dev = router;
        topo->host_a = host_a;
        topo->host_b = host_b;
        topo->host_c = host_c;
        topo->r_if_a = r_if_a;
        topo->r_if_b = r_if_b;
        topo->a_if = a_if;
        topo->b_if = b_if;
        topo->c_if = c_if;
        topo->r_link_a = r_link_a;
        topo->r_link_b = r_link_b;
        topo->r_global_a = r_global_a;
        topo->r_global_b = r_global_b;
        topo->a_link = a_link;
        topo->a_global = a_global;
        topo->b_link = b_link;
        topo->b_global = b_global;
        topo->c_link = c_link;
        topo->c_global = c_global;
        topo->a_prefix = a_prefix;
        topo->b_prefix = b_prefix;
    }
    return IPV6_OK;
}
