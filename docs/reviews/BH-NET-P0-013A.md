# BH-NET-P0-013A — Bounded IPv4/IPv6 Packet Filtering and Firewall Policy Engine

## Scope

Added:
- `core/lib/firewall/bh_firewall.h`, `core/lib/firewall/bh_firewall.c`
- `core/lib/CMakeLists.txt` (`bharat_libfirewall`, links `bharat_libbridge`)
- Host tests and benchmark under `quality/tests/host/firewall/`
  (`test_firewall_classify`, `test_firewall_rules`, `test_firewall_conntrack`,
  `test_firewall_fuzz`, `test_firewall_lifecycle`, `test_firewall_oracle`,
  `test_virtual_appliance`, `bench_firewall`, `fw_test_util.h`)
- `quality/tests/host/CMakeLists.txt` firewall host test and benchmark targets
- `docs/architecture/networking/FIREWALL_ENGINE.md`
- `docs/testing/BH-NET-P0-013A-perf.md`

No changes to netstack, netmgr, product network policy, VLAN/bridge library,
kernel, NI/DMA, ADR-056, or socket ABI.

## Architecture

- Portable, freestanding C11, bounded tables configured at create time.
- Reuses `bh_vlan_parse_frame` / VLAN helpers from `core/lib/bridge/vlan.c`
  and accepts `packet_buf_t` in addition to raw frames.
- Classification: interface, direction, IPv4/IPv6 family, source/destination
  address and CIDR prefix, protocol, source/destination port range, ICMP/
  ICMPv6 type, VLAN ID (0 = untagged), packet length.
- Malformed frames are rejected before matching and always dropped;
  unsupported IPv6 extension headers (ESP, No Next Header, >4 extensions) are
  rejected and always dropped.
- Fragments: first fragment classified normally; non-first fragments have no
  transport fields and cannot match port/ICMP-type rules. IPv6 duplicate
  fragment header is malformed.
- Ordered rule table: `DROP`/`ACCEPT`, explicit default policy (new contexts
  default to `DROP`), ascending priority with stable load-order tie-break,
  first-match, per-rule byte/packet counters, validated batch loading, atomic
  table swap under optional lock hooks, hard limits fail safely with old table
  preserved.
- Bounded connection tracking: TCP/UDP tuple, reverse-flow lookup, bounded
  table, per-protocol quotas, idle expiry, generation numbers, exhaustion
  leaves filtering decision intact. TCP becomes `ESTABLISHED` only after the
  SYN / SYN+ACK / ACK handshake, never from an ACK flag alone.
- Offload extension point via `bh_fw_offload_ops_t`; software table remains
  authoritative and offload failure is counted, not policy-widening.
- No per-packet heap allocation, no per-packet logging, in-place parsing.

## Security

- Fail closed on malformed and unsupported packets even with default `ACCEPT`.
- New, unconfigured firewall contexts deny by default.
- Rule and flow limits are explicit and bounded; no unbounded allocation.
- Invalid rule batches cannot replace a live rule table.
- Flow exhaustion does not bypass filtering and does not evict valid flows.
- No capability, usercopy or trust-boundary surface changed; engine is isolated
  from permanent product policy activation.

## Verification Evidence

All commands run from the repository root on Linux x86_64 with GCC 13.3.0.

| Gate | Command / method | Status |
|---|---|---|
| Firewall host tests (all 7) | GCC `-std=c11 -O2 -Wall -Wextra -Werror -UNDEBUG` build and run | PASS |
| 100,000 malformed/random iterations | `test_firewall_fuzz` | PASS |
| 20,000 randomized rule/flow lifecycle ops | `test_firewall_lifecycle` | PASS |
| Independent rule-matching oracle | `test_firewall_oracle` (30,000 comparisons) | PASS |
| ASan + UBSan | All 7 firewall tests built with `-fsanitize=address,undefined -fno-sanitize-recover=all` and run | PASS |
| Virtual firewall appliance | `test_virtual_appliance` (forward, drop, VLAN isolation, IPv4/IPv6 independence, malformed, default deny, rule replacement, exhaustion) | PASS |
| Existing VLAN/bridge regression | `test_vlan`, `test_bridge`, `test_bridge_fuzz`, `test_fdb_lifecycle`, `test_packet_ownership` built and run | PASS |
| Existing IPv4/TCP/UDP phase 2 regression | `test_netstack_phase2` built and run | PASS |
| Existing IPv6 foundation regression | `test_ipv6_foundation` built and run | PASS |
| Existing IPv6 UDP/routing regression | `test_ipv6_udp_routing` built and run | PASS |
| Existing IPv4/UDP boundary regression | `test_netstack_boundary` built and run | PASS |
| Existing TCP regression | `test_netstack_tcp` built and run | PASS |
| Existing UDP/DNS regression | `test_netstack_udp_dns` built and run | PASS |
| Benchmark 16/64/256/1024 rules | `bench_firewall` (`-O2`) | PASS; results in `docs/testing/BH-NET-P0-013A-perf.md` |
| QEMU five-target matrix | QEMU, cross toolchains and Renode not installed in this environment; not required for portable host-only library | BLOCKED (tools not installed) |
| CMake preset build | `cmake` not installed in this environment; targets wired in CMake and verified with direct GCC builds | BLOCKED (tool missing) |

## Documentation

- `docs/architecture/networking/FIREWALL_ENGINE.md`: classification, fragment
  and extension-header handling, rule engine, connection tracking, security,
  offload extension point and appliance demonstration.
- `docs/testing/BH-NET-P0-013A-perf.md`: benchmark methodology, throughput,
  p50/p95/p99 lookup latency and per-rule/per-flow memory.

## Diff Hygiene

No generated files, third-party files, or unrelated modifications. The merged
VLAN/bridge implementation is unmodified; the firewall library only calls its
public parsing helpers.
