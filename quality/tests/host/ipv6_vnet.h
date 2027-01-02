#ifndef BHARAT_TEST_IPV6_VNET_H
#define BHARAT_TEST_IPV6_VNET_H

#include <stdint.h>
#include <stddef.h>

#include "ipv6_route.h"
#include "ipv6_udp.h"

/* Deterministic simulated IPv6 network with L2 MAC filtering.
 * It is a host-side integration harness that drives the production IPv6
 * routing and UDP modules. Two segments are joined by a router device. */

#define VNET_MAX_DEVICES 5
#define VNET_MAX_SEGMENTS 2
#define VNET_MAX_IFACES_PER_DEV 4
#define VNET_MAX_SEGMENT_MEMBERS 8
#define VNET_MAX_FRAME 2048
#define VNET_MAX_RX_DEPTH 16

typedef struct {
    uint8_t active;
    uint32_t if_id;
    int segment;
    uint8_t mac[6];
    uint32_t mtu;
} vnet_iface_t;

typedef struct {
    char name[16];
    int used;
    int is_router;
    ipv6_route_table_t routes;
    ipv6_udp_table_t udp;
    vnet_iface_t ifaces[VNET_MAX_IFACES_PER_DEV];
    uint32_t rx_frames;
    uint32_t tx_frames;
    uint32_t rx_ipv6;
    uint32_t rx_udp;
    uint32_t rx_icmpv6;
    uint32_t forwarded;
    uint32_t dropped_no_route;
    uint32_t dropped_no_neighbor;
    uint32_t dropped_malformed;
    uint32_t dropped_checksum;
    uint32_t dropped_scope;
} vnet_device_t;

typedef struct {
    int dev_idx;
    int if_idx;
} vnet_member_t;

typedef struct {
    char name[16];
    int used;
    uint32_t mtu;
    vnet_member_t members[VNET_MAX_SEGMENT_MEMBERS];
    uint32_t member_count;
} vnet_segment_t;

typedef struct {
    int initialized;
    vnet_device_t devices[VNET_MAX_DEVICES];
    vnet_segment_t segments[VNET_MAX_SEGMENTS];
    uint64_t now_ms;
    uint32_t frames_sent;
    uint32_t frames_delivered;
    uint32_t frames_dropped;
    uint32_t frames_duplicated;
    uint32_t loss_every;
    uint32_t duplicate_every;
    uint32_t fault_counter;
    uint32_t rx_depth;
} vnet_network_t;

typedef struct {
    int router_dev;
    int host_a;
    int host_b;
    int host_c;
    uint32_t r_if_a;
    uint32_t r_if_b;
    uint32_t a_if;
    uint32_t b_if;
    uint32_t c_if;
    ipv6_addr_t r_link_a;
    ipv6_addr_t r_link_b;
    ipv6_addr_t r_global_a;
    ipv6_addr_t r_global_b;
    ipv6_addr_t a_link;
    ipv6_addr_t a_global;
    ipv6_addr_t b_link;
    ipv6_addr_t b_global;
    ipv6_addr_t c_link;
    ipv6_addr_t c_global;
    ipv6_addr_t a_prefix;
    ipv6_addr_t b_prefix;
} vnet_demo_t;

void vnet_init(vnet_network_t *net);
int  vnet_segment_add(vnet_network_t *net, const char *name, uint32_t mtu);
int  vnet_device_add(vnet_network_t *net, const char *name, int is_router);
int  vnet_iface_add(vnet_network_t *net, int dev_idx, int seg_idx,
                    const uint8_t mac[6], uint32_t mtu, uint32_t *if_id_out);
int  vnet_iface_remove(vnet_network_t *net, int dev_idx, uint32_t if_id);
int  vnet_addr_add(vnet_network_t *net, int dev_idx, uint32_t if_id,
                   const ipv6_addr_t *addr, uint8_t prefix_len);
int  vnet_route_add(vnet_network_t *net, int dev_idx, uint32_t if_id,
                    const ipv6_addr_t *prefix, uint8_t prefix_len,
                    const ipv6_addr_t *next_hop, uint32_t metric,
                    uint64_t expiry_ms);
int  vnet_route_remove(vnet_network_t *net, int dev_idx, uint32_t if_id,
                       const ipv6_addr_t *prefix, uint8_t prefix_len);
int  vnet_tick(vnet_network_t *net, uint64_t now_ms);
void vnet_set_faults(vnet_network_t *net, uint32_t loss_every,
                     uint32_t duplicate_every);
void vnet_clear_faults(vnet_network_t *net);

int  vnet_ndp_discover(vnet_network_t *net, int dev_idx, uint32_t if_id,
                       const ipv6_addr_t *target, uint64_t now_ms);
int  vnet_router_advertise(vnet_network_t *net, int router_dev, uint32_t if_id,
                           uint16_t lifetime_s, const ipv6_addr_t *prefix,
                           uint8_t prefix_len, uint64_t now_ms);

int  vnet_udp_send(vnet_network_t *net, int dev_idx, uint32_t if_scope,
                   const ipv6_addr_t *src_addr, const ipv6_addr_t *dst_addr,
                   uint16_t src_port, uint16_t dst_port,
                   const uint8_t *payload, uint16_t len, uint64_t now_ms);
int  vnet_inject_ipv6(vnet_network_t *net, int dev_idx, uint32_t if_id,
                       const uint8_t *packet, size_t len,
                       const uint8_t src_mac[6], const uint8_t dst_mac[6],
                       uint64_t now_ms);

/* Builds three hosts on two segments joined by a two-interface router. */
int  vnet_setup_demo_topology(vnet_network_t *net, uint64_t now_ms,
                              vnet_demo_t *topo);

#endif /* BHARAT_TEST_IPV6_VNET_H */
