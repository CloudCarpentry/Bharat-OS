#define _POSIX_C_SOURCE 199309L
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <time.h>

#include "ipv6.h"
#include "ipv6_route.h"
#include "ipv6_udp.h"
#include "netbuf.h"
#include "checksum.h"

static uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static uint16_t g_csum_sink;
static int g_route_sink;

static void bench_datagram_path(void) {
    ipv6_addr_t src = { .bytes = { 0x20,0x01,0x0d,0xb8,0,1,0,0,0,0,0,0,0,0,0,1 } };
    ipv6_addr_t dst = { .bytes = { 0x20,0x01,0x0d,0xb8,0,2,0,0,0,0,0,0,0,0,0,2 } };
    uint8_t payload[512];
    memset(payload, 0x5A, sizeof(payload));
    const uint32_t iterations = 200000u;
    uint64_t t0 = now_ns();
    for (uint32_t i = 0; i < iterations; i++) {
        netbuf_t nb;
        int rc = ipv6_udp_build_datagram(&nb, &src, &dst, 1234u, 5678u,
                                         payload, (uint16_t)sizeof(payload));
        if (rc != IPV6_OK) continue;
        if (ipv6_udp_verify_checksum(&nb, &src, &dst) == 0) {
            g_csum_sink ^= ((const uint8_t *)netbuf_data(&nb))[6];
        }
    }
    uint64_t t1 = now_ns();
    double secs = (double)(t1 - t0) / 1e9;
    double pps = (double)iterations / secs;
    double bytes = (double)iterations * (sizeof(payload) + sizeof(udphdr_t));
    printf("IPv6 UDP build+verify+checksum: %.2f Mpps, %.1f MB/s software throughput\n",
           pps / 1e6, (bytes / secs) / (1024.0 * 1024.0));
}

static void setup_route_table(ipv6_route_table_t *t, int multi) {
    ipv6_route_config_t cfg = { 0 };
    (void)ipv6_route_table_init(t, &cfg);
    uint32_t ifs[4] = { 0 };
    int n_if = multi ? 4 : 1;
    for (int i = 0; i < n_if; i++) {
        uint8_t mac[6] = { 0x02, 0, 0, 0, 0, (uint8_t)(i + 1) };
        (void)ipv6_route_iface_add(t, mac, 1500u, &ifs[i]);
        ipv6_addr_t gw;
        memset(&gw, 0, sizeof(gw));
        gw.bytes[0] = 0xfe; gw.bytes[1] = 0x80; gw.bytes[15] = (uint8_t)(i + 1);
        ipv6_addr_t pfx;
        memset(&pfx, 0, sizeof(pfx));
        pfx.bytes[0] = 0x20; pfx.bytes[1] = 0x01;
        pfx.bytes[2] = 0x0d; pfx.bytes[3] = 0xb8;
        pfx.bytes[5] = (uint8_t)(i + 1);
        (void)ipv6_route_add(t, ifs[i], &pfx, 64u, &gw, 20u, 0u);
        ipv6_addr_t def = IPV6_ADDR_UNSPECIFIED;
        (void)ipv6_route_add(t, ifs[i], &def, 0u, &gw,
                             (uint32_t)(100 + i), 0u);
    }
    if (multi) {
        for (int i = 0; i < 8; i++) {
            ipv6_addr_t pfx;
            memset(&pfx, 0, sizeof(pfx));
            pfx.bytes[0] = 0x20; pfx.bytes[1] = 0x01;
            pfx.bytes[2] = 0x0d; pfx.bytes[3] = 0xb8;
            pfx.bytes[4] = 0x00; pfx.bytes[5] = 0x01;
            pfx.bytes[6] = (uint8_t)(i + 1);
            (void)ipv6_route_add(t, ifs[i % n_if], &pfx, 56u, NULL, 30u, 0u);
        }
    }
}

