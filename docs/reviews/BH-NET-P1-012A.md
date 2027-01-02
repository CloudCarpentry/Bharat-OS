# BH-NET-P1-012A — Native Ethernet VLAN, Layer-2 Bridge and MAC Learning Engine

## Scope

Added:
- `core/lib/bridge/vlan.h`, `core/lib/bridge/vlan.c`
- `core/lib/bridge/bridge.h`, `core/lib/bridge/bridge.c`
- `core/lib/CMakeLists.txt` (bharat_libbridge target)
- Host tests under `quality/tests/host/bridge/`
- `quality/tests/host/CMakeLists.txt` entries
- `docs/reviews/BH-NET-P1-012A.md`, `docs/testing/BH-NET-P1-012A-perf.md`

## Architecture

- Portable C11 library, no dynamic allocation in forwarding hot path.
- VLAN: 802.1Q parse/construct, VID 1..4094, PCP/DEI, access/trunk ports, membership bitmask, nested-tag rejection.
- Bridge: bounded port table, MAC learning, VLAN-scoped FDB, ageing, known-unicast, unknown-unicast/broadcast/multicast flooding within VLAN membership, static entries, port removal cleanup.
- Packet ownership reused via `packet_buf_t`; no copies in forwarding decision.

## Security

- Malformed frames rejected; resource exhaustion returns errors; no raw pointer crossing.

## Verification

- Host tests: test_vlan, test_bridge, test_bridge_fuzz (100k), test_fdb_lifecycle (20k), test_packet_ownership pass.
- ASan/UBSan clean.
- Cross-compile: riscv32-edge passes (bharat_libbridge).

## Notes

- No STP/loop prevention claimed.
- NAT, routing, firewall, hardware offload are separate.
