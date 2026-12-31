---
title: Networking Devices Roadmap
status: Proposed
owner: Networking Working Group
last_updated: 2026-12-28
tags:
  - roadmap
  - networking
  - router
  - firewall
  - ptp
see_also:
  - ../MASTER-PLATFORM-ROADMAP.md
  - ../CORE-SERVICES-ROADMAP.md
  - telecom-ran.md
---

# Networking Devices Roadmap

Production networking is a high-leverage shared subsystem required by routers, industrial gateways, AI servers, Android apps, Smart TVs, automotive Ethernet, and telecom nodes.

---

## 1. Development Work Packages

| Work Package | Development Scope |
|---|---|
| `BH-NET-001` | Production Ethernet and VirtIO NIC data path |
| `BH-NET-002` | Packet buffer pool and zero-copy transport |
| `BH-NET-003` | IPv4, IPv6, ARP, NDP, and ICMP |
| `BH-NET-004` | TCP and UDP socket services |
| `BH-NET-005` | DHCP and DNS |
| `BH-NET-006` | Routing and forwarding |
| `BH-NET-007` | Ethernet bridge and VLAN |
| `BH-NET-008` | Packet filtering and firewall policy |
| `BH-NET-009` | NAT and connection tracking |
| `BH-NET-010` | QoS and traffic shaping |
| `BH-NET-011` | VPN and secure tunnelling |
| `BH-NET-012` | Multiqueue NIC and CPU-aware packet processing |
| `BH-NET-013` | PTP hardware timestamps |
| `BH-NET-014` | Optional high-performance userspace packet processing |
| `BH-NET-015` | Router and firewall web configuration interface |

---

## 2. Measurable Benchmarking KPIs
Compare Native Bharat-OS networking, Bharat-OS Linux Personality networking, and Actual Linux on equivalent workloads:
- TCP throughput, UDP latency, and packets per second (PPS).
- CPU utilization, memory footprint, packet loss, and p95/p99 tail latency under load.

---

## 3. Proposed Capability Packs
`network/router`, `network/firewall`, `network/industrial_gateway`, `network/managed_switch`, `network/vpn_gateway`, `network/sdn_node`.

## Timing qualification dependency

BH-NET-013 requires real NIC hardware timestamps and explicit clock quality, not mock success. The [time synchronization architecture](../../architecture/services/time-synchronization.md) and [timing roadmap](../TIME-PRODUCTION-ROADMAP.md) also define NTP/NTS and PHC/PTP integration.
