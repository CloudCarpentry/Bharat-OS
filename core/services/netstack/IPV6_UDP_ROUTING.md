# IPv6 UDP Transport, Routing and Dual-Stack Notes

## Modules

- `src/ipv6_udp.c/.h`: bounded IPv6 UDP endpoint table, datagram receive queues, checksum build/verify, explicit status codes and backpressure.
- `src/ipv6_route.c/.h`: per-interface address records, IPv6 route table, default routes, link-local scope, neighbor cache, route/neighbor expiry, PMTU tracking and source selection.
- `src/ndp.c/.h`: bounded NDP validation helpers shared by the integrated path and the simulated network.
- `src/icmpv6.c`: NDP dispatch and validation-gated Packet Too Big feedback.

## Limits and configuration

- UDP limits: `IPV6_UDP_MAX_ENDPOINTS`, `IPV6_UDP_QUEUE_DEPTH`, `IPV6_UDP_POOL_SIZE`, `IPV6_UDP_MAX_PAYLOAD`.
- Route limits: `IPV6_ROUTE_MAX_INTERFACES`, `IPV6_ROUTE_MAX_ADDRESSES`, `IPV6_ROUTE_MAX_ROUTES`, `IPV6_ROUTE_MAX_NEIGHBORS`.
- Runtime table configuration through `ipv6_udp_config_t` and `ipv6_route_config_t`; values above compile-time limits fail with `IPV6_ERR_LIMIT`.

## Source-address selection

1. Loopback destination selects `::1`.
2. Select the longest-prefix route; link-local destinations require an interface scope.
3. Link-local destination/multicast selects the egress interface's link-local address.
4. Global destination selects the egress interface's longest matching global/ULA address; otherwise the first valid global/ULA address on that interface.
5. No usable address fails closed with `IPV6_ERR_ADDR`.

## Reliability and cleanup

- Failed checksum, malformed lengths and oversized datagrams are rejected before queue insertion.
- Queue saturation returns `IPV6_ERR_QUEUE_FULL` and increments a bounded drop counter.
- Route and neighbor expiry are evaluated by lookup time and reclaimed by `ipv6_route_table_age`.
- Removing an interface invalidates its addresses, routes and neighbors.
- netmgr interface deletion flushes associated route, address and neighbor records.

## Simulation and verification

- `quality/tests/host/ipv6_vnet.c` simulates two IPv6 segments joined by a router with host A on segment A and hosts B/C on segment B.
- `quality/tests/test_ipv6_udp_routing.c` covers local/routed UDP, NDP, router/route expiry, packet loss/duplication, queue exhaustion, invalid checksums, oversized datagrams, malformed ND, dual-stack isolation, 100,000 malformed iterations and 20,000 randomized lifecycle operations.
- `quality/tests/host/demo_ipv6_network.c` is the integrated demonstration.
- `quality/tests/host/bench_netstack_ipv6.c` measures packets per second, software throughput, lookup cost and memory.
