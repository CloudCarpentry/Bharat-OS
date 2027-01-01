---
title: BH-NET-UDP-DNS-001 UDP Datagram Reliability and DNS Validation Review
status: Draft
owner: Networking Working Group
last_updated: 2026-12-30
tags:
  - review
  - network
  - udp
  - dns
  - security
see_also:
  - ../architecture/network-architecture.md
  - ../reviews/BH-NET-STREAM-001.md
  - ../reviews/BH-NET-RUNTIME-001A.md
---

# BH-NET-UDP-DNS-001 UDP Datagram Reliability and DNS Validation Review

## Scope

This change fixes defects in the existing netstack UDP/IPC receive path and the
existing DNS client. It reuses the existing socket table, netbuf, UDP layer,
DNS client and injected RNG hooks. It adds no second UDP or DNS stack.

Modified files:

- `core/services/netstack/src/netstack_ipc.h`
- `core/services/netstack/src/netstack_ipc.c`
- `core/lib/net/include/net/dns_client.h`
- `core/lib/net/src/dns_client.c`
- `core/services/netstack/src/netstack_services.h`
- `core/services/netstack/src/netstack_services.c`
- `quality/tests/host/test_netstack_udp_dns.c`
- `quality/tests/host/CMakeLists.txt`

No kernel scheduler, CPU management, allocator, DMA/IOMMU, VirtIO hardware
integration, native IPC authority or MQTT code was changed.

## Defects reproduced before the fix

- The IPC UDP receive queue was a byte ring. Two datagrams arrived as one
  stream, a short receive split a datagram, and a full queue copied a partial
  datagram instead of dropping it whole.
- The IPC UDP metadata kept only one `last_src_ip`/`last_src_port` pair, so
  datagrams from multiple senders lost their sender association.
- Zero-length UDP datagrams and datagrams larger than the IPC payload bound
  were handled silently or partially.
- The DNS client accepted responses from the wrong server IP (the UDP wrapper
  checked only source port 53). It did not validate authority/additional
  sections or reject trailing bytes, and it could reuse a transaction ID while
  another query with the same ID was pending or while a retired reply could
  still arrive.
- Netstack services used a fixed DNS source port and accepted a missing DNS RNG
  hook at initialization; DNS resolution then failed later instead of failing
  closed at service setup.

## Implemented behavior

- UDP IPC receive uses a bounded four-entry datagram queue. Each entry keeps
  the full datagram payload plus its sender IP and source port.
- Queue overflow and datagrams larger than `NETSTACK_IPC_MAX_PAYLOAD` are
  dropped whole (tail drop); no partial datagram is queued.
- A receive buffer smaller than the datagram returns the prefix and discards
  the rest of that datagram. The next receive starts at the next datagram.
- Zero-length datagrams are preserved. Empty receive returns
  `NETSTACK_IPC_ERR_AGAIN`.
- `dns_client_input_from()` validates transaction ID, configured server IP,
  source port 53, expected question name/type/class, response flags, all
  resource-record section bounds and exact packet length. Malformed,
  unsolicited, mismatched and stale responses return `-1` without consuming
  the pending query.
- DNS transaction IDs must be unique among pending queries and must not reuse
  a recently retired ID for the same name. Missing, zero, failing or exhausted
  entropy fails closed.
- `netstack_services_init()` requires the DNS RNG and derives the DNS UDP
  source port from the existing RNG hook in the dynamic port range. It fails
  closed if entropy is missing or binding fails.
- The DNS UDP receive callback passes source IP and port to the validating
  input function.

## Verification evidence

| Check | Command | Status |
|---|---|---|
| New host suite | GCC build and run `quality/tests/host/test_netstack_udp_dns.c` with the netstack/DNS sources | PASS |
| Existing UDP boundary suite | GCC build and run `quality/tests/test_netstack_boundary.c` | PASS |
| Existing DHCP/DNS suite | GCC build and run `test_net_dhcp_dns.c` | PASS |
| Existing netstack DHCP/DNS/TCP integration | GCC build and run `test_netstack_dhcp_dns_tcp.c` | PASS |
| Existing netstack IPC suite | GCC build and run `test_netstack_ipc.c` | PASS |
| Existing netstack stream suite | GCC build and run `test_netstack_stream.c` | PASS |
| Existing netstack native service suite | GCC build and run `test_netstack_native_service.c` | PASS |
| ASan + UBSan new suite | `gcc -fsanitize=address,undefined -fno-omit-frame-pointer`; run with `ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1` | PASS |
| ASan + UBSan existing DHCP/DNS | Same flags on `test_net_dhcp_dns.c` | PASS |

## Limitations

- Tests are host tests with deterministic RNG hooks and simulated packet
  injection. They are not external network qualification, QEMU network
  qualification or real-hardware testing.
- The legacy prototype under `core/services/network/netstack/` was inspected
  but not changed; the active implementation is `core/services/netstack/`.
- No TCP, MQTT, allocator, DMA, VirtIO or kernel IPC authority behavior was
  changed.
- DNS over TCP, DNSSEC validation and retry over TCP are out of scope.
