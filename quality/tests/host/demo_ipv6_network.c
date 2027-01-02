#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "ipv6_vnet.h"
#include "ipv6_route.h"
#include "ipv6_udp.h"
#include "ipv6.h"

static vnet_network_t g_demo;

static void print_addr(const char *label, const ipv6_addr_t *a) {
    printf("  %s: ", label);
    for (int i = 0; i < 16; i += 2) {
        printf("%02x%02x%s", a->bytes[i], a->bytes[i + 1],
               (i == 14) ? "" : ":");
    }
    printf("\n");
}

int main(void) {
    vnet_demo_t t;
    assert(vnet_setup_demo_topology(&g_demo, 1000u, &t) == IPV6_OK);
    printf("BH-NET-P0-011B simulated IPv6 network demo\n");
    printf("Devices: host-a, host-b, host-c, router; segments: seg-a, seg-b\n");
    print_addr("host-a global", &t.a_global);
    print_addr("host-b global", &t.b_global);
    print_addr("router link-a", &t.r_link_a);

    int ep_a = ipv6_udp_table_bind(&g_demo.devices[t.host_a].udp,
                                   &t.a_global, 5000u, t.a_if);
    int ep_b = ipv6_udp_table_bind(&g_demo.devices[t.host_b].udp,
                                   &t.b_global, 5000u, t.b_if);
    int ep_local = ipv6_udp_table_bind(&g_demo.devices[t.host_a].udp,
                                       &t.a_global, 6000u, t.a_if);
    assert(ep_a >= 0 && ep_b >= 0 && ep_local >= 0);

    /* Neighbor discovery */
    assert(vnet_ndp_discover(&g_demo, t.host_a, t.a_if, &t.r_link_a, 1000u) == IPV6_OK);
    assert(vnet_ndp_discover(&g_demo, t.host_b, t.b_if, &t.r_link_b, 1000u) == IPV6_OK);
    assert(vnet_ndp_discover(&g_demo, t.router_dev, t.r_if_a, &t.a_global, 1000u) == IPV6_OK);
    assert(vnet_ndp_discover(&g_demo, t.router_dev, t.r_if_b, &t.b_global, 1000u) == IPV6_OK);
    printf("Neighbor discovery completed (bounded cache entries: A=%d, R=%d)\n",
           ipv6_route_neighbor_count(&g_demo.devices[t.host_a].routes),
           ipv6_route_neighbor_count(&g_demo.devices[t.router_dev].routes));

    /* Router advertisement installs default routes. */
    assert(vnet_router_advertise(&g_demo, t.router_dev, t.r_if_a, 30u,
                                 &t.a_prefix, 64u, 1000u) == IPV6_OK);
    assert(vnet_router_advertise(&g_demo, t.router_dev, t.r_if_b, 30u,
                                 &t.b_prefix, 64u, 1000u) == IPV6_OK);

    /* Local UDP */
    assert(vnet_udp_send(&g_demo, t.host_a, t.a_if, &t.a_global, &t.a_global,
                         5001u, 6000u, (const uint8_t *)"local", 5u, 1000u) == IPV6_OK);
    uint8_t buf[128];
    ipv6_udp_rx_info_t info;
    assert(ipv6_udp_table_recv(&g_demo.devices[t.host_a].udp, ep_local,
                               buf, sizeof(buf), &info) == IPV6_OK);
    printf("Local UDP delivered: %.*s\n", (int)info.len, (const char *)buf);

    /* Routed UDP */
    assert(vnet_udp_send(&g_demo, t.host_a, 0u, NULL, &t.b_global, 4000u,
                         5000u, (const uint8_t *)"routed", 6u, 1000u) == IPV6_OK);
    assert(ipv6_udp_table_recv(&g_demo.devices[t.host_b].udp, ep_b,
                               buf, sizeof(buf), &info) == IPV6_OK);
    printf("Routed UDP delivered through router: %.*s\n",
           (int)info.len, (const char *)buf);
    assert(g_demo.devices[t.router_dev].forwarded > 0u);

    /* Packet loss and duplication */
    vnet_set_faults(&g_demo, 2u, 0u);
    for (uint8_t i = 0; i < 4u; i++) {
        uint8_t p[1] = { (uint8_t)('a' + i) };
        assert(vnet_udp_send(&g_demo, t.host_a, 0u, &t.a_global, &t.b_global,
                             (uint16_t)(4100u + i), 5000u, p, 1u, 1000u) == IPV6_OK);
    }
    int lost_delivered = 0;
    while (ipv6_udp_table_recv(&g_demo.devices[t.host_b].udp, ep_b,
                               buf, sizeof(buf), &info) == IPV6_OK) {
        lost_delivered++;
    }
    printf("Loss test: delivered %d of 4 (frames dropped=%u)\n",
           lost_delivered, g_demo.frames_dropped);
    vnet_clear_faults(&g_demo);

    vnet_set_faults(&g_demo, 0u, 1u);
    assert(vnet_udp_send(&g_demo, t.host_a, 0u, &t.a_global, &t.b_global,
                         4200u, 5000u, (const uint8_t *)"dup", 3u, 1000u) == IPV6_OK);
    int dup_delivered = 0;
    while (ipv6_udp_table_recv(&g_demo.devices[t.host_b].udp, ep_b,
                               buf, sizeof(buf), &info) == IPV6_OK) {
        dup_delivered++;
    }
    printf("Duplication test: delivered %d copies\n", dup_delivered);
    vnet_clear_faults(&g_demo);

    /* Queue exhaustion with explicit backpressure */
    int ok_sends = 0;
    int full_seen = 0;
    for (int i = 0; i < 6; i++) {
        uint8_t p[1] = { (uint8_t)('0' + i) };
        int rc = vnet_udp_send(&g_demo, t.host_a, 0u, &t.a_global,
                               &t.b_global, (uint16_t)(4300u + i), 5000u,
                               p, 1u, 1000u);
        if (rc == IPV6_OK) ok_sends++;
        else if (rc == IPV6_ERR_QUEUE_FULL) full_seen++;
    }
    printf("Queue exhaustion: accepted=%d, explicit QUEUE_FULL=%d\n",
           ok_sends, full_seen);
    (void)ipv6_udp_table_unbind(&g_demo.devices[t.host_a].udp, ep_local);
    (void)ipv6_udp_table_unbind(&g_demo.devices[t.host_a].udp, ep_a);
    (void)ipv6_udp_table_unbind(&g_demo.devices[t.host_b].udp, ep_b);
    printf("IPv6 virtual network demo passed\n");
    return 0;
}
