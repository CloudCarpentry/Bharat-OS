# Network Tree Consolidation Proposal

> **Status:** Proposal only — **no files or directories have been deleted.** Requires owner sign-off before removing any tree.

## 1. Current Overlapping Trees

| Tree | Build Wiring | Host Tests | Runtime Model & Contents |
|---|---|---|---|
| `core/services/netstack/` + `core/services/netmgr/` | Wired in `core/services/CMakeLists.txt` (lines 67–68) as the forward path; `netmgr` is also listed in `delivery/status/components.yaml` and `tools/agents/context_map.yaml`. | `host_test_netstack_phase2`, `host_test_netstack_boundary`, `host_test_netstack_tcp` (in #1157/#1158), `host_test_netmgr_address_table`, `host_test_netmgr_interface_table`, `test_netmgr_caps*`, `test_netmgr_ipc_contract`. | **Data plane (`netstack`)**: freestanding (`-ffreestanding -nostdlib`), zero dynamic allocation, IPv4, ARP, ICMP, UDP (fixed in #1156), TCP state machine (#1157) + bounded retransmission (#1158), loopback, Ethernet framing, virtio adapter (currently backed by `netstack_stubs.c`). **Control plane (`netmgr`)**: freestanding, interface/address/route/neighbor tables, driver health/policy, IPC dispatcher & contract validation. |
| `core/services/network/` (`netmgr/` + `netstack/`) | **Not wired** in any `CMakeLists.txt`, `.cmake`, or target YAML. | None. | Prototype/mock scaffold (313 lines total across 10 files). Uses hosted libc (`<stdio.h>`, `<unistd.h>`, `printf`, `sleep`). `netstack_port.c` uses a `dummy_tx` that prints and frees packets; `netmgr_api.c` prints and returns `"UP, DHCP BOUND"`; `netmgr_policy.c` always returns `1` (allow by default). Does reference `core/lib/net/` (`dhcp_client.h`, `dns_client.h`, `netif.h`, `route.h`, `arp.h`, `ipv4.h`, `udp.h`). |
| `core/services/legacy/net/` | Wired only behind legacy guard in `core/services/CMakeLists.txt` (line 61, comment: `TODO(PR3.1-TRANSITION): This is the legacy network path. netmgr and netstack are the forward path.`). | None. | Deprecated monolithic placeholder (346 lines total across 8 files). Combines control plane and data plane in one domain; `README.md` explicitly states: *"Do not extend this module for new features."* |

Supporting shared libraries (distinct from the three overlapping service trees):
- `core/lib/net/` (766 lines across 22 files): Shared networking headers/types used by `netmgr` tests (`ipc_contracts`, `test_netmgr_address_table`, `test_netmgr_interface_table`, `test_netmgr_caps`) plus minimal DHCP/DNS client helpers currently only called by `core/services/network/netstack/`.
- `core/stacks/network/` (102 lines): `skb.c` / `skb.h`, linked by `core/services/core/subsysmgr/` and optionally by `netstack`.
- `core/services/netfast/`: Optional fast-path stub (`core/services/CMakeLists.txt` line 70).

## 2. Recommendation

**Keep `core/services/netstack/` (data plane) + `core/services/netmgr/` (control plane)** as the single canonical network architecture.

### Why
1. **Matches Bharat-OS architectural boundaries:** Separates deterministic packet-processing mechanisms (`netstack`) from control-plane policy, route/interface orchestration, and capability-checked IPC dispatch (`netmgr`).
2. **Freestanding & embedded-ready:** Built with `-ffreestanding -nostdlib` and fixed-size static tables (no `malloc`, no `<stdio.h>`/`sleep()`), making it directly usable across mobile, automotive, IoT, edge, and drone targets.
3. **Already wired and tested:** Only tree actively registered in `core/services/CMakeLists.txt`, `delivery/status/components.yaml`, `tools/agents/context_map.yaml`, and `quality/tests/host/CMakeLists.txt` (passing under both `host-test` and `host-test-asan`).
4. **Protocol correctness lives here:** UDP length/padding fixes (#1156), RFC 793 TCP state machine (#1157), and bounded retransmission with controllable monotonic clock (#1158) are all implemented here.

## 3. Proposed Actions (Pending Owner Approval)

Nothing is deleted by this proposal. If approved, follow these separate, small PRs:

1. **Before deleting `core/services/network/`:**
   - Decide whether to port the minimal DHCP/DNS client wiring concepts (`core/services/network/netstack/netstack_dhcp.c`, `netstack_dns.c`) onto `core/services/netstack/`'s freestanding UDP socket API (and note that `core/lib/net/src/udp.c` currently omits checksum calculation and `udp_len < 8` validation, so do not switch `netstack` to it without hardening it first).
   - Remove `core/services/network/` once confirmed no external experiment relies on it (zero in-repo CMake references exist today).
2. **Before deleting `core/services/legacy/net/`:**
   - Verify no active target enables the `core/services/CMakeLists.txt` legacy transition flag that builds `legacy/net`.
   - Remove `core/services/legacy/net/` and the `TODO(PR3.1-TRANSITION)` branch in `core/services/CMakeLists.txt`.
3. **Keep `core/lib/net/`** as the shared type/address library (and prune or harden unused `ipv4.c`/`udp.c` parser helpers so there is only one packet-parsing implementation).
4. **Keep `core/stacks/network/`** (`skb`) and `core/services/netfast/` out of scope of this cleanup until `subsysmgr` and fast-path requirements are finalized.
5. **Follow-up (separate milestone, after cleanup):**
   - Replace `core/services/netstack/src/netstack_stubs.c` with real capability-mediated virtio-net driver IPC and wire `tcp_set_clock()` to the monotonic HAL timer so mobile, automotive, IoT, edge, and drone targets can use `netstack` end-to-end.
