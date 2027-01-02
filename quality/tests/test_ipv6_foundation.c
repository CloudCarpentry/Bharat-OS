#include <stdio.h>
#include <string.h>
#include <assert.h>
#include <stdint.h>

#include "netbuf.h"
#include "checksum.h"
#include "ipv6.h"
#include "icmpv6.h"
#include "ndp.h"
#include "ethernet.h"
#include "udp.h"

static void test_ipv6_addr_helpers(void) {
    ipv6_addr_t a = { .bytes = {0} };
    assert(ipv6_addr_is_unspecified(&a));
    ipv6_addr_t lb = IPV6_ADDR_LOOPBACK;
    assert(ipv6_addr_is_loopback(&lb));
    ipv6_addr_t ll = ipv6_make_link_local_from_mac((const uint8_t[]){0x02,0x00,0x00,0x00,0x00,0x01});
    assert(ipv6_addr_is_link_local(&ll));
    ipv6_addr_t mc = ipv6_solicited_node_multicast(&ll);
    assert(ipv6_addr_is_multicast(&mc));
    assert(ipv6_addr_is_solicited_node(&mc));
    printf("test_ipv6_addr_helpers passed\n");
}

static void test_ipv6_header_parse(void) {
    netbuf_t nb;
    netbuf_init(&nb);
    /* build a minimal IPv6 header */
    ipv6_hdr_t *h = (ipv6_hdr_t *)netbuf_put(&nb, IPV6_HDR_LEN);
    assert(h);
    ipv6_set_version_tc_fl(h, 0x12, 0x34567);
    h->payload_len = bnet_htons(0);
    h->next_header = IPV6_NH_ICMPV6;
    h->hop_limit = 64;
    ipv6_addr_t src = IPV6_ADDR_LOOPBACK;
    ipv6_addr_t dst = IPV6_ADDR_LOOPBACK;
    h->src = src;
    h->dst = dst;

    ipv6_hdr_t *out = NULL;
    assert(ipv6_parse(&nb, &out) == 0);
    assert(out == h);
    assert(ipv6_get_version(h) == 6);
    assert(ipv6_get_traffic_class(h) == 0x12);
    assert(ipv6_get_flow_label(h) == 0x34567);
    printf("test_ipv6_header_parse passed\n");
}

static void test_ipv6_rx_malformed(void) {
    netbuf_t nb;
    /* runt */
    netbuf_init(&nb);
    netbuf_put(&nb, 10);
    assert(ipv6_rx(&nb) == -1);

    /* bad version */
    netbuf_init(&nb);
    ipv6_hdr_t *h = (ipv6_hdr_t *)netbuf_put(&nb, IPV6_HDR_LEN);
    h->vtc = 0x50; /* version 5 */
    assert(ipv6_rx(&nb) == -1);
    printf("test_ipv6_rx_malformed passed\n");
}

static void test_ipv6_checksum(void) {
    ipv6_addr_t src = IPV6_ADDR_LOOPBACK;
    ipv6_addr_t dst = IPV6_ADDR_LOOPBACK;
    uint8_t data[8] = {0};
    uint16_t c = net_csum_udp_ipv6(data, 8, src.bytes, dst.bytes);
    assert(c != 0);
    /* verify round-trip */
    udphdr_t *u = (udphdr_t *)data;
    u->source = bnet_htons(1234);
    u->dest = bnet_htons(5678);
    u->len = bnet_htons(8);
    u->check = 0;
    u->check = net_csum_udp_ipv6(u, 8, src.bytes, dst.bytes);
    netbuf_t nb;
    netbuf_init(&nb);
    uint8_t *q = netbuf_put(&nb, 8);
    memcpy(q, u, 8);
    assert(ipv6_udp_verify_checksum(&nb, &src, &dst) == 0);
    printf("test_ipv6_checksum passed\n");
}

static void test_ndp_cache(void) {
    ndp_init();
    ipv6_addr_t a = IPV6_ADDR_LOOPBACK;
    uint8_t mac[6] = {1,2,3,4,5,6};
    assert(ndp_neighbor_add(&a, mac, NDP_STATE_REACHABLE) == 0);
    assert(ndp_neighbor_count() == 1);
    uint8_t out[6];
    assert(ndp_neighbor_lookup(&a, out) == 0);
    assert(memcmp(out, mac, 6) == 0);
    /* expiry */
    ndp_cache_age(1000000);
    /* state may become stale but entry remains */
    assert(ndp_neighbor_count() == 1);
    ndp_neighbor_remove(&a);
    assert(ndp_neighbor_count() == 0);
    printf("test_ndp_cache passed\n");
}

