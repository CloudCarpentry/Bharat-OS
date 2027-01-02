# BH-NET-P0-011A — Native IPv6, ICMPv6 and Neighbor Discovery Foundation

## Scope

Modified/added files:
- `core/services/netstack/src/ipv6.h`, `ipv6.c`
- `core/services/netstack/src/icmpv6.h`, `icmpv6.c`
- `core/services/netstack/src/ndp.h`, `ndp.c`
- `core/services/netstack/src/checksum.h`, `checksum.c` (IPv6 pseudo-header and L4 wrappers)
- `core/services/netstack/src/ethernet.c` (ETH_P_IPV6 dispatch)
- `core/services/netstack/CMakeLists.txt`
- `quality/tests/test_ipv6_foundation.c`
- `quality/tests/host/CMakeLists.txt`
- `docs/reviews/BH-NET-P0-011A.md`

## Architecture

- Isolated IPv6 data-plane modules added to `netstack` without changing IPv4/ARP/UDP/TCP internals.
- IPv6 header parsing with version, traffic class, flow label, hop limit, payload length and next-header validation.
- Bounded extension-header traversal (max 4); fragments, jumbograms, and malformed options rejected.
- ICMPv6 echo and error messages with mandatory checksum validation and response rate limiting.
- Neighbor Discovery with bounded cache (32 entries), reachability states, solicited-node multicast, DAD foundation, prefix lifetime validation, SLAAC candidate generation.
- Ethernet dispatch updated for `ETH_P_IPV6`.
- IPv6 UDP checksum verification provided in isolation.

## Security

- No uncontrolled RA acceptance: RA parsing validates prefix lengths and lifetimes; no authenticated ND claimed.
- Rate limiting on ICMPv6 responses.
- Malformed packets and resource exhaustion fail closed.
- No kernel scheduling, DMA/IOMMU, syscall ABI, or TCP state machine changes.

## Verification

- Host test `test_ipv6_foundation` passes (address helpers, header parse, malformed rejection, checksum round-trip, NDP cache/expiry, DAD, prefix/SLAAC, ICMPv6 echo, host simulation).
- ASan and UBSan runs pass with no errors.
- Existing netstack regression sources still compile with updated dispatch.
- IPv6 header parsing throughput measured at approximately 10,000,000 packets/s on host (O2, single core).

## Notes

- Native dual-stack connectivity is not claimed; real network integration remains a follow-up.
- Router advertisement acceptance is intentionally conservative.
EOF
echo done