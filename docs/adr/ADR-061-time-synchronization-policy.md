---
title: Separate civil and synchronized time from kernel deadlines
status: Proposed
owner: Services Working Group
last_updated: 2026-12-31
tags:
  - architecture
  - timekeeping
  - services
  - networking
see_also:
  - ADR-026-native-monotonic-time-path.md
  - ADR-060-hardware-adaptive-time-and-deadlines.md
  - ../architecture/services/time-synchronization.md
---
# ADR-061: Separate civil and synchronized time from kernel deadlines

## Context

Calendar time, log correlation, device timestamps, PTP and NTP need an external reference. A clock adjustment or reference failure must not alter scheduler deadlines. Existing clock quality/drift logic is partial and the PTP backend has mock success; it is not a production time service.

## Decision (proposed)

- Local monotonic time stays independent of realtime updates. Realtime/UTC is a separately published correlation with monotonic time; suspend-aware elapsed/device/virtual domains retain explicit identity, quality and uncertainty.
- Use a capability-mediated time synchronization service for reference validation, selection, offset/rate policy and holdover. Drivers own hardware RTC, PPS, PHC and capture operations; network stack supplies transport/timestamps, not time authority. No NTP/PTP parser or policy in kernel.
- Only authorized operations may discipline realtime/device clocks. Use versioned consistent snapshots and fixed-width data if an interface is later proposed. No ABI numbers, layouts, operation IDs or new service catalogue entries are committed here.
- Stage RTC, NTPv4, NTS, PTP hardware timestamps, PPS/GNSS and virtual clock support according to product dependencies. Explicit loss of reference, uncertainty, stale and invalid quality, no fake timestamps. Network or wall clock cannot change RT budget/deadline state.
- Small profiles may omit the service entirely and expose local monotonic time; larger profiles compose optional providers. Do not require networking or TLS on MPU controllers without a need.

## Alternatives

Directly set the kernel scheduling clock from external sources (rejected because clock steps affect deadlines); place synchronization protocol in kernel (rejected due to privilege and attack surface); small local-only devices (valid option, not a substitute for synchronized products).

## Consequences

Consistent local deadlines and separately disciplined system/device time enable audit logs, industrial Ethernet, telecom, distributed sensor fusion and guest timekeeping. Requires authorization, secure reference bootstrap, clock correlation, quality/holdover telemetry, separate clock semantics and measured hardware accuracy. The proposal does not promise a PTP accuracy threshold or certify industrial systems.

## BH-TIME-003A host implementation boundary

The host implementation supplies a bounded PTPv2 end-to-end codec and
estimator, hardware-backend contract and deterministic virtual network. It
does not add a clock-control syscall, adjust realtime or hardware clocks,
provide real NIC timestamp capture or establish an industrial PTP precision
claim. Unsupported PHC backends must not return successful mock timestamps.
BMCA, Pdelay, transparent clocks and specialized profiles remain follow-up
work.

## References

[Time synchronization architecture](../architecture/services/time-synchronization.md), [timing roadmap](../roadmap/TIME-PRODUCTION-ROADMAP.md), [NTPv4](https://www.rfc-editor.org/rfc/rfc5905), [NTS](https://www.rfc-editor.org/rfc/rfc8915).
