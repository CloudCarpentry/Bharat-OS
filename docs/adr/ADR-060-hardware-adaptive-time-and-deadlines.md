---
title: Hardware-adaptive monotonic time and deadlines
status: Proposed
owner: Kernel Working Group
last_updated: 2026-12-31
tags:
  - architecture
  - scheduler
  - timers
see_also:
  - ADR-026-native-monotonic-time-path.md
  - ADR-057-time-budgets.md
  - ../architecture/kernel/hardware-adaptive/KTIMER-001-deadline-engine.md
---
# ADR-060: Hardware-adaptive monotonic time and deadlines

## Context

Bharat-OS has a monotonic ns clock, per-core periodic timer, tickless idle and counter-based execution accounting. Many waits still convert to ticks (1 ms / 2 ms on primary QEMU board policies), and budget enforcement and period admission are tick-influenced. Clock granularity is not dispatch latency; guessed frequencies and unqualified comparators cannot establish RT guarantees.

## Decision (proposed)

1. Retain the monotonic 64-bit time abstraction of ADR-026; use explicit units and absolute deadlines internally. Do not silently alter existing public time units or syscall numbers. Review all compatibility semantics before migration.
2. Each CPU owns its deadline queue and event comparator. Use existing bounded message coordination with ID/generation for remote cancellation/migration, no remote runqueue mutation. Expiry, cancellation and rearm are race-safe and idempotent as applicable. Deadline cannot be lost or fired twice by migration.
3. Choose the earliest eligible sleep, wait, budget, release, slice or maintenance deadline. Use a bounded queue appropriate to configured resources. Coarse periodic fallback remains explicit. Timing wheels are optional for noncritical long timers after benchmarking, not mandatory on small builds.
4. Separate clocksource capability from clock-event capability. Detect frequency/provenance, width, min/max comparator, rounding, skew and idle/suspend behavior; use verified hardware acceleration (absolute comparator, TSC-deadline, Sstc, etc.) only if available. Fail closed for required but unqualified timing, never fake success.
5. Preserve GP/RT/MIX policy, affinity, priorities, capabilities, resource limits and existing budget interface. Service chooses policy; kernel enforces. A hard deadline requires measured interference bounds and product admission; timer precision alone is insufficient. Do not require a high tick frequency globally.
6. Keep civil/network clock policy outside kernel scheduling, per proposed [ADR-061](ADR-061-time-synchronization-policy.md). Test hardware and event-to-thread latency separately. No ABI, maturity registry, runtime or qualification-gate change is made by adopting this proposal for discussion.

## Alternatives

| Approach | Trade-off |
|---|---|
| Increase periodic tick rate for every core | Simple, extra IRQ overhead and power consumption, still quantized |
| Fixed periodic mode only | Small fallback but limits sub-tick decisions |
| Mandatory heap + wheel on every target | Unnecessary footprint on tiny builds |
| Local deadline queue with qualified fallback (proposed) | More event races and qualification work, better hardware utilization |

## Consequences

Potentially lower jitter and interrupt load, more accurate budget enforcement, common native/personality timeout semantics and small-profile footprint control. Requires counter calibration and wrap tests, IRQ/lock bounds, ownership/migration stress, queue exhaustion, power/clock changes, four-core or applicable SMP tests, and independent physical timing evidence. Cannot promise hard RT or particular ns/µs wakeups on the basis of this ADR.

## References

[Detailed engine](../architecture/kernel/hardware-adaptive/KTIMER-001-deadline-engine.md), [timing tiers](../architecture/kernel/timing/README.md), [production plan](../roadmap/TIME-PRODUCTION-ROADMAP.md).
