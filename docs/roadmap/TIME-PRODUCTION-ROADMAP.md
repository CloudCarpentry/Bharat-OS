---
title: Bharat-OS Time and Timer Production Roadmap
status: Proposed
owner: Kernel and Services Working Groups
last_updated: 2026-12-31
tags:
  - roadmap
  - timers
  - real-time
  - networking
see_also:
  - CORE-KERNEL-ROADMAP.md
  - CORE-SERVICES-ROADMAP.md
  - ../architecture/kernel/timing/README.md
  - ../architecture/services/time-synchronization.md
---
# Time and timer production roadmap

Subdivide existing BH-KRN-007 (P0) rather than introduce a second timer subsystem. Time synchronization work packages are proposed, not assigned issues, and link to existing BH-NET-013 and BH-RAN-001. No maturity upgrade or fixed latency promise is implied.

![Timing capability tiers](../assets/architecture/timing/timing-capability-tiers.svg)

## Phase A — Evidence and correctness (can run in parallel)

| ID | Priority | Scope / ownership | Acceptance |
|---|---|---|---|
| BH-KRN-007A (built, QEMU only) | P0 | Kernel/HAL unit audit; frequency provenance, wrap, overflow, min/max, 500/1000 Hz conversions | Real conversion tests at multiple rates, rejection on unusable source, preserve public units |
| BH-KRN-007D | P0 | Benchmark agent only: extend existing RT and architecture benchmarks | Counter delta, read cost, 10/100/1000 µs and long waits, IRQ/dispatch separation, load/skew, raw data; explicit unsupported |
| BH-KRN-007E | P1 | Diagnostic service agent; real timer info/test providers via existing report | Capabilities, observed values, unavailable sentinel and negative authority tests; no fake zeros |
| BH-TIME-001A | P0 | Independent PTP driver truthfulness and service scaffold audit | Unsupported without backend; mock only under test; valid quality states and tests |

## Phase B — Common deadline engine (coordinate kernel owners)

| ID | Priority | Depends on | Scope / acceptance |
|---|---|---|---|
| BH-KRN-007B | P0 | 007A/D | Bounded per-core queue: insert/cancel/rearm/expiry/migration, overflow and capacity; qualified tick fallback, earliest deadline while idle/active. Built for sleeps and limited waits, QEMU only |
| BH-KRN-007C (built, QEMU only, without TSC-deadline) | P0 | 007A and agreed HAL semantics | Actual absolute comparator where supported: x86 feature detection, ARM absolute compare, RISC-V Sstc/SBI/local; mask, wake, failure and long-arm tests |
| BH-KRN-007F | P0 | 007B/C | Sleep, wait-set, IPC, futex timer, time-slice and budget release/exhaustion; same semantics across CPU migration, no early wake, deadline miss evidence. Built for budgets, periods, sleeps, futexes and wait sets, QEMU only. Messages and time slices still count ticks |
| BH-KRN-007G | P1 | 007F | Strict RT admission including IRQ and nonpreemptible cost; MIX isolation, priority inversion and contention, physical latency qualification |

Proposed order, from the measurements of [BH-RT-ADMISSION-001D](../reviews/BH-RT-ADMISSION-001D-interference-and-exact-time.md#the-steps): 007A, then 007C under the existing tick, then 007B, then 007F with budgets first.

Keep B/C/F coordinated in separate scoped PRs. Do not race a scheduler agent. A timing wheel is optional only after capacity/throughput measurements; small devices must not allocate unused timers. Require one-CPU and applicable SMP matrix, including failure cases; validate ARM32 and RV32 MPU/PMP and MMU-Lite; actual online CPUs in evidence.

![Local deadline mechanism](../assets/architecture/timing/per-core-deadline-engine.svg)

## Phase C — Time synchronization and industry integration (independent service path)

| ID | Priority | Dependencies / acceptance |
|---|---|---|
| BH-TIME-001B | P0 | RTC backend, validity and checked read/set; time-service lifecycle/clock mapping. No fake RTC and monotonic unaffected |
| BH-TIME-002A | P1 | UDP/network manager; bounded NTPv4 client, source quality, offset/drift, replay/stale and loss tests |
| BH-TIME-002B | P1 | 002A + TLS/security/trust provisioning; NTS authenticated client, invalid certificates/bootstrap policy tested |
| BH-TIME-003A | P1 | Host PTPv2 codec/estimator foundation and backend truthfulness; later real PHC/device/hardware integration remains separate | 100k malformed cases, 10k randomized samples, fixed-point arithmetic, ASan/UBSan, NTP regression, unsupported-hardware test, virtual-network evidence |
| BH-TIME-003B | P2 | PPS/GNSS capture and reference selection, spoof/loss handling and uncertainty |
| BH-TIME-004 | P1 | Realtime clock and personality conformance after reviewed contracts; time32/time64, clock IDs, getres, relative/absolute waits and clock step behavior |
| BH-TIME-005 | P2 | Reviewed fast read-only clock page (where supported), authorization/sequence and cross-core validation |
| BH-TIME-006 | P2 | Hypervisor/VM prerequisites; guest clock and injection, suspend/resume, migration, isolation and monotonicity |

![Time synchronization service](../assets/architecture/timing/time-synchronization-plane.svg)

NTP/RTC/PTP are optional providers for products that require them. NTS requires a real crypto/network stack and trust provisioning; no insecure downgrade disguised as authenticated. Scheduler never uses UTC/PTP time for local durations. Publish quality and uncertainty.

## Phase D — Qualification by product

| Product | Timing features to qualify | Example stimulus (not guaranteed) |
|---|---|---|
| Micro / BMS / sensors | Fixed storage, wake timer, watchdog, counter wrap | 1–100 ms, board-specific |
| ECU / PLC / drone | Absolute releases, IRQ/PWM capture, budget + fail-safe | 100 µs–10 ms by application |
| Industrial robotics | Independent RT/GP capacity, timestamp correlation | 10 µs–10 ms depending on loop; hardware fast path when needed |
| Desktop/mobile/TV | Timer coalescing, suspend clock, audio/frame latency | Frame/buffer deadlines |
| RAN / TSN / telecom | PHC/PTP profile, PPS, holdover, RT and IRQ isolation | Profile-specific reference accuracy and latency |
| Network / AI server | Timer scale, fair scheduling, DMA timestamp and throughput | Queue wait and network timeout workloads |
| Hypervisor | Virtual clocks/rate/counter trapping, guest deadline delivery | Pause, migration, wake and oversubscription |

Acceptance requires per-product timing budget, physical-board testing and documented evidence; no safety certification claimed. Report same-workload Native/Bharat-Linux/Linux or appropriate RTOS peers, with configuration and unsupported cases. See [OS comparison and measurement protocol](../architecture/kernel/timing/os-timer-comparison.md).

## Ownership and reporting

Kernel timing mechanisms, HAL architecture, service policy, device driver, benchmark and docs have separate ownership. Register implementation maturity only after source/build/execution evidence, then regenerate docs. For each PR record memory cost, operation latency distribution, wakeup/error, raw clock data, source provenance, CPU counts and relevant test outcomes. No new stable ABI, CMake flags or maturity status is introduced by this planning document.
