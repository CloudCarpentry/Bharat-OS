---
title: Industrial Devices & Industry 4.0 Roadmap
status: Proposed
owner: Industrial & Edge Working Group
last_updated: 2026-12-28
tags:
  - roadmap
  - industrial
  - modbus
  - mqtt
  - ethercat
  - scpi
see_also:
  - ../MASTER-PLATFORM-ROADMAP.md
  - ../PRODUCT-DELIVERY-ROADMAP.md
  - ../../protocols/modbus.md
  - ../../protocols/mqtt.md
  - ../../protocols/scpi.md
---

# Industrial Devices and Industry 4.0 Roadmap

Industrial & embedded edge is **Priority 1** for Bharat-OS, building directly on existing monitoring, conveyor, watchdog/supervision, and Modbus/energy-meter work.

---

## 1. Required Services
- Sensor Hub & Actuator Manager (`BH-DOM-003`..`005`).
- Control-loop runtime, alarm & event manager, industrial device registry.
- Time-series data logger, industrial HMI, secure telemetry, local configuration.
- Watchdog supervision and deterministic safe-state recovery (`BH-SAFE-001`).

---

## 2. Protocol & Stack Work Packages

| Work Package | Protocol or Capability |
|---|---|
| `BH-IND-001` | Modbus RTU over real UART / RS-485 |
| `BH-IND-002` | Modbus TCP over the real network stack |
| `BH-IND-003` | MQTT client and industrial gateway |
| `BH-IND-004` | OPC UA integration |
| `BH-IND-005` | Time-series data logging with persistent storage |
| `BH-IND-006` | IEC 61131-3-compatible control runtime evaluation |
| `BH-IND-007` | EtherCAT master integration and timing qualification |
| `BH-IND-008` | Industrial alarm and fault handling |
| `BH-IND-009` | Device provisioning, OTA update, and remote diagnostics |
| `BH-IND-010` | SCPI instrument control for semiconductor test equipment |

---

## 3. Target Demonstration Products & Packs
- **Demonstrations**: Energy monitoring device, PLC-style conveyor controller, temperature controller, industrial protocol gateway, smart water pump, manufacturing monitor, semiconductor lab instrument controller, factory touch-panel computer.
- **Proposed Packs**: `industrial/monitor`, `industrial/conveyor`, `industrial/automation`, `industrial/plc`, `industrial/scada_hmi`, `industrial/protocol_gateway`, `energy/monitoring`, `semiconductor/validation`. *(Extend existing manifests under `delivery/packs/` rather than duplicating.)*

> **Maturity Reconciliation Rule**: Never mark an industrial protocol as "complete" monolithically. Always record separate evidence for: (1) protocol library implemented, (2) host-tested, (3) simulated transport in Bharat-OS, (4) real UART/Ethernet driver integration, and (5) verified on physical hardware.
