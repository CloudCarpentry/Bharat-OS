---
title: Time and timing platform architecture
status: Proposed
owner: Architecture Working Group
last_updated: 2026-12-31
tags:
  - architecture
  - timers
  - timekeeping
see_also:
  - ../hardware-adaptive/KTIMER-001-deadline-engine.md
  - ../../services/time-synchronization.md
  - ../../../roadmap/TIME-PRODUCTION-ROADMAP.md
---
# Time and timing platform

This is a proposed reusable timing architecture from microcontrollers to servers. See [deadline engine](../hardware-adaptive/KTIMER-001-deadline-engine.md), [time synchronization](../../services/time-synchronization.md), [OS comparison](os-timer-comparison.md) and [roadmap](../../../roadmap/TIME-PRODUCTION-ROADMAP.md).

![Timing composition tiers](../../../assets/architecture/timing/timing-capability-tiers.svg)

| Tier | Device examples | Selectable hardware and functions | Benefits, not guarantees |
|---|---|---|---|
| T0 Micro | Sensor, BMS, tiny ECU | Basic counter, compare, low-power RTC, static timers | Minimal storage and interrupts |
| T1 Embedded | PLC, drone, MCU motor controller | Counter + one-shot, capture/PWM, watchdog, bounded queue | Periodic control and event timestamps |
| T2 Edge | Mobile, TV, GUI, gateway | SMP counters, per-core events, sleep-aware time, optional RTC/NTP | Responsive userland and energy |
| T3 Industrial / telecom | Robot, automotive Ethernet, TSN, RAN | Qualified comparator, PHC, hardware timestamps, PPS / GNSS, PTP | Correlation across machines and bounded local work |
| T4 Server | Network appliances, AI, hypervisor | Scalable queues, stable cross-core clock, optional NIC PHC, virtual clock/event path | Tenant isolation, scalable timeout handling and guest time |

T-tier naming is a planning convention, not a maturity ranking, new mandatory profile, or a direct mapping to H0–H4. Low-end industrial devices can need PTP while high-end desktops do not. Real capabilities come from discovered hardware and product requirements.

| Timing domain | Owner | What it is used for |
|---|---|---|
| Raw counter | Architecture / HAL | Monotonic measurement base |
| Monotonic time | Kernel | Scheduler, budgets, IPC and timeouts |
| Suspend-aware elapsed | Kernel + power hooks (planned where missing) | Elapsed time including suspend if qualified |
| Realtime / UTC | Time service with checked kernel publication (planned) | Civil date/time, logs, certificate policy |
| Device clock / PHC | Driver with authority (planned) | Hardware timestamping and correlation |
| Virtual guest clock | Hypervisor mechanisms and service (planned) | Guest clock continuity and timer injection |

![Four measures of time](../../../assets/architecture/timing/clock-resolution-vs-latency.svg)

The current implementation provides monotonic time, tick-based waits and tickless idle. Future work is deadline-based wakeup, clock quality, synchronized wall time, physical board evidence and per-product guarantees. A product may decline a timing function explicitly; it must not claim support merely because a high-frequency counter exists.
