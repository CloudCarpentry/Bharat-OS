# Bharat-OS `services/netstack`

## Role

Data plane for networking:
- packet processing
- TCP/IP stack
- transport protocols

The minimum universal IP stack for Bharat-OS.
Handles basic IPv4/IPv6, UDP, TCP, and ARP/NDP.

## Status
* **Current:** Partial implementation.
  - Core protocol modules exist for IPv4, ARP, ICMP, UDP, TCP, socket table, loopback, and Ethernet framing helpers.
  - TCP stack includes the RFC 793 state machine, bounded retransmission, and stream IPC semantics with receive-window backpressure, explicit connect/send/receive status results, buffered-before-EOF delivery, and ownership/generation checks.
  - Checksum and packet-buffer helper utilities are implemented.
  - The host TCP reliability suite exercises integrated recovery, reassembly, flow control, and resource cleanup, plus 100,000 deterministic IPv4 mutation cases and independent checksum-reference comparisons. Packet buffers reject invalid bounds; IPv4 rejects undersized lengths and unsupported fragments.
  - Receive checksum "OK" flags are advisory until the backend can attach trustworthy per-packet verification metadata; IP, TCP, UDP, and ICMP continue software validation. Pending transmit checksum requests are completed in software because the current adapter accepts raw frame bytes without offload metadata or completion semantics. The default TCP congestion-window ceiling remains 65,535 bytes; profiles may override `TCP_CC_MAX_CWND` only when configured retransmission quotas, buffers, and product memory policy support that capacity.
  - `BHARAT_HOST_NETSTACK_EXTENDED_STRESS=ON` adds a simulator configuration with a 262,144-byte congestion-window limit, 128 provisioned retransmission entries, scaled 262,144-byte peer windows, and an exact 200,000-byte stream oracle; it asserts peak bytes in flight exceed 65,535 bytes.
  - Service startup now validates boot-session identity, initializes the socket table and IPC metadata, registers an endpoint, and runs a bounded event loop with timer-deadline waits and deferred loopback delivery. Authenticated envelope dispatch, explicit network-service right mapping, and draft bounded transfer buffers exist in `netstack_auth`, `netstack_transport`, `netstack_transfer`, and `netstack_runtime` (host-tested; see `docs/reviews/BH-NET-RUNTIME-001A.md`).
  - The full 280/276-byte socket IPC wire messages exceed every profile endpoint ceiling. A compact 28/24-byte draft control message fits default/NUMA profiles; the RTOS 8-byte contract payload requires a separate smaller design and fails closed today. Native runtime/QEMU evidence, real shared-memory capability mapping and the real virtio-net driver path remain blocked follow-ups.
  - IPv6 UDP transport, bounded endpoint queues, per-interface IPv6 routing, route/neighbor expiry, PMTU tracking, dual-stack isolation, NDP validation and a two-segment simulated network are implemented in `ipv6_udp`, `ipv6_route`, and host test/demo/benchmark targets (`test_ipv6_udp_routing`, `demo_ipv6_network`, `bench_netstack_ipv6`); see `IPV6_UDP_ROUTING.md`.
* **Roadmap:** Full capability-safe, multi-queue IP stack with broader transport/runtime coverage, including a complete TCP state machine and connection tracking.