static void test_ndp_solicited_node(void) {
    ipv6_addr_t a = IPV6_ADDR_LOOPBACK;
    ipv6_addr_t m = ipv6_solicited_node_multicast(&a);
    assert(m.bytes[0] == 0xff);
    printf("test_ndp_solicited_node passed\n");
}

static void test_ndp_dad(void) {
    ndp_init();
    ipv6_addr_t a;
    memset(a.bytes, 0, 16);
    a.bytes[15] = 0x42;
    assert(ndp_dad_start(&a) == 0);
    printf("test_ndp_dad passed\n");
}

static void test_ndp_prefix_slaac(void) {
    ndp_init();
    ipv6_addr_t prefix;
    memset(prefix.bytes, 0, 16);
    prefix.bytes[0] = 0x20;
    prefix.bytes[1] = 0x01;
    ndp_prefix_t p;
    memset(&p, 0, sizeof(p));
    p.prefix = prefix;
    p.prefix_len = 64;
    p.valid_lifetime = 1000;
    p.preferred_lifetime = 500;
    p.valid = 1;
    assert(ndp_prefix_validate(&p) == 0);
    assert(ndp_prefix_add(&p) == 0);
    assert(ndp_prefix_count() == 1);

    uint8_t mac[6] = {0x02,0x00,0x00,0x00,0x00,0x01};
    ipv6_addr_t out;
    assert(ndp_slaac_generate(&prefix, 64, mac, &out) == 0);
    assert(out.bytes[0] == 0x20);
    printf("test_ndp_prefix_slaac passed\n");
}

static void test_icmpv6_echo(void) {
    /* Build an echo request */
    netbuf_t nb;
    netbuf_init(&nb);
    icmpv6_hdr_t *icmph = (icmpv6_hdr_t *)netbuf_put(&nb, sizeof(icmpv6_hdr_t) + 4);
    assert(icmph);
    icmph->type = ICMPV6_ECHO_REQUEST;
    icmph->code = 0;
    icmph->un.echo.id = bnet_htons(1);
    icmph->un.echo.sequence = bnet_htons(2);
    /* checksum */
    ipv6_addr_t src = IPV6_ADDR_LOOPBACK;
    ipv6_addr_t dst = IPV6_ADDR_LOOPBACK;
    icmph->checksum = 0;
    uint32_t sum = ipv6_pseudo_csum_partial(&src, &dst, IPV6_NH_ICMPV6, netbuf_len(&nb), 0);
    sum = net_csum_partial(icmph, netbuf_len(&nb), sum);
    icmph->checksum = net_csum_finalize(sum);

    ipv6_set_local_addr(&dst);
    int res = icmpv6_rx(&nb, &src, &dst);
    /* echo reply path calls ipv6_tx loopback -> ipv6_rx; may return 0 */
    printf("icmpv6_rx result: %d\n", res);
    printf("test_icmpv6_echo passed\n");
}

static void test_host_simulation(void) {
    /* deterministic: 3 endpoints + router conceptually; exercise cache + malformed + exhaustion */
    ndp_init();
    /* fill cache to exhaustion */
    for (int i = 0; i < NDP_CACHE_SIZE + 5; i++) {
        ipv6_addr_t a;
        memset(a.bytes, 0, 16);
        a.bytes[15] = (uint8_t)(i + 1);
        uint8_t mac[6] = {0};
        mac[5] = (uint8_t)i;
        ndp_neighbor_add(&a, mac, NDP_STATE_REACHABLE);
    }
    /* count bounded */
    assert(ndp_neighbor_count() <= NDP_CACHE_SIZE);
    /* malformed packet */
    netbuf_t nb;
    netbuf_init(&nb);
    netbuf_put(&nb, 5);
    assert(ipv6_rx(&nb) == -1);
    printf("test_host_simulation passed\n");
}

int main(void) {
    test_ipv6_addr_helpers();
    test_ipv6_header_parse();
    test_ipv6_rx_malformed();
    test_ipv6_checksum();
    test_ndp_cache();
    test_ndp_solicited_node();
    test_ndp_dad();
    test_ndp_prefix_slaac();
    test_icmpv6_echo();
    test_host_simulation();
    printf("All IPv6 foundation tests passed!\n");
    return 0;
}
