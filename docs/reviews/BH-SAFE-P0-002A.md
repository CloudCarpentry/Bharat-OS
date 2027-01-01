# BH-SAFE-P0-002A — Deterministic Watchdog, Heartbeat and Service Restart Hardening

## Status

Host-side implementation and verification are complete. Cross-build verification is
**BLOCKED** because no ARM32 or RISC-V 32 cross compiler is installed in this
environment. QEMU was not used and is not a dependency for this task.

This work does not claim physical safety certification or native hardware watchdog
qualification. All timing measurements below are host x86_64 measurements, not RTOS
or hardware worst-case execution time (WCET).

## Scope

Modified files:

- `core/lib/supervision/heartbeat.c`
- `core/lib/supervision/service_supervision.c`
- `core/lib/include/heartbeat.h`
- `core/lib/include/service_supervision.h`
- `quality/tests/host/test_service_supervision.c`
- `docs/architecture/kernel/watchdog-and-supervision.md`
- `docs/reviews/BH-SAFE-P0-002A.md`

Not modified: kernel scheduler, CPU placement/threading, ADR-062 IPC priority
propagation, kernel timer infrastructure, HMEM/DMA/IOMMU, filesystem, TCP/IP, Android
Binder, desktop GUI, hardware watchdog drivers, or the pending authenticated native
service lifecycle integration under ADR-056.

## WP1 — Deterministic heartbeat computation

### Defect in the previous implementation

`bh_heartbeat_check()` subtracted `period_ns` from the elapsed time in a loop that
ran once per missed heartbeat period, capped by `allowed_misses`. With
`allowed_misses = UINT32_MAX` and `period_ns = 1`, a single check could perform up
to 4,294,967,295 loop iterations. The loop also stopped counting at
`UINT32_MAX`, so a true miss count above `UINT32_MAX` returned `MISSED` instead of
`EXPIRED` when `allowed_misses == UINT32_MAX`.

### Correction

- `elapsed <= period_ns` returns `OK` immediately.
- The expiration threshold `(allowed_misses + 1) * period_ns` is computed with a
  saturating shift-add multiply (at most 33 iterations because
  `allowed_misses + 1 <= 2^32`).
- Expiry is decided by comparing the true elapsed time against that threshold
  **before** any diagnostic count saturation.
- For a non-expired late heartbeat, `(elapsed - 1) / period_ns` is computed with an
  exact 64-bit binary long division loop that uses a carry bit. It runs exactly 64
  iterations and avoids the C `/` and `%` operators, so no libgcc 64-bit division
  helper is pulled in on 32-bit freestanding targets.
- `missed_count` saturates at `UINT32_MAX` when `allowed_misses + 1` cannot be
  represented.
- No heap allocation. No change to the deadline boundary semantics:
  `elapsed <= period` is OK, up to `(allowed_misses + 1) * period` is LATE/MISSED,
  and anything larger is EXPIRED.

### Bounded execution analysis

| Path | Maximum loop iterations |
|---|---|
| `now_ns <= last_seen_ns` or `elapsed <= period_ns` | 0 |
| Saturating multiply | at most 33 |
| 64-bit quotient | exactly 64 |
| **Worst case** | **at most 97** |

The work is constant with respect to elapsed time, period length and
`allowed_misses`.

## WP2 — Heartbeat timestamp integrity

`bh_heartbeat_seen()` previously updated `missed_count = 0` even when the report
timestamp was duplicate or older than `last_seen_ns`. It could therefore clear
health diagnostics without extending the deadline.

The function now accepts a report only when `now_ns > last_seen_ns`. A duplicate or
regressing report changes neither `last_seen_ns` nor `missed_count`. A newer report
after expiration is accepted and clears the count normally. Reports received by a
supervised service that is no longer `RUNNING` are ignored by the existing state
machine.

Covered cases in tests: duplicate timestamps, regressing timestamps, long gaps,
zero period, maximum timestamps, counter saturation, expired heartbeat followed by
a valid heartbeat, stale reports after failure, and deadline saturation near
`UINT64_MAX`. Only the existing monotonic watcher time is used; no wall-clock or
kernel timer dependency is added. This is timestamp validation, not authenticated
process-incarnation tracking, and the documentation says so.

## WP3 — Supervisor policy validation

`bh_supervision_init()` now rejects NULL `service` or `policy` before dereferencing
them. All public supervision helpers and heartbeat helpers ignore NULL or fail
closed. Existing policy checks are preserved: valid service class, class-compatible
escalation, non-zero `start_ns` and `heartbeat_ns`, `max_restarts <= 8`, non-zero
`window_ns` when `max_restarts != 0`, and `first_backoff_ns <= max_backoff_ns`.

Compatibility decisions (no owner approval needed because no new mandatory policy
restriction was introduced):

- A zero `window_ns` remains valid only when `max_restarts == 0`.
- A zero backoff remains valid when the policy is otherwise valid.
- Existing approved escalation policies are unchanged.
- Existing saturation rules keep extreme numeric values deterministic.

## WP4 — Service lifecycle correctness

