#ifndef NETSTACK_IPV6_ROUTE_H
#define NETSTACK_IPV6_ROUTE_H

#include "ipv6.h"

/* Bounded IPv6 address, route, neighbor and PMTU state.
 * All tables are instance based so multiple simulated devices can hold
 * independent routing state without sharing mutable globals. */

#define IPV6_ROUTE_MAX_INTERFACES 8u
#define IPV6_ROUTE_MAX_ADDRESSES 32u
#define IPV6_ROUTE_MAX_ROUTES 64u
#define IPV6_ROUTE_MAX_NEIGHBORS 64u
#define IPV6_ROUTE_DEFAULT_MTU 1500u

#define IPV6_NEIGHBOR_INCOMPLETE 0u
#define IPV6_NEIGHBOR_REACHABLE  1u
#define IPV6_NEIGHBOR_STALE      2u
#define IPV6_NEIGHBOR_PROBE      3u
#define IPV6_NEIGHBOR_PERMANENT  4u

typedef struct {
    uint32_t max_interfaces;
    uint32_t max_addresses;
    uint32_t max_routes;
    uint32_t max_neighbors;
} ipv6_route_config_t;

typedef struct {
    uint8_t in_use;
    uint32_t if_id;
    uint8_t mac[6];
    uint32_t mtu;
    uint8_t up;
} ipv6_route_iface_t;

typedef struct {
    uint8_t valid;
    uint32_t if_id;
    ipv6_addr_t addr;
    uint8_t prefix_len;
    uint64_t expiry_ms;
} ipv6_route_addr_t;

typedef struct {
    uint8_t valid;
    uint32_t if_id;
    ipv6_addr_t prefix;
    uint8_t prefix_len;
    ipv6_addr_t next_hop;
    uint32_t metric;
    uint64_t expiry_ms;
    uint32_t pmtu;
} ipv6_route_entry_t;

typedef struct {
    uint8_t valid;
    uint32_t if_id;
    ipv6_addr_t addr;
    uint8_t mac[6];
    uint8_t state;
    uint64_t updated_ms;
    uint64_t expiry_ms;
} ipv6_route_neighbor_t;

typedef struct {
    uint32_t max_interfaces;
    uint32_t max_addresses;
    uint32_t max_routes;
    uint32_t max_neighbors;
    uint32_t next_if_id;
    ipv6_route_iface_t interfaces[IPV6_ROUTE_MAX_INTERFACES];
    ipv6_route_addr_t addresses[IPV6_ROUTE_MAX_ADDRESSES];
    ipv6_route_entry_t routes[IPV6_ROUTE_MAX_ROUTES];
    ipv6_route_neighbor_t neighbors[IPV6_ROUTE_MAX_NEIGHBORS];
} ipv6_route_table_t;

typedef struct {
    uint32_t if_id;
    ipv6_addr_t prefix;
    uint8_t prefix_len;
    ipv6_addr_t next_hop;
    uint32_t metric;
    uint32_t pmtu;
    int route_slot;
} ipv6_route_result_t;

/* Table lifecycle and configurable limits (0 in cfg selects the compile default). */
int  ipv6_route_table_init(ipv6_route_table_t *t, const ipv6_route_config_t *cfg);
void ipv6_route_table_reset(ipv6_route_table_t *t);

/* Shared default table used by the integrated netstack path. */
ipv6_route_table_t *ipv6_route_default_table(void);
void ipv6_route_default_reset(void);

/* Interfaces. Removing an interface invalidates its addresses, routes and neighbors. */
int ipv6_route_iface_add(ipv6_route_table_t *t, const uint8_t mac[6],
                         uint32_t mtu, uint32_t *if_id_out);
int ipv6_route_iface_remove(ipv6_route_table_t *t, uint32_t if_id);
int ipv6_route_iface_set_up(ipv6_route_table_t *t, uint32_t if_id, int up);
int ipv6_route_iface_get_mtu(const ipv6_route_table_t *t, uint32_t if_id,
                             uint32_t *mtu_out);
