---
title: Telecom, Cellular Modem & RAN Roadmap
status: Proposed
owner: Networking & Telecom Working Group
last_updated: 2026-12-28
tags:
  - roadmap
  - telecom
  - modem
  - ran
  - ptp
see_also:
  - ../MASTER-PLATFORM-ROADMAP.md
  - networking.md
  - ../../architecture/mobile/README.md
---

# Telephone Network, Telecom RAN and Modem Roadmap

Telecom enablement is partitioned into three distinct workstreams. Do not attempt to write a cellular baseband or full 5G stack from scratch first — build the deterministic OS facilities, timing, DMA, and compatibility layers that existing stacks require.

---

## 1. End-Device Modem & Telephony (`BH-TEL-001`..`008`)
Builds on existing simulated modem infrastructure (`docs/architecture/mobile/README.md`):

| Work Package | Development Scope |
|---|---|
| `BH-TEL-001` | UART AT-command transport |
| `BH-TEL-002` | USB modem transport |
| `BH-TEL-003` | QMI / MBIM modem integration |
| `BH-TEL-004` | SIM and network registration |
| `BH-TEL-005` | Cellular data connections |
| `BH-TEL-006` | SMS and call-control integration |
| `BH-TEL-007` | IMS / VoLTE integration where supported |
| `BH-TEL-008` | Power management and modem suspend/resume |

---

## 2. Telecom Core & Voice Services
IP networking/switching, SIP/RTP services, voice gateway, virtual network functions (VNFs), 4G/5G core integration, high availability, subscriber isolation, and telemetry. Start by running compatible open-source telecom software via the Linux personality, moving to native implementations only where performance or security benefits are empirically proven.

---

## 3. Radio Access Network — RAN (`BH-RAN-001`..`010`)

| Work Package | Development Scope |
|---|---|
| `BH-RAN-001` | PTP and hardware timestamp qualification |
| `BH-RAN-002` | Deterministic CPU and IRQ isolation |
| `BH-RAN-003` | High-throughput DMA and network transport |
| `BH-RAN-004` | SIMD / DSP signal-processing libraries |
| `BH-RAN-005` | SDR hardware abstraction |
| `BH-RAN-006` | High-speed fronthaul networking |
| `BH-RAN-007` | Simulated RAN workload benchmark |
| `BH-RAN-008` | Existing open-source RAN stack compatibility |
| `BH-RAN-009` | PHY acceleration and hardware integration |
| `BH-RAN-010` | Real-time radio processing qualification |

---

## 4. Proposed Capability Packs
`telecom/cellular_modem`, `telecom/voice_gateway`, `telecom/core_network`, `telecom/ran_du`, `telecom/ran_cu`, `telecom/ran_edge`, `telecom/sdr_lab`.

## Timing qualification dependency

BH-RAN-001 depends on real PHC/timestamp support, PTP domain/profile, holdover and independent reference evidence. Local RT deadlines must remain monotonic and independent of wall-clock correction. See [time synchronization architecture](../../architecture/services/time-synchronization.md) and [timing roadmap](../TIME-PRODUCTION-ROADMAP.md).