The existing `WAITING -> STARTING -> RUNNING -> FAILURE -> RESTART or GIVEN_UP`
state machine and synchronous action/acknowledgement contract are preserved. The
lifecycle was audited and regression-tested for failed startup, missing first
heartbeat, service silence, duplicate termination events, late heartbeats after
failure, restart backoff boundaries, restart-window expiry, exhausted restart
budget, critical safe-state ordering (`SAFE_STATE`, `END`, then `GIVE_UP` or
`RESTART_MACHINE`), machine-restart escalation, saturating failure counters, and
saturated `since_ns` near `UINT64_MAX`.

The focused correction was the WP2 stale/duplicate report rule, which also protects
the service health diagnostics and silence deadline in `RUNNING`.

## WP5 — Deterministic fault-injection tests

Added to `quality/tests/host/test_service_supervision.c`:

1. Extremely large elapsed heartbeat durations.
2. `UINT32_MAX` allowed missed-heartbeat count, including expiry past
   representability.
3. Deadline arithmetic at and below `UINT64_MAX`.
4. Duplicate and regressing heartbeat reports.
5. Failed service startup and missing first heartbeat.
6. Repeated service crash events and duplicate termination.
7. Critical-service safe-state ordering and machine-restart escalation.
8. Non-critical restart exhaustion.
9. Maximum restart-window occupancy (8 records) and exact window expiry.
10. Multiple independent supervised services.
11. Invalid and extreme policy configuration plus NULL arguments.
12. Long-running restart/backoff cycles.

Seeded deterministic operations: 100,000 heartbeat checks plus 60,000 supervision
failure/restart/backoff events (160,000 total) using a fixed xorshift64 seed. Both
heartbeat expiration and restart policy (window pruning, clamped exponential
backoff, saturating next-start time) are verified against an independent
`unsigned __int128` reference calculation.

Before-and-after demonstration: the new test binary built against the original
`HEAD` sources aborts at line 247:

```
Assertion `bh_heartbeat_check(&beat, UINT32_MAX, (uint64_t)UINT32_MAX + 2U) == BH_WATCHDOG_EXPIRED' failed.
```

The original implementation returned `MISSED` after about 3.2–3.4 seconds; the new
implementation returns `EXPIRED` in under 1 microsecond. All tests pass with the
corrected implementation.

## WP6 — Resource and performance evidence

Host: x86_64, GCC 13.3.0, `-O2`, single run measurements repeated twice. Host
measurements only; no RTOS or hardware WCET claim is made.

| Measurement | Before | After |
|---|---|---|
| Normal check, 10,000,000 iterations, period 1 ms, elapsed 0.5 ms | 3.03–4.10 ns/op | 2.81–3.52 ns/op |
| Extreme: `allowed_misses = UINT32_MAX`, period 1, elapsed `UINT64_MAX` | 3.24–3.40 s, status `MISSED` (defect) | < 1 µs, status `EXPIRED`, count saturated |
| Extreme elapsed, `allowed_misses = 2`, period 1000, now `UINT64_MAX` | ~60–80 ns | ~70 ns |
| Maximum heartbeat loop iterations | 4,294,967,295 | 97 |
| `sizeof(bh_supervised_service_t)` | 192 bytes | 192 bytes |
| `sizeof(bh_watchdog_heartbeat_t)` | 32 bytes | 32 bytes |
| `heartbeat.o` `.text` (-O2) | 280 bytes | 409 bytes (+129) |
| `service_supervision.o` `.text` (-O2) | 1,228 bytes | 1,332 bytes (+104) |
| Heap allocation | none | none |
| Undefined external helpers in the two objects | none | none |

Normal-path timing is in the same few-nanosecond range within run-to-run noise.
The extreme case changes from seconds to bounded constant work. Code size grows by
233 bytes of `.text` on this host compiler. No dynamic memory is used. Backoff and
restart behavior is deterministic and saturating as tested.

## Verification evidence

| Gate | Command | Status |
|---|---|---|
| GCC host test | `gcc -O2 -Wall -Wextra -Werror <includes> test_service_supervision.c heartbeat.c service_supervision.c auto_watchdog.c` then run | PASS |
| ASan + UBSan | same test with `-O1 -g -fsanitize=address,undefined` | PASS |
| Existing automotive watchdog tests | `test_automotive_tasks` inside `host_test_service_supervision` | PASS |
| Kernel watchdog host test | `quality/tests/host/test_watchdog.c` built with GCC and minimal temporary `bharat_config.h` (CMake not installed) | PASS |
| Original-implementation failure demo | new tests linked against `HEAD` supervision sources | Expected failure reproduced at line 247 |
| Repository verifier | `python3 tools/agents/verify.py --changed-files <files>` | PASS (Agent Config, Layer References, Display Tiers, UI Assets, Scheduler Ownership) |
| Syscall ABI checker | `python3 tools/abi/syscall_abi.py --check` | PASS |
| Diff hygiene | `git diff --check` | PASS |
| Cross compilation (ARM32/RISC-V 32) | no cross compilers installed; static inspection found no `/`, `%`, heap use or 64-bit division helper in the bounded heartbeat path | BLOCKED |
| Five-target QEMU matrix | not run; host-side task, QEMU not a dependency | NOT RUN |

## Remaining limits

- Host tests do not prove hardware watchdog behavior or physical safety.
- Timestamp validation does not authenticate process incarnation.
- Cross-build and target WCET remain unverified in this environment.