static double bench_route_lookup(ipv6_route_table_t *t, const ipv6_addr_t *dst) {
    const uint32_t iterations = 1000000u;
    ipv6_route_result_t rr;
    uint64_t t0 = now_ns();
    for (uint32_t i = 0; i < iterations; i++) {
        if (ipv6_route_lookup(t, dst, 0u, 1000u, &rr) == IPV6_OK) {
            g_route_sink += (int)rr.prefix_len;
        }
    }
    uint64_t t1 = now_ns();
    return (double)(t1 - t0) / (double)iterations;
}

static void bench_routes_and_neighbors(void) {
    static ipv6_route_table_t single_t;
    static ipv6_route_table_t multi_t;
    setup_route_table(&single_t, 0);
    setup_route_table(&multi_t, 1);
    ipv6_addr_t dst = { .bytes = { 0x20,0x01,0x0d,0xb8,0x00,0x01,0,0,0,0,0,0,0,0,0,7 } };
    /* Prefer the /64 route so the single-interface table has a hit. */
    double single_ns = bench_route_lookup(&single_t, &dst);
    ipv6_addr_t dst_multi = { .bytes = { 0x20,0x01,0x0d,0xb8,0x00,0x01,0,0,0,0,0,0,0,0,0,7 } };
    double multi_ns = bench_route_lookup(&multi_t, &dst_multi);
    printf("Route lookup: single-interface %.1f ns, multi-interface %.1f ns (overhead %.1f%%)\n",
           single_ns, multi_ns,
           ((multi_ns - single_ns) / single_ns) * 100.0);

    uint32_t if1 = 0u;
    uint8_t mac[6] = { 0x02, 0, 0, 0, 0, 1 };
    (void)ipv6_route_iface_add(&single_t, mac, 1500u, &if1);
    for (uint16_t i = 0; i < 32u; i++) {
        ipv6_addr_t nh = { .bytes = { 0x20,0x01,0x0d,0xb8,0,1,0,0,0,0,0,0,0,0,
                                      (uint8_t)(i >> 8), (uint8_t)i } };
        uint8_t nm[6] = { 0x02, 0, 0, 0, 0, (uint8_t)i };
        (void)ipv6_route_neighbor_add(&single_t, if1, &nh, nm,
                                      IPV6_NEIGHBOR_REACHABLE, 0u, 0u);
    }
    ipv6_addr_t target = { .bytes = { 0x20,0x01,0x0d,0xb8,0,1,0,0,0,0,0,0,0,0,0,31 } };
    uint8_t out[6];
    const uint32_t iterations = 1000000u;
    uint64_t t0 = now_ns();
    for (uint32_t i = 0; i < iterations; i++) {
        if (ipv6_route_neighbor_lookup(&single_t, if1, &target, 0u, out) == IPV6_OK) {
            g_route_sink += out[5];
        }
    }
    uint64_t t1 = now_ns();
    printf("Neighbor lookup: %.1f ns/lookup (32-entry bounded cache)\n",
           (double)(t1 - t0) / (double)iterations);
}

static void print_memory(void) {
    printf("Memory: netbuf=%zu bytes, max=%u, datagram slot=%zu, pool=%zu bytes, "
           "endpoint=%zu, endpoint table=%zu bytes (max endpoints=%u)\n",
           sizeof(netbuf_t), (unsigned)NETBUF_MAX_SIZE,
           sizeof(ipv6_udp_datagram_t),
           sizeof(ipv6_udp_datagram_t) * (size_t)IPV6_UDP_POOL_SIZE,
           sizeof(ipv6_udp_endpoint_t), sizeof(ipv6_udp_table_t),
           (unsigned)IPV6_UDP_MAX_ENDPOINTS);
    printf("Memory: route table=%zu bytes, route entry=%zu, address record=%zu, "
           "neighbor entry=%zu\n",
           sizeof(ipv6_route_table_t), sizeof(ipv6_route_entry_t),
           sizeof(ipv6_route_addr_t), sizeof(ipv6_route_neighbor_t));
}

int main(void) {
    printf("BH-NET-P0-011B IPv6 UDP/routing benchmark (single core)\n");
    bench_datagram_path();
    bench_routes_and_neighbors();
    print_memory();
    printf("sinks: %u %d\n", (unsigned)g_csum_sink, g_route_sink);
    return 0;
}
