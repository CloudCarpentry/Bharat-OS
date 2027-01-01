---
title: Hardware-adaptive monotonic time and deadlines
status: Accepted
owner: Kernel Working Group
last_updated: 2027-01-01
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

## Status

Accepted by the owner on 2026-12-31, with the order of work and the answers of [BH-RT-ADMISSION-001D](../reviews/BH-RT-ADMISSION-001D-interference-and-exact-time.md#the-steps):

- First the units and the source of the clock rate (007A), then absolute times under the existing tick (007C), then the queues (007B), then their use, budgets first (007F). Each is a pull request of its own.
- Public units stay. A sleep of 1 is one tick, however long the tick of a board is.
- Budgets of CPU time are refused if the rate of the clock is only a guess. Other programs run as before.

| Step | State |
|---|---|
| 007A | Built: names, one checked conversion, source of the rate, refusal. A wait of the mapping messages mixed milliseconds with counter steps and is 10 ms now |
| 007C | Built: `hal_timer_set_deadline()` on five ports, the tick and the idle sleep on top of it. x86_64 still counts down |
| 007B | Built for sleeps and for waits with a limit: one queue for each CPU |
| 007F, budgets | Built: the timer interrupts when a budget, the time for the system or the time for locks is used up, and when a period starts. A CPU has at most 7 budgets, so they are no entries of the queue: the CPU remembers the first start of a period |
| 007F, sleeps and time limits | Built: what is given as a time ends at that time. What the interface counts in ticks still ends at a tick: native sleeps, native waits for a word, and messages. Time slices count ticks too |

## Decision

1. Retain the monotonic 64-bit time abstraction of ADR-026; use explicit units and absolute deadlines internally. Do not silently alter existing public time units or syscall numbers. Review all compatibility semantics before migration.
2. Each CPU owns its deadline queue and event comparator. Use existing bounded message coordination with ID/generation for remote cancellation/migration, no remote runqueue mutation. Expiry, cancellation and rearm are race-safe and idempotent as applicable. Deadline cannot be lost or fired twice by migration.
3. Choose the earliest eligible sleep, wait, budget, release, slice or maintenance deadline. Use a bounded queue appropriate to configured resources. Coarse periodic fallback remains explicit. Timing wheels are optional for noncritical long timers after benchmarking, not mandatory on small builds.
4. Separate clocksource capability from clock-event capability. Detect frequency/provenance, width, min/max comparator, rounding, skew and idle/suspend behavior; use verified hardware acceleration (absolute comparator, TSC-deadline, Sstc, etc.) only if available. Fail closed for required but unqualified timing, never fake success.
5. Preserve GP/RT/MIX policy, affinity, priorities, capabilities, resource limits and existing budget interface. Service chooses policy; kernel enforces. A hard deadline requires measured interference bounds and product admission; timer precision alone is insufficient. Do not require a high tick frequency globally.
6. Keep civil/network clock policy outside kernel scheduling, per proposed [ADR-061](ADR-061-time-synchronization-policy.md). Test hardware and event-to-thread latency separately.

## Alternatives

| Approach | Trade-off |
|---|---|
| Increase periodic tick rate for every core | Simple, extra IRQ overhead and power consumption, still quantized |
| Fixed periodic mode only | Small fallback but limits sub-tick decisions |
| Mandatory heap + wheel on every target | Unnecessary footprint on tiny builds |
| Local deadline queue with qualified fallback (chosen) | More event races and qualification work, better hardware utilization |

## Consequences

Potentially lower jitter and interrupt load, more accurate budget enforcement, common native/personality timeout semantics and small-profile footprint control. Requires counter calibration and wrap tests, IRQ/lock bounds, ownership/migration stress, queue exhaustion, power/clock changes, four-core or applicable SMP tests, and independent physical timing evidence. Cannot promise hard RT or particular ns/µs wakeups on the basis of this ADR.

## References

[Detailed engine](../architecture/kernel/hardware-adaptive/KTIMER-001-deadline-engine.md), [timing tiers](../architecture/kernel/timing/README.md), [production plan](../roadmap/TIME-PRODUCTION-ROADMAP.md).
