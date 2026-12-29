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
  - Main daemon loop is still scaffolded; IPC handler registration, real NIC driver path, timer/driver poll integration, and full runtime orchestration are in progress (see `docs/reviews/BH-NET-STREAM-001.md`).
* **Roadmap:** Full capability-safe, multi-queue IP stack with broader transport/runtime coverage, including a complete TCP state machine and connection tracking.
