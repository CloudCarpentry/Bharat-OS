---
title: Clock synchronization and time service
status: Proposed
owner: Services Working Group
last_updated: 2027-01-02
tags:
  - architecture
  - services
  - timekeeping
  - networking
see_also:
  - ../kernel/timing/README.md
  - ../../adr/ADR-061-time-synchronization-policy.md
  - ../../roadmap/TIME-PRODUCTION-ROADMAP.md
---
# Clock synchronization and time service

**Proposed.** Local monotonic time is the scheduling mechanism; civil/network time is a separate service policy. Never adjust outstanding monotonic timeouts because a wall clock is corrected. Today [drift estimation](../../../core/services/time_sync/drift.c) and [quality evaluation](../../../core/services/time_sync/quality.c) are foundations, while the [time service entry](../../../core/services/time_sync/main.c) prints and exits and the [PTP driver](../../../core/drivers/devices/ptp_clock/ptp_clock.c) returns a mock zero timestamp. These are not live synchronization or hardware timestamp evidence.

**BH-TIME-002A host-verified NTP foundation.** Isolated RFC 5905 client protocol and estimation modules now exist: [packet codec](../../../core/services/time_sync/ntp_packet.c), [timestamp arithmetic](../../../core/services/time_sync/ntp_timestamp.c), [bounded client engine](../../../core/services/time_sync/ntp_client.c) and a [deterministic virtual server/network](../../../core/services/time_sync/ntp_sim.c) for host tests. The supported client subset is a 48-byte NTPv4 client request/response path with explicit rejection of unsupported extension/authentication formats, `RATE`/`DENY`/`RSTR` Kiss-o'-Death handling, checked 64-bit offset/delay arithmetic, era resolution only from an explicitly supplied reference, bounded multi-source filtering with outlier and disagreement reporting, and bounded holdover quality states. Packets are marked unauthenticated. The client only outputs candidate correlation samples and reports; it has no clock-control authority and does not change monotonic time or deadlines. Host simulation evidence and direct GCC commands are in [BH-TIME-002A evidence](../../reviews/BH-TIME-002A-ntp-client-evidence.md). This is not real-network or production synchronized clock evidence, and NTS/TLS, native transport integration, hardware timestamps and kernel clock publication remain separate tasks.

![Clock synchronization paths](../../assets/architecture/timing/time-synchronization-plane.svg)

**BH-TIME-003A host PTP foundation.** The PTP protocol path is isolated into
a bounded PTPv2 codec, fixed-point timestamp estimator and virtual network.
The initial profile accepts Sync, Follow_Up, Delay_Req, Delay_Resp and
Announce packets in domain-scoped, 16-bit sequence-correlated forms. Peer
delay, BMCA, transparent clocks, one-step-only operation and specialized
telecom profiles are explicitly unsupported.

The PTP engine provides two-step end-to-end correlation, correction-field
processing, path-delay and offset candidates, bounded sample history, stale
reference detection, holdover and candidate drift reporting. It has no
clock-control authority and does not change monotonic, realtime or scheduler
state. The PTP driver exposes an explicit hardware backend contract; without a
backend it reports unsupported/unavailable, and only a deterministic simulated
backend is provided for host tests. Actual NIC PHC/PHC adjustment and physical
cross-timestamp integration remain out of scope.

| Layer | Responsibility |
|---|---|
| Architecture / HAL | Stable monotonic clock and qualified counter/event capabilities |
| Device driver | RTC, always-on counter, PPS capture, NIC PTP hardware clock (PHC), device timestamp capture; real status on read/adjust |
| Network stack | Bounded transport and packet timestamps; no clock policy |
| Time synchronization service | Validate sources, estimate offset/drift/uncertainty, select source, discipline realtime/PHC, holdover and quality reporting |
| Kernel checked publication | Only an authorized clock-control operation may update a versioned clock mapping; no unrestricted wall-clock writes |
| SDK / personalities | Read clock domains with explicit semantics: native, Linux, Android, Windows; wall-clock changes handled according to each contract |
| Supervisor | Product source policy, access grant, fail-safe response, diagnostics and auditing |

## Clock mapping and ownership

Use an explicitly correlated tuple (source/domain ID, monotonic reference, realtime reference, rate, uncertainty, generation, quality, last update), not one unlabelled integer. This is a conceptual model, not a locked UAPI. Atomic reader snapshots or a versioned publication must prevent torn 64-bit state even on 32-bit. Read access to ordinary monotonic time remains consistent with ADR-026; changing clocks, registering references, hardware adjust and sensitive timestamps require explicit scoped capabilities. No shared mutable cross-core shortcuts; a single documented time-service authority owns policy. Kernel scheduler state is never writable by a network daemon. Reject invalid readings and unauthorized adjustments, audit changes, and do not return a fictitious timestamp. RTC changes and time-service restart must not reset monotonic time.

## Staged time reference support

| Reference | Target behavior | Applicable product |
|---|---|---|
| Local oscillator / AON counter | Monotonic only; track rate provenance, suspend and drift | All |
| RTC | Read validity/loss-of-power, seed civil time, write only under policy, persist last trusted time where possible | Embedded to server |
| NTPv4 | Bounded client with multiple configured sources, sample filtering, offset/delay/dispersion, rejected stale/replayed or implausible samples | Gateway, mobile, desktop, server |
| NTS | Authenticated NTP client when TLS/crypto/trust provisioning exists, per RFC 8915; explicit bootstrap trust and certificate-time policy | Networked production systems |
| IEEE 1588 PTP | PHC discovery, hardware timestamping, cross-timestamp with local clock, domain/profile selection, offset/drift, servo and holdover | TSN, telecom, industrial |
| GNSS / PPS | Qualified receiver and edge capture, loss/spoof detection, uncertainty and source cross-checks | Industrial, RAN, timing appliances |
| Virtual time | Host/guest time correlations, pause/resume and migration, guest timer injection, authorization | Hypervisors |

Reference priority is product policy, not fixed by transport. Network delay/asymmetry, oscillator drift, suspend and timestamp uncertainty affect accuracy. NTP and PTP are not hard real-time task schedulers. Use monotonic time for retries, rate limiting and timeout calculations; distinguish UTC/leap policy, boot time and elapsed time. For realtime absolute waits define clock-step semantics separately (including cancellation when applicable); relative duration uses monotonic.

Quality transitions: UNSYNCED → LOCAL → qualified synchronized state, and HOLDOVER on lost reference (bounded by policy/uncertainty), then UNSYNCED/degraded when limits exceeded. Reacquisition and leap handling must not silently report precise time. The exact quality enum and ABI require separate review; do not reinterpret the existing enum.

## Qualification

Negative tests: malformed packet, lost/refused hardware, source switching, huge offset, replay, clock jump, stale references, NTS trust failure, PTP asymmetry, GNSS drop, power loss and wrap. Compare against an independent reference on real hardware; publish offset distribution, drift, uncertainty, holdover duration, last sample age and missed timestamp counts. Prove that monotonic deadlines, RT periods and CPU budgets remain unaffected by wall-clock adjustment. No advertised PTP precision without physical NIC and profile evidence.

References: [NTPv4 RFC 5905](https://www.rfc-editor.org/rfc/rfc5905), [NTS RFC 8915](https://www.rfc-editor.org/rfc/rfc8915), [Linux PTP clock model](https://docs.kernel.org/driver-api/ptp.html) (comparison, not an implementation dependency).