int ipv6_route_iface_set_mtu(ipv6_route_table_t *t, uint32_t if_id,
                             uint32_t mtu);
int ipv6_route_iface_count(const ipv6_route_table_t *t);

/* Per-interface address records. */
int ipv6_route_addr_add(ipv6_route_table_t *t, uint32_t if_id,
                        const ipv6_addr_t *addr, uint8_t prefix_len,
                        uint64_t expiry_ms);
int ipv6_route_addr_remove(ipv6_route_table_t *t, uint32_t if_id,
                           const ipv6_addr_t *addr, uint8_t prefix_len);
int ipv6_route_addr_is_local(const ipv6_route_table_t *t, const ipv6_addr_t *addr,
                             uint64_t now_ms, uint32_t *if_id_out);
int ipv6_route_addr_count(const ipv6_route_table_t *t);

/* Routes: longest-prefix match, metric tie-break, default route and expiry. */
int ipv6_route_add(ipv6_route_table_t *t, uint32_t if_id,
                   const ipv6_addr_t *prefix, uint8_t prefix_len,
                   const ipv6_addr_t *next_hop, uint32_t metric,
                   uint64_t expiry_ms);
int ipv6_route_remove(ipv6_route_table_t *t, uint32_t if_id,
                      const ipv6_addr_t *prefix, uint8_t prefix_len);
int ipv6_route_lookup(const ipv6_route_table_t *t, const ipv6_addr_t *dst,
                      uint32_t if_scope, uint64_t now_ms,
                      ipv6_route_result_t *out);
int ipv6_route_count(const ipv6_route_table_t *t);

/* Bounded neighbor cache and next-hop resolution. */
int ipv6_route_neighbor_add(ipv6_route_table_t *t, uint32_t if_id,
                            const ipv6_addr_t *addr, const uint8_t mac[6],
                            uint8_t state, uint64_t now_ms, uint64_t expiry_ms);
int ipv6_route_neighbor_remove(ipv6_route_table_t *t, uint32_t if_id,
                               const ipv6_addr_t *addr);
int ipv6_route_neighbor_lookup(const ipv6_route_table_t *t, uint32_t if_id,
                               const ipv6_addr_t *addr, uint64_t now_ms,
                               uint8_t mac_out[6]);
int ipv6_route_neighbor_count(const ipv6_route_table_t *t);
int ipv6_route_resolve_next_hop(const ipv6_route_table_t *t,
                                const ipv6_addr_t *dst, uint32_t if_scope,
                                uint64_t now_ms, ipv6_route_result_t *route_out,
                                uint8_t mac_out[6]);

/* Minimal documented source-address selection policy:
 *   1. Loopback destination selects ::1.
 *   2. Select the longest-prefix route to the destination (interface scope is
 *      mandatory for link-local destinations).
 *   3. For a link-local destination/multicast, choose the first valid
 *      link-local address on the egress interface.
 *   4. Otherwise choose the valid global/ULA address on the egress interface
 *      with the longest prefix match to the destination; if none matches,
 *      choose the first valid global/ULA address on that interface.
 *   5. If no address is available, fail closed with IPV6_ERR_ADDR. */
int ipv6_route_select_source(const ipv6_route_table_t *t,
                             const ipv6_addr_t *dst, uint32_t if_scope,
                             uint64_t now_ms, ipv6_addr_t *src_out,
                             uint32_t *if_id_out);

/* Path MTU tracking from validated ICMPv6 Packet Too Big feedback. */
int ipv6_route_apply_ptb(ipv6_route_table_t *t, const ipv6_addr_t *dst,
                         uint32_t if_scope, uint32_t mtu, uint64_t now_ms);
uint32_t ipv6_route_effective_mtu(const ipv6_route_table_t *t,
                                  const ipv6_route_result_t *route);

/* Remove expired addresses, routes and neighbors. */
void ipv6_route_table_age(ipv6_route_table_t *t, uint64_t now_ms);

#endif /* NETSTACK_IPV6_ROUTE_H */
