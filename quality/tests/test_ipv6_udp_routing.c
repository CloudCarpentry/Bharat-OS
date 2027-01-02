#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ipv6.h"
#include "ipv6_route.h"
#include "ipv6_udp.h"
#include "ndp.h"
#include "icmpv6.h"
#include "netbuf.h"
#include "checksum.h"
#include "ethernet.h"
#include "ipv4.h"
#include "udp.h"
#include "socket_table.h"
#include "ipv6_vnet.h"

/* ---------------- helpers and independent reference ---------------- */

static ipv6_addr_t addr2001(uint16_t group, uint16_t host) {
    ipv6_addr_t a;
    memset(&a, 0, sizeof(a));
    a.bytes[0] = 0x20; a.bytes[1] = 0x01;
    a.bytes[2] = 0x0d; a.bytes[3] = 0xb8;
    a.bytes[4] = (uint8_t)(group >> 8);
    a.bytes[5] = (uint8_t)group;
    a.bytes[14] = (uint8_t)(host >> 8);
    a.bytes[15] = (uint8_t)host;
    return a;
}

static ipv6_addr_t linklocal(uint8_t last) {
    ipv6_addr_t a;
    memset(&a, 0, sizeof(a));
    a.bytes[0] = 0xfe; a.bytes[1] = 0x80;
    a.bytes[15] = last;
    return a;
}

static uint16_t ref_ipv6_udp_checksum(const ipv6_addr_t *src,
                                      const ipv6_addr_t *dst,
                                      const uint8_t *udp, size_t len) {
    uint32_t sum = 0;
    for (int i = 0; i < 16; i += 2) {
        sum += ((uint32_t)src->bytes[i] << 8) | src->bytes[i + 1];
        sum += ((uint32_t)dst->bytes[i] << 8) | dst->bytes[i + 1];
    }
    sum += (uint32_t)((len >> 16) & 0xffffu);
    sum += (uint32_t)(len & 0xffffu);
    sum += 17u; /* UDP next header */
    for (size_t i = 0; i < len; i += 2) {
        uint16_t word = (uint16_t)((uint16_t)udp[i] << 8);
        if (i + 1u < len) word |= udp[i + 1u];
        sum += word;
    }
    while (sum >> 16) sum = (sum & 0xffffu) + (sum >> 16);
    uint16_t out = (uint16_t)(~sum & 0xffffu);
    return out ? out : 0xffffu;
}

