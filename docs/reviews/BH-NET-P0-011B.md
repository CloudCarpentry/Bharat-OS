# BH-NET-P0-011B — IPv6 UDP Transport, Routing and Dual-Stack Integration

## Scope

Added or modified files:

- `core/services/netstack/src/ipv6_route.h`, `ipv6_route.c`
- `core/services/netstack/src/ipv6_udp.h`, `ipv6_udp.c`
- `core/services/netstack/src/ipv6.h` (explicit IPv6 status/error values)
- `core/services/netstack/src/ipv6.c` (IPv6 UDP receive dispatch, shared pseudo-header checksum)
- `core/services/netstack/src/checksum.c` (wire-correct RFC 8200 IPv6 pseudo-header checksum)
- `core/services/netstack/src/icmpv6.c` (NDP dispatch and validated Packet Too Big PMTU feedback)
- `core/services/netstack/src/ndp.h`, `ndp.c` (bounded ND validation and extraction helpers)
- `core/services/netstack/CMakeLists.txt`
- `core/services/netmgr/include/route_table.h`, `core/services/netmgr/src/route_table.c`
- `core/services/netmgr/include/address_table.h`, `core/services/netmgr/src/address_table.c`
- `core/services/netmgr/src/ipc_ops.c` (interface removal flushes routes, addresses and neighbors)
- `core/services/netmgr/tests/test_route_table.c`
- `quality/tests/host/services/test_netmgr_address_table.c`
- `quality/tests/host/ipv6_vnet.h`, `ipv6_vnet.c` (simulated multi-device network harness)
- `quality/tests/test_ipv6_udp_routing.c`
- `quality/tests/host/demo_ipv6_network.c`
- `quality/tests/host/bench_netstack_ipv6.c`
- `quality/tests/host/CMakeLists.txt`
- `core/services/netstack/README.md`
- `core/services/netstack/IPV6_UDP_ROUTING.md`
- `docs/reviews/BH-NET-P0-011B.md`

## Architecture

- Isolated IPv6 transport and routing modules keep IPv4, TCP, socket-table and netstack IPC wire ABI unchanged.
- IPv6 UDP datagrams are bounded to 1,472 bytes of payload. Endpoint tables, queues and datagram pools are fixed-size and instance based. Send and receive paths report explicit `ipv6_status_t` errors, including queue backpressure (`IPV6_ERR_QUEUE_FULL`), checksum failures, malformed lengths and oversized datagrams.
- IPv6 UDP checksum generation and validation use the corrected RFC 8200 pseudo-header path. The mandatory non-zero UDP checksum is enforced on receive.
- IPv6 route tables provide configurable interface/address/route/neighbor limits, per-interface address records, longest-prefix selection with metric tie-break, default routes, link-local interface scope, expiring routes and neighbor entries, next-hop neighbor resolution, and PMTU updates only from validated ICMPv6 Packet Too Big messages.
- Interface removal clears the interface's addresses, routes and neighbors. netmgr interface deletion now flushes route and address records in addition to neighbor records.
- NDP message validation rejects malformed targets, reserved fields, option lengths, option alignment, trailing bytes and invalid prefix options before state changes.

### Minimal source-address selection policy

Documented in `ipv6_route.h` and implemented by `ipv6_route_select_source`:

1. A loopback destination selects `::1`.
2. Select the longest-prefix route to the destination. Link-local destinations require a non-zero interface scope.
3. For a link-local destination or link-local-scoped multicast, choose the first valid link-local address on the egress interface.
4. Otherwise choose the valid global/ULA address on the egress interface with the longest prefix match to the destination; if none matches, choose the first valid global/ULA address on that interface.
5. If no address is available, fail closed with `IPV6_ERR_ADDR`.

## Security

- No kernel, DMA, NIC hardware binding, TCP state machine, ADR-056 or native service authorization changes.
- Fail-closed `netstack` authentication remains untouched.
- All packet queues, endpoint tables, route tables and neighbor caches are bounded with explicit refusal instead of unbounded allocation.
- Malformed IPv6, UDP and Neighbor Discovery input is rejected before state mutation.
- Path MTU changes require a checksum-validated ICMPv6 Packet Too Big message and are ignored below the IPv6 minimum MTU of 1280 bytes.
- IPv4 and IPv6 endpoint state use separate tables and port namespaces; numeric port reuse across families cannot confuse delivery.

## Verification Evidence

All checks were run on the host with GCC and the repository sources.

| Gate | Command / method | Status |
|---|---|---|
| New IPv6 UDP/routing/dual-stack suite | GCC build and run `quality/tests/test_ipv6_udp_routing.c` | PASS |
| 100,000 malformed iterations | Included in `test_ipv6_udp_routing` (`test_malformed_packet_iterations`) | PASS |
| 20,000 randomized lifecycle operations | Included in `test_ipv6_udp_routing` (`test_randomized_datagram_routing_lifecycle`) | PASS |
| Independent checksum/routing fixtures | Included in `test_ipv6_udp_routing` (`test_checksum_and_route_reference_fixtures`) | PASS |
| ASan + UBSan | `gcc -O1 -g -fsanitize=address,undefined ... test_ipv6_udp_routing` + run | PASS |
| IPv6 foundation regression | `quality/tests/test_ipv6_foundation.c` built and run | PASS |
| IPv4/TCP/UDP Phase 2 regression | `quality/tests/test_netstack_phase2.c` built and run | PASS |
| IPv4 UDP/DNS regression | `quality/tests/host/test_netstack_udp_dns.c` built and run | PASS |
| TCP regression | `quality/tests/host/test_netstack_tcp.c` (`BHARAT_HOST_TEST=1`) built and run | PASS |
| IPv4/UDP boundary regression | `quality/tests/test_netstack_boundary.c` built and run | PASS |
| netmgr route table + interface flush | `core/services/netmgr/tests/test_route_table.c` built and run | PASS |
| netmgr address table + interface flush | `quality/tests/host/services/test_netmgr_address_table.c` built and run | PASS |
| Simulated network demo | `quality/tests/host/demo_ipv6_network.c` built and run | PASS |
| Performance benchmark | `quality/tests/host/bench_netstack_ipv6.c` built with `-O2` and run | PASS |

## Performance Measurements (host GCC, `-O2`, single core)

- IPv6 UDP build + checksum + verify: **3.90 Mpps**, **1,932 MB/s** software throughput (512-byte payload).
- Route lookup (single interface): **84 ns**.
- Route lookup (multi-interface table): **246 ns**; observed overhead relative to the small single-interface table: **193%** for the tested table shape (16 routes / 4 interfaces versus 2 routes / 1 interface).
- Neighbor lookup (32-entry bounded cache): **79 ns/lookup**.
- Memory: `netbuf_t` = 2,060 bytes (buffer 2,048 bytes); IPv6 UDP datagram slot = 1,512 bytes; UDP pool = 24,192 bytes; endpoint record = 56 bytes; endpoint table = 25,104 bytes (max 16 endpoints).
- Route table = 9,176 bytes; route entry = 72 bytes; address record = 40 bytes; neighbor entry = 48 bytes.

## Notes

- The host checksum fixture uses `2001:db8::1 -> 2001:db8::2`, UDP ports 12345 -> 54321, payload `Bharat-OS`; the expected wire checksum is `0x1a4e`.
- The IPv6 checksum correction is intentionally limited to IPv6 pseudo-header helpers. IPv4/TCP/UDP regressions were rerun and remain unchanged.
- Native external-network and DMA integration remain separate authority milestones and are not claimed here.