static uint16_t read_be16_bytes(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

typedef struct {
    uint8_t data[2048];
    uint16_t len;
    uint8_t count;
    int fail;
} udp_capture_t;

static int udp_capture_cb(netbuf_t *nb, const ipv6_addr_t *src,
                          const ipv6_addr_t *dst, void *ctx) {
    (void)src; (void)dst;
    udp_capture_t *cap = (udp_capture_t *)ctx;
    if (cap->fail) return IPV6_ERR_INVALID;
    uint16_t len = netbuf_len(nb);
    if (len > sizeof(cap->data)) return IPV6_ERR_TOO_LARGE;
    memcpy(cap->data, netbuf_data(nb), len);
    cap->len = len;
    cap->count++;
    return IPV6_OK;
}

static ipv6_udp_table_t g_udp;
static ipv6_route_table_t g_routes;
static vnet_network_t g_vnet;

/* ---------------- IPv6 UDP transport ---------------- */

static void test_udp_transport_basics_and_errors(void) {
    ipv6_udp_config_t cfg = { .max_endpoints = 3u, .queue_depth = 2u,
                              .pool_size = 3u };
    assert(ipv6_udp_table_init(&g_udp, &cfg) == IPV6_OK);
    ipv6_udp_config_t badcfg = { .max_endpoints = IPV6_UDP_MAX_ENDPOINTS + 1u };
    assert(ipv6_udp_table_init(&g_udp, &badcfg) == IPV6_ERR_LIMIT);
    assert(ipv6_udp_table_init(&g_udp, &cfg) == IPV6_OK);

    ipv6_addr_t src = addr2001(1u, 1u);
    ipv6_addr_t dst = addr2001(1u, 2u);
    ipv6_addr_t other = addr2001(1u, 3u);
    ipv6_addr_t mc = IPV6_ADDR_ALL_NODES_LINK_LOCAL;

    int ep0 = ipv6_udp_table_bind(&g_udp, &dst, 5000u, 1u);
    assert(ep0 >= 0);
    assert(ipv6_udp_table_bind(&g_udp, &dst, 5000u, 1u) == IPV6_ERR_INUSE);
    int ep1 = ipv6_udp_table_bind(&g_udp, &dst, 5000u, 2u);
    assert(ep1 >= 0 && ep1 != ep0);
    int ep2 = ipv6_udp_table_bind(&g_udp, NULL, 6000u, 0u);
    assert(ep2 >= 0);
    assert(ipv6_udp_table_bind(&g_udp, &other, 6001u, 0u) == IPV6_ERR_LIMIT);
    assert(ipv6_udp_table_bind(&g_udp, &mc, 6002u, 0u) == IPV6_ERR_ADDR);
    assert(ipv6_udp_table_bind(&g_udp, NULL, 0u, 0u) == IPV6_ERR_INVALID);

    assert(ipv6_udp_table_lookup(&g_udp, &dst, 5000u, 1u) == ep0);
    assert(ipv6_udp_table_lookup(&g_udp, &dst, 5000u, 2u) == ep1);
    assert(ipv6_udp_table_lookup(&g_udp, &other, 5000u, 3u) == IPV6_ERR_NOTFOUND);
    assert(ipv6_udp_table_lookup(&g_udp, &other, 6000u, 0u) == ep2);

    /* Build, mandatory checksum and size validation. */
    netbuf_t nb;
    assert(ipv6_udp_build_datagram(&nb, &src, &dst, 1234u, 5000u,
                                   (const uint8_t *)"hello", 5u) == IPV6_OK);
    assert(netbuf_len(&nb) == sizeof(udphdr_t) + 5u);
    assert(ipv6_udp_verify_checksum(&nb, &src, &dst) == 0);
    assert(ipv6_udp_build_datagram(&nb, &src, &dst, 1234u, 5000u, NULL,
                                   IPV6_UDP_MAX_PAYLOAD + 1u) == IPV6_ERR_TOO_LARGE);
    assert(ipv6_udp_build_datagram(&nb, &src, &dst, 1234u, 5000u, NULL, 4u) == IPV6_ERR_INVALID);
    ipv6_addr_t unspec = IPV6_ADDR_UNSPECIFIED;
    assert(ipv6_udp_build_datagram(&nb, &unspec, &dst, 1234u, 5000u,
                                   (const uint8_t *)"x", 1u) == IPV6_ERR_ADDR);
    assert(ipv6_udp_build_datagram(&nb, &src, &unspec, 1234u, 5000u,
                                   (const uint8_t *)"x", 1u) == IPV6_ERR_ADDR);
    assert(ipv6_udp_build_datagram(&nb, &src, &dst, 0u, 5000u,
                                   (const uint8_t *)"x", 1u) == IPV6_ERR_INVALID);

    udp_capture_t cap;
    memset(&cap, 0, sizeof(cap));
    assert(ipv6_udp_send(&src, &dst, 4321u, 5000u,
                         (const uint8_t *)"send", 4u,
                         udp_capture_cb, &cap) == IPV6_OK);
    assert(cap.count == 1u && cap.len == sizeof(udphdr_t) + 4u);
    assert(ipv6_udp_send(&src, &dst, 4321u, 5000u,
                         (const uint8_t *)"send", 4u, udp_capture_cb,
                         &(udp_capture_t){ .fail = 1 }) == IPV6_ERR_INVALID);

    /* Receive queues, source/destination reporting, truncation and backpressure. */
    assert(ipv6_udp_build_datagram(&nb, &src, &dst, 7777u, 5000u,
                                   (const uint8_t *)"XYZ", 3u) == IPV6_OK);
    assert(ipv6_udp_table_rx(&g_udp, &nb, &src, &dst, 1u) == IPV6_OK);
    assert(ipv6_udp_build_datagram(&nb, &src, &dst, 7778u, 5000u,
                                   (const uint8_t *)"SECOND", 6u) == IPV6_OK);
    assert(ipv6_udp_table_rx(&g_udp, &nb, &src, &dst, 1u) == IPV6_OK);
    assert(ipv6_udp_build_datagram(&nb, &src, &dst, 7779u, 5000u,
                                   (const uint8_t *)"DROP", 4u) == IPV6_OK);
    assert(ipv6_udp_table_rx(&g_udp, &nb, &src, &dst, 1u) == IPV6_ERR_QUEUE_FULL);
    assert(ipv6_udp_table_queue_count(&g_udp, ep0) == 2);
    assert(ipv6_udp_table_rx_drops(&g_udp) == 1u);

    uint8_t buf[16];
    ipv6_udp_rx_info_t info;
    assert(ipv6_udp_table_recv(&g_udp, ep0, buf, sizeof(buf), &info) == IPV6_OK);
    assert(info.len == 3u && info.copied == 3u && !info.truncated);
    assert(memcmp(buf, "XYZ", 3u) == 0);
    assert(info.src_port == 7777u && info.dst_port == 5000u);
    assert(ipv6_addr_equal(&info.src_addr, &src));
    assert(ipv6_addr_equal(&info.dst_addr, &dst));
    assert(ipv6_udp_table_recv(&g_udp, ep0, buf, 2u, &info) == IPV6_OK);
    assert(info.len == 6u && info.copied == 2u && info.truncated);
    assert(memcmp(buf, "SE", 2u) == 0);
    assert(ipv6_udp_table_recv(&g_udp, ep0, buf, sizeof(buf), &info) == IPV6_ERR_AGAIN);
    assert(ipv6_udp_table_pool_used(&g_udp) == 0);

    /* Zero-length datagram is preserved. */
    assert(ipv6_udp_build_datagram(&nb, &src, &dst, 8888u, 5000u, NULL, 0u) == IPV6_OK);
    assert(ipv6_udp_table_rx(&g_udp, &nb, &src, &dst, 1u) == IPV6_OK);
    assert(ipv6_udp_table_recv(&g_udp, ep0, NULL, 0u, &info) == IPV6_OK);
    assert(info.len == 0u && info.copied == 0u && info.src_port == 8888u);

    /* Bad checksum, zero checksum, malformed lengths and oversized datagrams. */
    assert(ipv6_udp_build_datagram(&nb, &src, &dst, 1111u, 5000u,
                                   (const uint8_t *)"bad", 3u) == IPV6_OK);
    ((uint8_t *)netbuf_data(&nb))[6] ^= 0x01u;
    assert(ipv6_udp_table_rx(&g_udp, &nb, &src, &dst, 1u) == IPV6_ERR_CHECKSUM);
    assert(ipv6_udp_build_datagram(&nb, &src, &dst, 1111u, 5000u,
                                   (const uint8_t *)"bad", 3u) == IPV6_OK);
    ((uint8_t *)netbuf_data(&nb))[6] = 0; ((uint8_t *)netbuf_data(&nb))[7] = 0;
    assert(ipv6_udp_table_rx(&g_udp, &nb, &src, &dst, 1u) == IPV6_ERR_CHECKSUM);

    netbuf_init(&nb);
    udphdr_t *uh = (udphdr_t *)netbuf_put(&nb, sizeof(udphdr_t));
    uh->source = bnet_htons(1u); uh->dest = bnet_htons(5000u);
    uh->len = bnet_htons(7u); uh->check = 0x1234u;
    assert(ipv6_udp_table_rx(&g_udp, &nb, &src, &dst, 1u) == IPV6_ERR_INVALID);
    netbuf_init(&nb);
    uh = (udphdr_t *)netbuf_put(&nb, sizeof(udphdr_t));
    uh->len = bnet_htons(20u);
    assert(ipv6_udp_table_rx(&g_udp, &nb, &src, &dst, 1u) == IPV6_ERR_TRUNCATED);
    netbuf_init(&nb);
    assert(ipv6_udp_table_rx(&g_udp, &nb, &src, &dst, 1u) == IPV6_ERR_TRUNCATED);
    netbuf_init(&nb);
    uint8_t *big = netbuf_put(&nb, (uint16_t)(sizeof(udphdr_t) + IPV6_UDP_MAX_PAYLOAD + 1u));
    assert(big != NULL);
    memset(big, 0, (size_t)(sizeof(udphdr_t) + IPV6_UDP_MAX_PAYLOAD + 1u));
    uh = (udphdr_t *)big;
    uh->len = bnet_htons((uint16_t)(sizeof(udphdr_t) + IPV6_UDP_MAX_PAYLOAD + 1u));
    assert(ipv6_udp_table_rx(&g_udp, &nb, &src, &dst, 1u) == IPV6_ERR_TOO_LARGE);

    /* Unbind frees queued datagrams. */
    assert(ipv6_udp_build_datagram(&nb, &src, &dst, 2222u, 5000u,
                                   (const uint8_t *)"q", 1u) == IPV6_OK);
    assert(ipv6_udp_table_rx(&g_udp, &nb, &src, &dst, 1u) == IPV6_OK);
    assert(ipv6_udp_table_pool_used(&g_udp) == 1);
    assert(ipv6_udp_table_unbind(&g_udp, ep0) == IPV6_OK);
    assert(ipv6_udp_table_pool_used(&g_udp) == 0);
    assert(ipv6_udp_table_recv(&g_udp, ep0, buf, sizeof(buf), &info) == IPV6_ERR_INVALID);
    int ep_reuse = ipv6_udp_table_bind(&g_udp, &dst, 5000u, 1u);
    assert(ep_reuse >= 0);
    printf("PASS: test_udp_transport_basics_and_errors\n");
}

/* ---------------- IPv6 address, route, neighbor and PMTU ---------------- */

static void test_route_address_selection_and_pmtu(void) {
    ipv6_route_config_t cfg = { .max_interfaces = 2u, .max_addresses = 4u,
                                .max_routes = 12u, .max_neighbors = 5u };
    assert(ipv6_route_table_init(&g_routes, &cfg) == IPV6_OK);
    ipv6_route_config_t badcfg = { .max_interfaces = IPV6_ROUTE_MAX_INTERFACES + 1u };
    assert(ipv6_route_table_init(&g_routes, &badcfg) == IPV6_ERR_LIMIT);
    assert(ipv6_route_table_init(&g_routes, &cfg) == IPV6_OK);

    uint8_t mac1[6] = { 0x02, 0, 0, 0, 0, 1 };
    uint8_t mac2[6] = { 0x02, 0, 0, 0, 0, 2 };
    uint32_t if1 = 0u, if2 = 0u, if3 = 0u;
    assert(ipv6_route_iface_add(&g_routes, mac1, 1500u, &if1) == IPV6_OK);
    assert(ipv6_route_iface_add(&g_routes, mac2, 1400u, &if2) == IPV6_OK);
    assert(ipv6_route_iface_add(&g_routes, mac2, 1500u, &if3) == IPV6_ERR_LIMIT);
    assert(ipv6_route_iface_add(&g_routes, mac2, 1000u, &if3) == IPV6_ERR_LIMIT);
    assert(ipv6_route_iface_set_mtu(&g_routes, if2, 1279u) == IPV6_ERR_INVALID);
    assert(ipv6_route_iface_count(&g_routes) == 2);

    ipv6_addr_t ll1 = linklocal(1u), ll2 = linklocal(2u);
    ipv6_addr_t g1 = addr2001(1u, 0x0010u), g2 = addr2001(2u, 0x0010u);
    assert(ipv6_route_addr_add(&g_routes, if1, &ll1, 64u, 0u) == IPV6_OK);
    assert(ipv6_route_addr_add(&g_routes, if1, &g1, 64u, 0u) == IPV6_OK);
    assert(ipv6_route_addr_add(&g_routes, if2, &ll2, 64u, 0u) == IPV6_OK);
    assert(ipv6_route_addr_add(&g_routes, if2, &g2, 64u, 0u) == IPV6_OK);
    assert(ipv6_route_addr_add(&g_routes, if2, &g2, 64u, 0u) == IPV6_OK);
    ipv6_addr_t extra = addr2001(2u, 0x0011u);
    assert(ipv6_route_addr_add(&g_routes, if2, &extra, 64u, 0u) == IPV6_ERR_LIMIT);
    ipv6_addr_t mc = IPV6_ADDR_ALL_NODES_LINK_LOCAL;
    assert(ipv6_route_addr_add(&g_routes, if1, &mc, 64u, 0u) == IPV6_ERR_ADDR);
    ipv6_addr_t unspec = IPV6_ADDR_UNSPECIFIED;
    assert(ipv6_route_addr_add(&g_routes, if1, &unspec, 64u, 0u) == IPV6_ERR_ADDR);
    uint32_t local_if = 0u;
    assert(ipv6_route_addr_is_local(&g_routes, &g1, 0u, &local_if) == IPV6_OK &&
           local_if == if1);
    assert(ipv6_route_addr_is_local(&g_routes, &mc, 0u, NULL) == IPV6_ERR_NOTFOUND);

    ipv6_addr_t anystr = IPV6_ADDR_UNSPECIFIED;
    ipv6_addr_t p1 = addr2001(1u, 0u), p2 = addr2001(2u, 0u);
    ipv6_addr_t p32 = addr2001(0u, 0u);
    ipv6_addr_t p3 = addr2001(3u, 0u);
    ipv6_addr_t p9 = addr2001(9u, 0u);
    ipv6_addr_t llpfx = linklocal(0u);
    assert(ipv6_route_add(&g_routes, if2, &anystr, 0u, &ll2, 100u, 0u) == IPV6_OK);
    assert(ipv6_route_add(&g_routes, if2, &p32, 32u, &ll2, 50u, 0u) == IPV6_OK);
    assert(ipv6_route_add(&g_routes, if1, &p1, 64u, NULL, 10u, 0u) == IPV6_OK);
    assert(ipv6_route_add(&g_routes, if2, &p2, 64u, NULL, 10u, 0u) == IPV6_OK);
    assert(ipv6_route_add(&g_routes, if1, &llpfx, 10u, NULL, 10u, 0u) == IPV6_OK);
    assert(ipv6_route_add(&g_routes, if2, &llpfx, 10u, NULL, 10u, 0u) == IPV6_OK);
    assert(ipv6_route_add(&g_routes, if1, &p3, 48u, NULL, 20u, 0u) == IPV6_OK);
    assert(ipv6_route_add(&g_routes, if2, &p3, 48u, NULL, 10u, 0u) == IPV6_OK);
    assert(ipv6_route_add(&g_routes, if1, &p9, 48u, NULL, 5u, 1000u) == IPV6_OK);
    assert(ipv6_route_count(&g_routes) == 9);

    ipv6_route_result_t rr;
    ipv6_addr_t t1 = addr2001(1u, 0x0055u);
    assert(ipv6_route_lookup(&g_routes, &t1, 0u, 0u, &rr) == IPV6_OK);
    assert(rr.if_id == if1 && rr.prefix_len == 64u && rr.pmtu == 1500u);
    ipv6_addr_t t2 = addr2001(2u, 0x0055u);
    assert(ipv6_route_lookup(&g_routes, &t2, 0u, 0u, &rr) == IPV6_OK);
    assert(rr.if_id == if2 && rr.prefix_len == 64u && rr.pmtu == 1400u);
    ipv6_addr_t t4 = addr2001(4u, 1u);
    assert(ipv6_route_lookup(&g_routes, &t4, 0u, 0u, &rr) == IPV6_OK);
    assert(rr.prefix_len == 32u && rr.if_id == if2);
    ipv6_addr_t t_ext = { .bytes = { 0x20,0x01,0x0d,0xb9,0,0,0,0,0,0,0,0,0,0,0,1 } };
    assert(ipv6_route_lookup(&g_routes, &t_ext, 0u, 0u, &rr) == IPV6_OK);
    assert(rr.prefix_len == 0u && rr.if_id == if2 && rr.metric == 100u);
    ipv6_addr_t t3 = addr2001(3u, 0x55u);
    assert(ipv6_route_lookup(&g_routes, &t3, 0u, 0u, &rr) == IPV6_OK);
    assert(rr.prefix_len == 48u && rr.if_id == if2 && rr.metric == 10u);
    assert(ipv6_route_lookup(&g_routes, &ll2, 0u, 0u, &rr) == IPV6_ERR_SCOPE);
    assert(ipv6_route_lookup(&g_routes, &ll2, if2, 0u, &rr) == IPV6_OK &&
           rr.if_id == if2 && rr.prefix_len == 10u);
    assert(ipv6_route_lookup(&g_routes, &ll2, if1, 0u, &rr) == IPV6_OK &&
           rr.if_id == if1);
    assert(ipv6_route_lookup(&g_routes, &p9, 0u, 500u, &rr) == IPV6_OK);
    assert(rr.prefix_len == 48u);
    assert(ipv6_route_lookup(&g_routes, &p9, 0u, 1000u, &rr) == IPV6_OK);
    assert(rr.prefix_len == 32u); /* expired specific route falls back to /32 */
    ipv6_route_table_age(&g_routes, 1000u);
    assert(ipv6_route_remove(&g_routes, if1, &p9, 48u) == IPV6_ERR_NOTFOUND);

    /* Documented minimal source selection policy. */
    ipv6_addr_t loop = IPV6_ADDR_LOOPBACK;
    ipv6_addr_t selected;
    assert(ipv6_route_select_source(&g_routes, &loop, 0u, 0u, &selected, NULL) == IPV6_OK);
    assert(ipv6_addr_is_loopback(&selected));
    assert(ipv6_route_select_source(&g_routes, &t1, 0u, 0u, &selected, NULL) == IPV6_OK);
    assert(ipv6_addr_equal(&selected, &g1));
    assert(ipv6_route_select_source(&g_routes, &t2, 0u, 0u, &selected, NULL) == IPV6_OK);
    assert(ipv6_addr_equal(&selected, &g2));
    assert(ipv6_route_select_source(&g_routes, &ll2, if2, 0u, &selected, NULL) == IPV6_OK);
    assert(ipv6_addr_equal(&selected, &ll2));
    assert(ipv6_route_select_source(&g_routes, &t_ext, 0u, 0u, &selected, NULL) == IPV6_OK);
    assert(ipv6_addr_equal(&selected, &g2));
    assert(ipv6_route_select_source(&g_routes, &t2, 0u, 0u, &selected, NULL) == IPV6_OK);
    assert(ipv6_route_iface_set_up(&g_routes, if2, 0) == IPV6_OK);
    assert(ipv6_route_select_source(&g_routes, &t2, 0u, 0u, &selected, NULL) == IPV6_ERR_NOROUTE);
    assert(ipv6_route_iface_set_up(&g_routes, if2, 1) == IPV6_OK);

    /* Bounded neighbor cache, expiry and next-hop resolution. */
    uint8_t m1[6] = { 1, 2, 3, 4, 5, 6 };
    uint8_t m2[6] = { 6, 5, 4, 3, 2, 1 };
    uint8_t mac_out[6];
    ipv6_addr_t n1 = addr2001(1u, 0x0020u);
    assert(ipv6_route_neighbor_add(&g_routes, if1, &n1, m1,
                                   IPV6_NEIGHBOR_REACHABLE, 0u, 1000u) == IPV6_OK);
    assert(ipv6_route_neighbor_lookup(&g_routes, if1, &n1, 500u, mac_out) == IPV6_OK);
    assert(memcmp(mac_out, m1, 6u) == 0);
    assert(ipv6_route_neighbor_lookup(&g_routes, if1, &n1, 1000u, mac_out) == IPV6_ERR_NEIGHBOR);
    ipv6_route_table_age(&g_routes, 1000u);
    assert(ipv6_route_neighbor_count(&g_routes) == 0);
    for (uint16_t i = 0; i < 4u; i++) {
        ipv6_addr_t a = addr2001(1u, (uint16_t)(0x21u + i));
        assert(ipv6_route_neighbor_add(&g_routes, if1, &a, m1,
                                       IPV6_NEIGHBOR_PERMANENT, 0u, 0u) == IPV6_OK);
    }
    ipv6_addr_t n5 = addr2001(1u, 0x0025u);
    ipv6_addr_t n6 = addr2001(1u, 0x0026u);
    assert(ipv6_route_neighbor_add(&g_routes, if1, &n5, m1,
                                   IPV6_NEIGHBOR_PERMANENT, 0u, 0u) == IPV6_OK);
    assert(ipv6_route_neighbor_add(&g_routes, if1, &n6, m1,
                                   IPV6_NEIGHBOR_PERMANENT, 0u, 0u) == IPV6_ERR_LIMIT);
    ipv6_addr_t n101 = addr2001(1u, 0x0021u);
    assert(ipv6_route_neighbor_remove(&g_routes, if1, &n101) == IPV6_OK);
    assert(ipv6_route_neighbor_add(&g_routes, if2, &ll2, m2,
                                   IPV6_NEIGHBOR_PERMANENT, 0u, 0u) == IPV6_OK);
    assert(ipv6_route_neighbor_add(&g_routes, if1, &n6, m1,
                                   IPV6_NEIGHBOR_PERMANENT, 0u, 0u) == IPV6_ERR_LIMIT);
    assert(ipv6_route_neighbor_count(&g_routes) == 5);
    assert(ipv6_route_resolve_next_hop(&g_routes, &t_ext, 0u, 0u, &rr, mac_out) == IPV6_OK);
    assert(rr.if_id == if2 && memcmp(mac_out, m2, 6u) == 0);
    assert(ipv6_route_resolve_next_hop(&g_routes, &t1, 0u, 0u, &rr, mac_out) == IPV6_ERR_NEIGHBOR);

    /* PMTU feedback only shrinks and never accepts values below 1280. */
    assert(ipv6_route_apply_ptb(&g_routes, &t1, 0u, 1300u, 0u) == IPV6_OK);
    assert(ipv6_route_lookup(&g_routes, &t1, 0u, 0u, &rr) == IPV6_OK);
    assert(rr.pmtu == 1300u);
    assert(ipv6_route_effective_mtu(&g_routes, &rr) == 1300u);
    assert(ipv6_route_apply_ptb(&g_routes, &t1, 0u, IPV6_MIN_MTU - 1u, 0u) == IPV6_ERR_MTU);
    assert(ipv6_route_apply_ptb(&g_routes, &t1, 0u, 1400u, 0u) == IPV6_OK);
    assert(ipv6_route_lookup(&g_routes, &t1, 0u, 0u, &rr) == IPV6_OK && rr.pmtu == 1300u);

    /* Interface removal invalidates associated addresses/routes/neighbors. */
    assert(ipv6_route_iface_remove(&g_routes, if1) == IPV6_OK);
    assert(ipv6_route_iface_count(&g_routes) == 1);
    assert(ipv6_route_addr_count(&g_routes) == 2);
    assert(ipv6_route_addr_is_local(&g_routes, &g1, 0u, NULL) == IPV6_ERR_NOTFOUND);
    assert(ipv6_route_neighbor_lookup(&g_routes, if1, &n5, 0u, mac_out) == IPV6_ERR_IFACE);
    assert(ipv6_route_lookup(&g_routes, &t1, 0u, 0u, &rr) == IPV6_OK);
    assert(rr.prefix_len == 32u && rr.if_id == if2);
    assert(ipv6_route_remove(&g_routes, if1, &p1, 64u) == IPV6_ERR_NOTFOUND);
    printf("PASS: test_route_address_selection_and_pmtu\n");
}

/* ---------------- independent fixtures ---------------- */

static void test_checksum_and_route_reference_fixtures(void) {
    ipv6_addr_t src = addr2001(0u, 1u);
    ipv6_addr_t dst = addr2001(0u, 2u);
    const char *payload = "Bharat-OS";
    netbuf_t nb;
    assert(ipv6_udp_build_datagram(&nb, &src, &dst, 12345u, 54321u,
                                   (const uint8_t *)payload, 9u) == IPV6_OK);
    const uint8_t *udp = netbuf_data(&nb);
    uint16_t stored_be = read_be16_bytes(udp + 6u);
    assert(stored_be == 0x1a4eu); /* independent fixture */
    uint8_t saved_check[2] = { udp[6], udp[7] };
    ((uint8_t *)udp)[6] = 0u;
    ((uint8_t *)udp)[7] = 0u;
    uint16_t ref_be = ref_ipv6_udp_checksum(&src, &dst, udp, netbuf_len(&nb));
    ((uint8_t *)udp)[6] = saved_check[0];
    ((uint8_t *)udp)[7] = saved_check[1];
    assert(ref_be == stored_be);
    assert(ipv6_udp_verify_checksum(&nb, &src, &dst) == 0);

    /* Longest-prefix route fixture. */
    ipv6_route_table_reset(&g_routes);
    uint8_t mac[6] = { 0x02, 0, 0, 0, 0, 9 };
    uint32_t if1 = 0u, if2 = 0u;
    assert(ipv6_route_iface_add(&g_routes, mac, 1500u, &if1) == IPV6_OK);
    assert(ipv6_route_iface_add(&g_routes, mac, 1280u, &if2) == IPV6_OK);
    ipv6_addr_t any = IPV6_ADDR_UNSPECIFIED;
    ipv6_addr_t p32 = addr2001(0u, 0u);
    ipv6_addr_t p48 = addr2001(3u, 0u);
    ipv6_addr_t p64 = addr2001(1u, 0u);
    ipv6_addr_t gw = linklocal(9u);
    assert(ipv6_route_add(&g_routes, if1, &any, 0u, &gw, 200u, 0u) == IPV6_OK);
    assert(ipv6_route_add(&g_routes, if2, &p32, 32u, NULL, 50u, 0u) == IPV6_OK);
    assert(ipv6_route_add(&g_routes, if1, &p48, 48u, NULL, 20u, 0u) == IPV6_OK);
    assert(ipv6_route_add(&g_routes, if2, &p64, 64u, NULL, 10u, 0u) == IPV6_OK);
    struct { ipv6_addr_t dst; uint32_t if_id; uint8_t plen; uint32_t metric; } fixture[] = {
        { { .bytes = {0x20,0x01,0x0d,0xb8,0,1,0,0,0,0,0,0,0,0,0,7} }, 0u, 64u, 10u },
        { { .bytes = {0x20,0x01,0x0d,0xb8,0,3,0,0,0,0,0,0,0,0,0,7} }, 0u, 48u, 20u },
        { { .bytes = {0x20,0x01,0x0d,0xb8,0,4,0,0,0,0,0,0,0,0,0,7} }, 0u, 32u, 50u },
        { { .bytes = {0x20,0x01,0x0d,0xb9,0,0,0,0,0,0,0,0,0,0,0,7} }, 0u, 0u, 200u }
    };
    fixture[0].if_id = if2;
    fixture[1].if_id = if1;
    fixture[2].if_id = if2;
    fixture[3].if_id = if1;
    for (size_t i = 0; i < sizeof(fixture) / sizeof(fixture[0]); i++) {
        ipv6_route_result_t rr;
        assert(ipv6_route_lookup(&g_routes, &fixture[i].dst, 0u, 0u, &rr) == IPV6_OK);
        assert(rr.if_id == fixture[i].if_id);
        assert(rr.prefix_len == fixture[i].plen);
        assert(rr.metric == fixture[i].metric);
    }
    printf("PASS: test_checksum_and_route_reference_fixtures\n");
}

/* ---------------- virtual network demonstration ---------------- */

static void test_get_mac(const vnet_network_t *vn, int dev, uint32_t if_id,
                         uint8_t out[6]) {
    assert(dev >= 0 && dev < VNET_MAX_DEVICES);
    for (int i = 0; i < VNET_MAX_IFACES_PER_DEV; i++) {
        if (vn->devices[dev].ifaces[i].active &&
            vn->devices[dev].ifaces[i].if_id == if_id) {
            memcpy(out, vn->devices[dev].ifaces[i].mac, 6u);
            return;
        }
    }
    assert(0 && "iface mac not found");
}

static void test_build_icmp_packet(uint8_t *pkt, const ipv6_addr_t *src,
                                   const ipv6_addr_t *dst, uint8_t *icmp,
                                   size_t icmp_len) {
    uint16_t orig_zero = 0u;
    memcpy(icmp + 2u, &orig_zero, 2u);
    uint32_t sum = ipv6_pseudo_csum_partial(src, dst, IPV6_NH_ICMPV6,
                                            (uint32_t)icmp_len, 0u);
    sum = net_csum_partial(icmp, icmp_len, sum);
    uint16_t csum = net_csum_finalize(sum);
    memcpy(icmp + 2u, &csum, 2u);
    memset(pkt, 0, IPV6_HDR_LEN);
    pkt[0] = 0x60u;
    pkt[4] = (uint8_t)(icmp_len >> 8);
    pkt[5] = (uint8_t)icmp_len;
    pkt[6] = IPV6_NH_ICMPV6;
    pkt[7] = 255u;
    memcpy(pkt + 8u, src->bytes, 16u);
    memcpy(pkt + 24u, dst->bytes, 16u);
    memcpy(pkt + IPV6_HDR_LEN, icmp, icmp_len);
}

static void test_vnet_demo_neighbor_routing_and_pmtu(void) {
    vnet_demo_t t;
    assert(vnet_setup_demo_topology(&g_vnet, 1000u, &t) == IPV6_OK);
    int used_devs = 0, used_segs = 0;
    for (int i = 0; i < VNET_MAX_DEVICES; i++) used_devs += g_vnet.devices[i].used;
    for (int i = 0; i < VNET_MAX_SEGMENTS; i++) used_segs += g_vnet.segments[i].used;
    assert(used_devs >= 3 && used_segs == 2);

    int ep_a = ipv6_udp_table_bind(&g_vnet.devices[t.host_a].udp, &t.a_global, 5000u, t.a_if);
    int ep_b = ipv6_udp_table_bind(&g_vnet.devices[t.host_b].udp, &t.b_global, 5000u, t.b_if);
    int ep_c = ipv6_udp_table_bind(&g_vnet.devices[t.host_c].udp, &t.c_global, 5000u, t.c_if);
    int ep_local = ipv6_udp_table_bind(&g_vnet.devices[t.host_a].udp, &t.a_global, 6000u, t.a_if);
    assert(ep_a >= 0 && ep_b >= 0 && ep_c >= 0 && ep_local >= 0);

    /* Local UDP on the same device. */
    assert(vnet_udp_send(&g_vnet, t.host_a, t.a_if, &t.a_global, &t.a_global,
                         5001u, 6000u, (const uint8_t *)"local", 5u, 1000u) == IPV6_OK);
    uint8_t buf[128];
    ipv6_udp_rx_info_t info;
    assert(ipv6_udp_table_recv(&g_vnet.devices[t.host_a].udp, ep_local,
                               buf, sizeof(buf), &info) == IPV6_OK);
    assert(info.len == 5u && memcmp(buf, "local", 5u) == 0);
    assert(ipv6_addr_equal(&info.src_addr, &t.a_global));
    assert(ipv6_addr_equal(&info.dst_addr, &t.a_global));
    assert(info.src_port == 5001u && info.dst_port == 6000u);

    /* Neighbor discovery fills bounded caches on host, router and peer. */
    uint8_t r_a_mac[6], r_b_mac[6], a_mac[6], b_mac[6];
    test_get_mac(&g_vnet, t.router_dev, t.r_if_a, r_a_mac);
    test_get_mac(&g_vnet, t.router_dev, t.r_if_b, r_b_mac);
    test_get_mac(&g_vnet, t.host_a, t.a_if, a_mac);
    test_get_mac(&g_vnet, t.host_b, t.b_if, b_mac);
    assert(vnet_ndp_discover(&g_vnet, t.host_a, t.a_if, &t.r_link_a, 1000u) == IPV6_OK);
    assert(vnet_ndp_discover(&g_vnet, t.host_b, t.b_if, &t.r_link_b, 1000u) == IPV6_OK);
    assert(vnet_ndp_discover(&g_vnet, t.router_dev, t.r_if_a, &t.a_global, 1000u) == IPV6_OK);
    assert(vnet_ndp_discover(&g_vnet, t.router_dev, t.r_if_b, &t.b_global, 1000u) == IPV6_OK);
    assert(vnet_ndp_discover(&g_vnet, t.host_b, t.b_if, &t.c_global, 1000u) == IPV6_OK);
    uint8_t mac_out[6];
    assert(ipv6_route_neighbor_lookup(&g_vnet.devices[t.host_a].routes,
                                      t.a_if, &t.r_link_a, 1000u, mac_out) == IPV6_OK);
    assert(memcmp(mac_out, r_a_mac, 6u) == 0);
    assert(ipv6_route_neighbor_lookup(&g_vnet.devices[t.router_dev].routes,
                                      t.r_if_a, &t.a_link, 1000u, mac_out) == IPV6_OK);
    assert(memcmp(mac_out, a_mac, 6u) == 0);
    assert(ipv6_route_neighbor_lookup(&g_vnet.devices[t.router_dev].routes,
                                      t.r_if_b, &t.b_global, 1000u, mac_out) == IPV6_OK);
    assert(memcmp(mac_out, b_mac, 6u) == 0);
    assert(ipv6_route_neighbor_count(&g_vnet.devices[t.host_a].routes) <= (int)IPV6_ROUTE_MAX_NEIGHBORS);

    /* Router advertisements install expiring default and prefix routes. */
    assert(vnet_router_advertise(&g_vnet, t.router_dev, t.r_if_a, 30u,
                                 &t.a_prefix, 64u, 1000u) == IPV6_OK);
    assert(vnet_router_advertise(&g_vnet, t.router_dev, t.r_if_b, 30u,
                                 &t.b_prefix, 64u, 1000u) == IPV6_OK);
    ipv6_addr_t external = addr2001(0x100u, 1u);
    ipv6_route_result_t rr;
    assert(ipv6_route_lookup(&g_vnet.devices[t.host_a].routes, &external,
                             0u, 1000u, &rr) == IPV6_OK);
    assert(rr.prefix_len == 0u && ipv6_addr_equal(&rr.next_hop, &t.r_link_a));
    assert(ipv6_route_lookup(&g_vnet.devices[t.host_b].routes, &external,
                             0u, 1000u, &rr) == IPV6_OK);
    assert(rr.prefix_len == 0u && ipv6_addr_equal(&rr.next_hop, &t.r_link_b));

    /* Routed UDP from host A on segment A to host B on segment B. */
    assert(vnet_udp_send(&g_vnet, t.host_a, 0u, NULL, &t.b_global, 4000u,
                         5000u, (const uint8_t *)"routed", 6u, 1000u) == IPV6_OK);
    assert(ipv6_udp_table_recv(&g_vnet.devices[t.host_b].udp, ep_b,
                               buf, sizeof(buf), &info) == IPV6_OK);
    assert(info.len == 6u && memcmp(buf, "routed", 6u) == 0);
    assert(ipv6_addr_equal(&info.src_addr, &t.a_global));
    assert(ipv6_addr_equal(&info.dst_addr, &t.b_global));
    assert(info.src_port == 4000u && info.dst_port == 5000u);
    assert(g_vnet.devices[t.router_dev].forwarded > 0u);

    /* Reply path B -> A uses the reverse route and source selection. */
    assert(vnet_udp_send(&g_vnet, t.host_b, 0u, NULL, &t.a_global, 4000u,
                         5000u, (const uint8_t *)"reply", 5u, 1000u) == IPV6_OK);
    assert(ipv6_udp_table_recv(&g_vnet.devices[t.host_a].udp, ep_a,
                               buf, sizeof(buf), &info) == IPV6_OK);
    assert(info.len == 5u && memcmp(buf, "reply", 5u) == 0);
    assert(ipv6_addr_equal(&info.src_addr, &t.b_global));

    /* Same-segment communication between B and C needs no router. */
    assert(vnet_udp_send(&g_vnet, t.host_b, t.b_if, &t.b_global, &t.c_global,
                         4100u, 5000u, (const uint8_t *)"link", 4u, 1000u) == IPV6_OK);
    assert(ipv6_udp_table_recv(&g_vnet.devices[t.host_c].udp, ep_c,
                               buf, sizeof(buf), &info) == IPV6_OK);
    assert(info.len == 4u && memcmp(buf, "link", 4u) == 0);
    assert(ipv6_addr_equal(&info.src_addr, &t.b_global));

    /* PMTU feedback from validated ICMPv6 Packet Too Big. */
    assert(ipv6_route_iface_set_mtu(&g_vnet.devices[t.router_dev].routes,
                                    t.r_if_b, 1280u) == IPV6_OK);
    uint8_t large[1300];
    memset(large, 0x5A, sizeof(large));
    assert(vnet_udp_send(&g_vnet, t.host_a, 0u, &t.a_global, &t.b_global,
                         4001u, 5000u, large, (uint16_t)sizeof(large), 1000u) == IPV6_OK);
    assert(ipv6_udp_table_queue_count(&g_vnet.devices[t.host_b].udp, ep_b) == 0);
    assert(ipv6_route_lookup(&g_vnet.devices[t.host_a].routes, &t.b_global,
                             0u, 1000u, &rr) == IPV6_OK && rr.pmtu == 1280u);
    assert(vnet_udp_send(&g_vnet, t.host_a, 0u, &t.a_global, &t.b_global,
                         4001u, 5000u, large, (uint16_t)sizeof(large), 1000u) == IPV6_ERR_MTU);
    uint8_t fit[1232];
    memset(fit, 0x33, sizeof(fit));
    assert(vnet_udp_send(&g_vnet, t.host_a, 0u, &t.a_global, &t.b_global,
                         4002u, 5000u, fit, (uint16_t)sizeof(fit), 1000u) == IPV6_OK);
    assert(ipv6_udp_table_recv(&g_vnet.devices[t.host_b].udp, ep_b,
                               buf, sizeof(buf), &info) == IPV6_OK);
    assert(info.len == sizeof(fit) && info.truncated == 1u);

    /* Oversized datagram rejected whole before transmit. */
    uint8_t too_big[IPV6_UDP_MAX_PAYLOAD + 1u];
    memset(too_big, 0x11, sizeof(too_big));
    assert(vnet_udp_send(&g_vnet, t.host_a, 0u, &t.a_global, &t.b_global,
                         4003u, 5000u, too_big, (uint16_t)sizeof(too_big), 1000u) == IPV6_ERR_TOO_LARGE);

    /* Invalid checksum on a device endpoint table is rejected before queueing. */
    netbuf_t nb;
    assert(ipv6_udp_build_datagram(&nb, &t.b_global, &t.c_global, 1u, 5000u,
                                   (const uint8_t *)"bad", 3u) == IPV6_OK);
    ((uint8_t *)netbuf_data(&nb))[6] ^= 0x80u;
    assert(ipv6_udp_table_rx(&g_vnet.devices[t.host_c].udp, &nb, &t.b_global,
                             &t.c_global, t.c_if) == IPV6_ERR_CHECKSUM);
    assert(ipv6_udp_table_queue_count(&g_vnet.devices[t.host_c].udp, ep_c) == 0);

    /* Malformed Neighbor Discovery packets are rejected with valid checksums. */
    uint8_t router_mac[6];
    test_get_mac(&g_vnet, t.router_dev, t.r_if_a, router_mac);
    uint8_t src_mac[6] = { 0x02, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE };
    uint8_t icmp[64];
    uint8_t pkt[VNET_MAX_FRAME];
    uint32_t nei_before = (uint32_t)ipv6_route_neighbor_count(
        &g_vnet.devices[t.router_dev].routes);

    memset(icmp, 0, sizeof(icmp));
    icmp[0] = 135u; /* NS with multicast target */
    ipv6_addr_t mc = IPV6_ADDR_ALL_NODES_LINK_LOCAL;
    memcpy(icmp + 8u, mc.bytes, 16u);
    test_build_icmp_packet(pkt, &t.a_link, &t.r_link_a, icmp, 24u);
    assert(vnet_inject_ipv6(&g_vnet, t.host_a, t.a_if, pkt, IPV6_HDR_LEN + 24u,
                            src_mac, router_mac, 1000u) == IPV6_ERR_INVALID);

    memset(icmp, 0, sizeof(icmp));
    icmp[0] = 135u; /* NS with zero-length source link-layer option */
    memcpy(icmp + 8u, t.r_link_a.bytes, 16u);
    icmp[24] = 1u; icmp[25] = 0u;
    test_build_icmp_packet(pkt, &t.a_link, &t.r_link_a, icmp, 32u);
    assert(vnet_inject_ipv6(&g_vnet, t.host_a, t.a_if, pkt, IPV6_HDR_LEN + 32u,
                            src_mac, router_mac, 1000u) == IPV6_ERR_INVALID);

    memset(icmp, 0, sizeof(icmp));
    icmp[0] = 136u; /* NA with unspecified target */
    test_build_icmp_packet(pkt, &t.a_link, &t.r_link_a, icmp, 24u);
    assert(vnet_inject_ipv6(&g_vnet, t.host_a, t.a_if, pkt, IPV6_HDR_LEN + 24u,
                            src_mac, router_mac, 1000u) == IPV6_ERR_INVALID);

    uint8_t a_mac2[6];
    test_get_mac(&g_vnet, t.host_a, t.a_if, a_mac2);
    memset(icmp, 0, sizeof(icmp));
    icmp[0] = 134u; /* RA with wrong prefix option length */
    icmp[4] = 64u;
    icmp[16] = 3u; icmp[17] = 1u; icmp[18] = 64u;
    test_build_icmp_packet(pkt, &t.r_link_a, &t.a_global, icmp, 24u);
    assert(vnet_inject_ipv6(&g_vnet, t.host_a, t.a_if, pkt, IPV6_HDR_LEN + 24u,
                            router_mac, a_mac2, 1000u) == IPV6_ERR_INVALID);
    assert((uint32_t)ipv6_route_neighbor_count(&g_vnet.devices[t.router_dev].routes) == nei_before);
    assert(ipv6_route_neighbor_lookup(&g_vnet.devices[t.router_dev].routes,
                                      t.r_if_a, &t.a_link, 1000u, mac_out) == IPV6_OK);
    assert(memcmp(mac_out, a_mac, 6u) == 0);

    /* Section 4: fault injection and backpressure. */
    vnet_set_faults(&g_vnet, 2u, 0u);
    for (uint8_t i = 0; i < 4u; i++) {
        uint8_t p[1] = { (uint8_t)('a' + i) };
        assert(vnet_udp_send(&g_vnet, t.host_b, t.b_if, &t.b_global, &t.c_global,
                             (uint16_t)(4200u + i), 5000u, p, 1u, 1000u) == IPV6_OK);
    }
    assert(ipv6_udp_table_queue_count(&g_vnet.devices[t.host_c].udp, ep_c) == 2);
    assert(ipv6_udp_table_recv(&g_vnet.devices[t.host_c].udp, ep_c, buf, sizeof(buf), &info) == IPV6_OK);
    assert(buf[0] == 'a');
    assert(ipv6_udp_table_recv(&g_vnet.devices[t.host_c].udp, ep_c, buf, sizeof(buf), &info) == IPV6_OK);
    assert(buf[0] == 'c');
    vnet_clear_faults(&g_vnet);

    vnet_set_faults(&g_vnet, 0u, 1u);
    assert(vnet_udp_send(&g_vnet, t.host_b, t.b_if, &t.b_global, &t.c_global,
                         4300u, 5000u, (const uint8_t *)"dup", 3u, 1000u) == IPV6_OK);
    assert(ipv6_udp_table_queue_count(&g_vnet.devices[t.host_c].udp, ep_c) == 2);
    for (int i = 0; i < 2; i++) {
        assert(ipv6_udp_table_recv(&g_vnet.devices[t.host_c].udp, ep_c, buf, sizeof(buf), &info) == IPV6_OK);
        assert(info.len == 3u && memcmp(buf, "dup", 3u) == 0);
    }
    vnet_clear_faults(&g_vnet);

    /* Queue exhaustion: bounded depth with explicit backpressure. */
    for (int i = 0; i < 4; i++) {
        uint8_t p[2] = { (uint8_t)('A' + i), 0u };
        assert(vnet_udp_send(&g_vnet, t.host_b, t.b_if, &t.b_global, &t.c_global,
                             (uint16_t)(4400u + i), 5000u, p, 2u, 1000u) == IPV6_OK);
    }
    assert(vnet_udp_send(&g_vnet, t.host_b, t.b_if, &t.b_global, &t.c_global,
                         4499u, 5000u, (const uint8_t *)"XX", 2u, 1000u) == IPV6_ERR_QUEUE_FULL);
    for (int i = 0; i < 4; i++) {
        assert(ipv6_udp_table_recv(&g_vnet.devices[t.host_c].udp, ep_c, buf, sizeof(buf), &info) == IPV6_OK);
        assert(buf[0] == (uint8_t)('A' + i));
    }
    assert(ipv6_udp_table_recv(&g_vnet.devices[t.host_c].udp, ep_c, buf, sizeof(buf), &info) == IPV6_ERR_AGAIN);
    assert(ipv6_udp_table_rx_drops(&g_vnet.devices[t.host_c].udp) >= 1u);
    assert(ipv6_udp_table_pool_used(&g_vnet.devices[t.host_c].udp) == 0);
    printf("PASS: test_vnet_demo_neighbor_routing_and_pmtu\n");
}

static int g_v4_count;
static uint8_t g_v4_buf[64];
static uint16_t g_v4_len;
static void test_v4_cb(int id, uint32_t src_ip, uint16_t src_port,
                       const uint8_t *data, uint16_t len) {
    (void)id; (void)src_ip; (void)src_port;
    g_v4_count++;
    g_v4_len = len;
    if (len <= sizeof(g_v4_buf)) memcpy(g_v4_buf, data, len);
}

static void test_expiry_interface_removal_and_dualstack(void) {
    vnet_demo_t t;
    assert(vnet_setup_demo_topology(&g_vnet, 1000u, &t) == IPV6_OK);
    assert(vnet_router_advertise(&g_vnet, t.router_dev, t.r_if_a, 2u,
                                 &t.a_prefix, 64u, 1000u) == IPV6_OK);
    ipv6_addr_t external = addr2001(0x100u, 1u);
    ipv6_route_result_t rr;
    assert(ipv6_route_lookup(&g_vnet.devices[t.host_a].routes, &external,
                             0u, 1000u, &rr) == IPV6_OK);
    assert(ipv6_route_lookup(&g_vnet.devices[t.host_a].routes, &external,
                             0u, 3001u, &rr) == IPV6_ERR_NOROUTE);
    assert(vnet_tick(&g_vnet, 3001u) == IPV6_OK);
    assert(ipv6_route_lookup(&g_vnet.devices[t.host_a].routes, &external,
                             0u, 3001u, &rr) == IPV6_ERR_NOROUTE);

    /* Router route expiry. */
    assert(vnet_route_add(&g_vnet, t.router_dev, t.r_if_b, &t.b_prefix, 64u,
                          NULL, 10u, 2000u) == IPV6_OK);
    assert(ipv6_route_lookup(&g_vnet.devices[t.router_dev].routes, &t.b_global,
                             0u, 1000u, &rr) == IPV6_OK);
    assert(vnet_tick(&g_vnet, 2001u) == IPV6_OK);
    assert(ipv6_route_lookup(&g_vnet.devices[t.router_dev].routes, &t.b_global,
                             0u, 2001u, &rr) == IPV6_ERR_NOROUTE);

    /* Interface removal invalidates addresses, routes and neighbors. */
    assert(vnet_setup_demo_topology(&g_vnet, 1000u, &t) == IPV6_OK);
    assert(vnet_ndp_discover(&g_vnet, t.host_a, t.a_if, &t.r_link_a, 1000u) == IPV6_OK);
    assert(vnet_ndp_discover(&g_vnet, t.router_dev, t.r_if_b, &t.b_global, 1000u) == IPV6_OK);
    assert(vnet_router_advertise(&g_vnet, t.router_dev, t.r_if_a, 30u,
                                 &t.a_prefix, 64u, 1000u) == IPV6_OK);
    uint8_t mac_out[6];
    assert(ipv6_route_neighbor_lookup(&g_vnet.devices[t.host_a].routes, t.a_if,
                                      &t.r_link_a, 1000u, mac_out) == IPV6_OK);
    assert(ipv6_route_lookup(&g_vnet.devices[t.host_a].routes, &external,
                             0u, 1000u, &rr) == IPV6_OK);
    assert(vnet_iface_remove(&g_vnet, t.router_dev, t.r_if_b) == IPV6_OK);
    assert(ipv6_route_iface_count(&g_vnet.devices[t.router_dev].routes) == 1);
    assert(ipv6_route_addr_is_local(&g_vnet.devices[t.router_dev].routes,
                                    &t.r_global_b, 1000u, NULL) == IPV6_ERR_NOTFOUND);
    assert(ipv6_route_lookup(&g_vnet.devices[t.router_dev].routes, &t.b_global,
                             0u, 1000u, &rr) == IPV6_ERR_NOROUTE);
    assert(ipv6_route_neighbor_lookup(&g_vnet.devices[t.router_dev].routes,
                                      t.r_if_b, &t.b_global, 1000u, mac_out) == IPV6_ERR_IFACE);
    assert(ipv6_route_remove(&g_vnet.devices[t.router_dev].routes, t.r_if_b,
                              &t.b_prefix, 64u) == IPV6_ERR_NOTFOUND);
    assert(vnet_iface_remove(&g_vnet, t.host_a, t.a_if) == IPV6_OK);
    assert(ipv6_route_neighbor_count(&g_vnet.devices[t.host_a].routes) == 0);
    assert(ipv6_route_addr_is_local(&g_vnet.devices[t.host_a].routes,
                                    &t.a_global, 1000u, NULL) == IPV6_ERR_NOTFOUND);
    assert(ipv6_route_lookup(&g_vnet.devices[t.host_a].routes, &external,
                             0u, 1000u, &rr) == IPV6_ERR_NOROUTE);

    /* Independent IPv4 and IPv6 state on the same numeric port. */
    socket_table_init();
    ipv4_set_local_ip(IPV4_ADDR(10, 0, 0, 1));
    udp_set_output_hook(NULL, NULL);
    g_v4_count = 0; g_v4_len = 0u;
    int sock = socket_create();
    assert(sock >= 0);
    assert(socket_bind(sock, IPV4_ADDR(10, 0, 0, 1), 5000u) == 0);
    assert(socket_set_rx_callback(sock, test_v4_cb) == 0);
    assert(udp_tx(sock, IPV4_ADDR(10, 0, 0, 1), 5000u,
                  (const uint8_t *)"v4", 2u) == 0);
    assert(g_v4_count == 1 && g_v4_len == 2u && memcmp(g_v4_buf, "v4", 2u) == 0);

    assert(vnet_setup_demo_topology(&g_vnet, 1000u, &t) == IPV6_OK);
    int ep = ipv6_udp_table_bind(&g_vnet.devices[t.host_a].udp, &t.a_global,
                                 5000u, t.a_if);
    assert(ep >= 0);
    assert(vnet_udp_send(&g_vnet, t.host_a, t.a_if, &t.a_global, &t.a_global,
                         5001u, 5000u, (const uint8_t *)"v6", 2u, 1000u) == IPV6_OK);
    assert(g_v4_count == 1);
    uint8_t buf[16];
    ipv6_udp_rx_info_t info;
    assert(ipv6_udp_table_recv(&g_vnet.devices[t.host_a].udp, ep, buf, sizeof(buf), &info) == IPV6_OK);
    assert(info.len == 2u && memcmp(buf, "v6", 2u) == 0);
    assert(udp_tx(sock, IPV4_ADDR(10, 0, 0, 1), 5000u,
                  (const uint8_t *)"v4b", 3u) == 0);
    assert(g_v4_count == 2 && g_v4_len == 3u && memcmp(g_v4_buf, "v4b", 3u) == 0);
    assert(ipv6_udp_table_queue_count(&g_vnet.devices[t.host_a].udp, ep) == 0);
    assert(socket_close(sock) == 0);
    assert(ipv6_udp_table_unbind(&g_vnet.devices[t.host_a].udp, ep) == IPV6_OK);
    ipv4_set_local_ip(0u);
    printf("PASS: test_expiry_interface_removal_and_dualstack\n");
}

static uint32_t rng_next(uint32_t *state) {
    uint32_t x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

static ipv6_addr_t rand_unicast(uint32_t r) {
    ipv6_addr_t a;
    memset(&a, 0, sizeof(a));
    a.bytes[0] = 0x20; a.bytes[1] = 0x01;
    a.bytes[2] = 0x0d; a.bytes[3] = 0xb8;
    a.bytes[12] = (uint8_t)(r >> 24);
    a.bytes[13] = (uint8_t)(r >> 16);
    a.bytes[14] = (uint8_t)(r >> 8);
    a.bytes[15] = (uint8_t)r;
    if (ipv6_addr_is_unspecified(&a)) a.bytes[15] = 1u;
    return a;
}

static int rand_tx_ok(netbuf_t *nb, const ipv6_addr_t *src,
                      const ipv6_addr_t *dst, void *ctx) {
    (void)nb; (void)src; (void)dst; (void)ctx;
    return IPV6_OK;
}

static void test_malformed_packet_iterations(void) {
    static ipv6_udp_table_t mal_udp;
    ipv6_udp_config_t ucfg = { .max_endpoints = 1u, .queue_depth = 1u,
                               .pool_size = 1u };
    assert(ipv6_udp_table_init(&mal_udp, &ucfg) == IPV6_OK);
    assert(ipv6_udp_table_bind(&mal_udp, NULL, 5000u, 0u) >= 0);
    ndp_init();
    ipv6_addr_t local = addr2001(1u, 0x0010u);
    (void)ipv6_set_local_addr(&local);
    ipv6_addr_t src = addr2001(1u, 1u);
    ipv6_addr_t dst = local;
    uint8_t raw[256];
    uint32_t state = 0xC0FFEE01u;
    const uint8_t nhs[6] = { 17u, 58u, 0u, 44u, 60u, 59u };
    for (uint32_t i = 0; i < 100000u; i++) {
        uint32_t r = rng_next(&state);
        size_t len = (size_t)(r % sizeof(raw));
        for (size_t j = 0; j < len; j++) {
            raw[j] = (uint8_t)rng_next(&state);
        }
        if (len >= 40u && (i % 4u) == 0u) {
            raw[0] = 0x60u;
            raw[4] = 0u;
            raw[5] = (uint8_t)(len - 40u);
            raw[6] = nhs[(i / 4u) % 6u];
            raw[7] = 64u;
            if ((i % 8u) == 0u) memcpy(raw + 24u, local.bytes, 16u);
        }
        netbuf_t nb;
        netbuf_init(&nb);
        if (len > 0u) {
            uint8_t *p = netbuf_put(&nb, (uint16_t)len);
            assert(p != NULL);
            memcpy(p, raw, len);
        }
        (void)ipv6_rx(&nb);
        assert(ndp_validate_message(raw, len) == 0 || ndp_validate_message(raw, len) == -1);
        if ((i % 16u) == 0u && len >= 8u) {
            netbuf_t ndp_nb;
            netbuf_init(&ndp_nb);
            uint8_t *p = netbuf_put(&ndp_nb, (uint16_t)len);
            assert(p != NULL);
            memcpy(p, raw, len);
            switch (i % 4u) {
                case 0: (void)ndp_process_ns(&ndp_nb, &src, &dst); break;
                case 1: (void)ndp_process_na(&ndp_nb, &src, &dst); break;
                case 2: (void)ndp_process_ra(&ndp_nb, &src, &dst); break;
                default: (void)ndp_process_rs(&ndp_nb, &src, &dst); break;
            }
        }
        netbuf_t udp_nb;
        netbuf_init(&udp_nb);
        if (len > 0u) {
            uint8_t *p = netbuf_put(&udp_nb, (uint16_t)len);
            assert(p != NULL);
            memcpy(p, raw, len);
        }
        int urc = ipv6_udp_table_rx(&mal_udp, &udp_nb, &src, &dst, 1u);
        (void)urc;
        if (ipv6_udp_table_queue_count(&mal_udp, 0) > 0) {
            uint8_t out[16];
            ipv6_udp_rx_info_t info;
            assert(ipv6_udp_table_recv(&mal_udp, 0, out, sizeof(out), &info) == IPV6_OK);
        }
        if ((i % 1000u) == 0u) {
            assert(ipv6_udp_table_endpoint_count(&mal_udp) <= 1);
            assert(ipv6_udp_table_pool_used(&mal_udp) <= 1);
            assert(ndp_neighbor_count() <= NDP_CACHE_SIZE);
        }
    }
    printf("PASS: test_malformed_packet_iterations (100000)\n");
}

static void test_randomized_datagram_routing_lifecycle(void) {
    static ipv6_route_table_t lr;
    static ipv6_udp_table_t lu;
    ipv6_route_config_t rcfg = { .max_interfaces = 4u, .max_addresses = 8u,
                                 .max_routes = 16u, .max_neighbors = 8u };
    ipv6_udp_config_t ucfg = { .max_endpoints = 6u, .queue_depth = 2u,
                               .pool_size = 6u };
    assert(ipv6_route_table_init(&lr, &rcfg) == IPV6_OK);
    assert(ipv6_udp_table_init(&lu, &ucfg) == IPV6_OK);
    uint32_t if_ids[4] = { 0, 0, 0, 0 };
    int if_active[4] = { 0, 0, 0, 0 };
    uint32_t live = 0u;
    uint64_t now = 1000u;
    uint32_t state = 0x13579BDFu;
    const uint8_t plens[5] = { 0u, 32u, 48u, 64u, 128u };
    for (uint32_t i = 0; i < 20000u; i++) {
        uint32_t r = rng_next(&state);
        uint32_t op = r % 10u;
        if (op == 0u) {
            if (((r >> 4) & 1u) || live == 0u) {
                if (live < 4u) {
                    for (int s = 0; s < 4; s++) {
                        if (!if_active[s]) {
                            uint8_t mac[6] = { 0x02, 0, 0, 0, (uint8_t)s, (uint8_t)r };
                            uint32_t id = 0u;
                            int rc = ipv6_route_iface_add(&lr, mac, 1280u + (r & 0x3FFu), &id);
                            if (rc == IPV6_OK) {
                                if_active[s] = 1;
                                if_ids[s] = id;
                                live++;
                            }
                            break;
                        }
                    }
                }
            } else {
                uint32_t pick = (r >> 8) % 4u;
                if (if_active[pick]) {
                    (void)ipv6_route_iface_remove(&lr, if_ids[pick]);
                    if_active[pick] = 0;
                    live--;
                }
            }
        } else if (op == 1u) {
            for (int s = 0; s < 4; s++) {
                if (if_active[s]) {
                    ipv6_addr_t a = rand_unicast(rng_next(&state));
                    uint8_t plen = (uint8_t)((r >> 8) % 129u);
                    uint64_t exp = ((r >> 16) & 1u) ? now + ((r >> 20) % 500u) : 0u;
                    int rc = ipv6_route_addr_add(&lr, if_ids[s], &a, plen, exp);
                    assert(rc == IPV6_OK || rc == IPV6_ERR_LIMIT ||
                           rc == IPV6_ERR_INVALID || rc == IPV6_ERR_IFACE ||
                           rc == IPV6_ERR_ADDR);
                    break;
                }
            }
        } else if (op == 2u) {
            for (uint32_t a = 0; a < IPV6_ROUTE_MAX_ADDRESSES; a++) {
                if (lr.addresses[a].valid) {
                    ipv6_addr_t ad = lr.addresses[a].addr;
                    uint32_t id = lr.addresses[a].if_id;
                    uint8_t plen = lr.addresses[a].prefix_len;
                    int rc = ipv6_route_addr_remove(&lr, id, &ad, plen);
                    assert(rc == IPV6_OK || rc == IPV6_ERR_NOTFOUND || rc == IPV6_ERR_INVALID);
                    break;
                }
            }
        } else if (op == 3u) {
            for (int s = 0; s < 4; s++) {
                if (if_active[s]) {
                    ipv6_addr_t pfx = rand_unicast(rng_next(&state));
                    uint8_t plen = plens[(r >> 4) % 5u];
                    ipv6_addr_t nh = linklocal((uint8_t)(r >> 8));
                    const ipv6_addr_t *nhp = ((r >> 12) & 1u) ? &nh : NULL;
                    uint32_t metric = (r >> 16) % 100u;
                    uint64_t exp = ((r >> 20) & 1u) ? now + ((r >> 24) % 700u) : 0u;
                    int rc = ipv6_route_add(&lr, if_ids[s], &pfx, plen, nhp, metric, exp);
                    assert(rc == IPV6_OK || rc == IPV6_ERR_LIMIT ||
                           rc == IPV6_ERR_INVALID || rc == IPV6_ERR_IFACE ||
                           rc == IPV6_ERR_ADDR);
                    break;
                }
            }
        } else if (op == 4u) {
            for (uint32_t idx = 0; idx < IPV6_ROUTE_MAX_ROUTES; idx++) {
                if (lr.routes[idx].valid) {
                    ipv6_route_entry_t re = lr.routes[idx];
                    int rc = ipv6_route_remove(&lr, re.if_id, &re.prefix, re.prefix_len);
                    assert(rc == IPV6_OK || rc == IPV6_ERR_NOTFOUND);
                    break;
                }
            }
        } else if (op == 5u) {
            for (int s = 0; s < 4; s++) {
                if (if_active[s]) {
                    ipv6_addr_t na = rand_unicast(rng_next(&state));
                    uint8_t mac[6] = { 0x02, 1, 2, 3, 4, (uint8_t)r };
                    uint8_t st = (uint8_t)((r >> 4) % 5u);
                    uint64_t exp = ((r >> 8) & 1u) ? now + ((r >> 12) % 500u) : 0u;
                    int rc = ipv6_route_neighbor_add(&lr, if_ids[s], &na, mac,
                                                     st, now, exp);
                    assert(rc == IPV6_OK || rc == IPV6_ERR_LIMIT ||
                           rc == IPV6_ERR_INVALID || rc == IPV6_ERR_IFACE ||
                           rc == IPV6_ERR_ADDR);
                    break;
                }
            }
        } else if (op == 6u) {
            for (int s = 0; s < 4; s++) {
                if (if_active[s]) {
                    ipv6_addr_t na = rand_unicast(rng_next(&state));
                    uint8_t mac[6];
                    (void)ipv6_route_neighbor_lookup(&lr, if_ids[s], &na, now, mac);
                    (void)ipv6_route_neighbor_remove(&lr, if_ids[s], &na);
                    break;
                }
            }
        } else if (op == 7u) {
            uint32_t action = (r >> 4) % 4u;
            if (action == 0u) {
                ipv6_addr_t la = rand_unicast(rng_next(&state));
                const ipv6_addr_t *lap = ((r >> 8) & 1u) ? NULL : &la;
                uint16_t port = (uint16_t)(1u + (r % 8u));
                uint32_t scope = (r >> 12) % 3u;
                (void)ipv6_udp_table_bind(&lu, lap, port, scope);
            } else if (action == 1u) {
                int ep = (int)((r >> 8) % 6u);
                int rc = ipv6_udp_table_unbind(&lu, ep);
                assert(rc == IPV6_OK || rc == IPV6_ERR_INVALID || rc == IPV6_ERR_NOTFOUND);
            } else if (action == 2u) {
                ipv6_addr_t sa = rand_unicast(rng_next(&state));
                ipv6_addr_t da = rand_unicast(rng_next(&state));
                uint8_t payload[32];
                uint16_t plen = (uint16_t)((r >> 12) % 33u);
                for (uint16_t j = 0; j < plen; j++) payload[j] = (uint8_t)(r + j);
                uint16_t sp = (uint16_t)(1u + ((r >> 8) % 8u));
                uint16_t dp = (uint16_t)(1u + ((r >> 16) % 8u));
                assert(ipv6_udp_send(&sa, &da, sp, dp, payload, plen,
                                     rand_tx_ok, NULL) == IPV6_OK);
            } else {
                int ep = (int)((r >> 8) % 6u);
                uint8_t buf[16];
                ipv6_udp_rx_info_t info;
                int rc = ipv6_udp_table_recv(&lu, ep, buf, sizeof(buf), &info);
                if (rc == IPV6_OK) {
                    assert(info.copied <= info.len && info.copied <= sizeof(buf));
                    assert(info.truncated == (info.copied < info.len ? 1u : 0u));
                } else {
                    assert(rc == IPV6_ERR_AGAIN || rc == IPV6_ERR_INVALID);
                }
            }
        } else if (op == 8u) {
            ipv6_addr_t dst = rand_unicast(rng_next(&state));
            if ((r & 0xFu) == 0u) dst = linklocal((uint8_t)r);
            uint32_t scope = 0u;
            if (((r >> 4) & 1u) && live > 0u) {
                for (int s = 0; s < 4; s++) {
                    if (if_active[s]) { scope = if_ids[s]; break; }
                }
            }
            ipv6_route_result_t rr;
            int rc = ipv6_route_lookup(&lr, &dst, scope, now, &rr);
            if (rc == IPV6_OK) {
                assert(rr.if_id != 0u && rr.prefix_len <= 128u && rr.pmtu >= 1280u);
            } else {
                assert(rc == IPV6_ERR_NOROUTE || rc == IPV6_ERR_SCOPE);
            }
            ipv6_addr_t selected;
            int src_rc = ipv6_route_select_source(&lr, &dst, scope, now, &selected, NULL);
            assert(src_rc == IPV6_OK || src_rc == IPV6_ERR_NOROUTE ||
                   src_rc == IPV6_ERR_SCOPE || src_rc == IPV6_ERR_ADDR ||
                   src_rc == IPV6_ERR_INVALID);
            uint32_t mtu = 1279u + ((r >> 12) % 300u);
            int ptb_rc = ipv6_route_apply_ptb(&lr, &dst, scope, mtu, now);
            assert(ptb_rc == IPV6_OK || ptb_rc == IPV6_ERR_MTU ||
                   ptb_rc == IPV6_ERR_NOROUTE || ptb_rc == IPV6_ERR_SCOPE ||
                   ptb_rc == IPV6_ERR_INVALID);
        } else {
            now += (uint64_t)((r >> 4) % 1000u);
            ipv6_route_table_age(&lr, now);
        }
        assert(ipv6_route_iface_count(&lr) <= 4);
        assert(ipv6_route_addr_count(&lr) <= 8);
        assert(ipv6_route_count(&lr) <= 16);
        assert(ipv6_route_neighbor_count(&lr) <= 8);
        assert(ipv6_udp_table_endpoint_count(&lu) <= 6);
        assert(ipv6_udp_table_pool_used(&lu) <= 6);
        for (int ep = 0; ep < 6; ep++) {
            int qc = ipv6_udp_table_queue_count(&lu, ep);
            assert(qc <= 2);
        }
    }
    for (int s = 0; s < 4; s++) {
        if (if_active[s]) {
            assert(ipv6_route_iface_remove(&lr, if_ids[s]) == IPV6_OK);
        }
    }
    assert(ipv6_route_iface_count(&lr) == 0);
    assert(ipv6_route_addr_count(&lr) == 0);
    assert(ipv6_route_count(&lr) == 0);
    assert(ipv6_route_neighbor_count(&lr) == 0);
    for (int ep = 0; ep < 6; ep++) {
        (void)ipv6_udp_table_unbind(&lu, ep);
    }
    assert(ipv6_udp_table_endpoint_count(&lu) == 0);
    assert(ipv6_udp_table_pool_used(&lu) == 0);
    printf("PASS: test_randomized_datagram_routing_lifecycle (20000)\n");
}

int main(void) {
    test_udp_transport_basics_and_errors();
    test_route_address_selection_and_pmtu();
    test_checksum_and_route_reference_fixtures();
    test_vnet_demo_neighbor_routing_and_pmtu();
    test_expiry_interface_removal_and_dualstack();
    test_malformed_packet_iterations();
    test_randomized_datagram_routing_lifecycle();
    printf("All IPv6 UDP, routing and dual-stack tests passed!\n");
    return 0;
}
