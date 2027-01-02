---
title: BH-TIME-002A NTPv4 Client Foundation Evidence
status: Host-verified foundation
owner: Services Working Group
last_updated: 2027-01-02
tags:
  - review
  - time
  - ntp
see_also:
  - ../architecture/services/time-synchronization.md
  - ../adr/ADR-061-time-synchronization-policy.md
---

# BH-TIME-002A: NTPv4 client foundation evidence

This change adds isolated protocol and estimation code under
`core/services/time_sync/`. It does not add clock-control authority, change
the kernel monotonic clock, alter scheduler deadlines or CPU budgets, modify
timer mechanisms, or introduce a new UAPI or permanent quality enum. ADR-061
remains proposed.

All measurements below are from host simulation on GCC 13.3.0 (Ubuntu 24.04,
x86_64, `-O2`). They are synthetic protocol, arithmetic and virtual-network
results. They are **not** real network accuracy, real oscillator accuracy or
production synchronized clock evidence. Live external NTP connectivity,
QEMU and cross-compilers were not used.

## Implemented subset

- RFC 5905 client request construction and bounded response parsing.
- Rejection of packets shorter than 48 bytes, longer than 48 bytes
  (extension/authentication formats are unsupported), wrong version or mode,
  LI=3 unsynchronized, invalid strata, negative root delay, out-of-range poll
  or precision, and inconsistent or zero timestamps.
- Supported Kiss-o'-Death codes `RATE`, `DENY` and `RSTR`; unknown KoD codes
  are rejected.
- Checked 64-bit NTP timestamp differences, fixed-point root delay/dispersion,
  precision conversion, offset and delay calculation, and era 0/era 1
  conversion around 2036. Era resolution requires an explicit reference time
  and bounded error; no date is inferred from an ambiguous timestamp.
- Bounded client state machine with injected monotonic time: initialization,
  poll scheduling, request generation, response ownership matching, retry,
  timeout, exponential retry backoff, KoD handling, failed-source isolation
  and cooldown.
- Up to `BH_NTP_MAX_SOURCES` (8) configured sources with per-source sample
  history (`BH_NTP_SAMPLE_HISTORY`, 8 samples), minimum-delay sample filtering,
  outlier/clock-step rejection, source freshness, preference selection,
  reference switching, source disagreement reporting and insufficient-evidence
  states.
- Reported states: `UNSYNCED`, `LOCAL`, `ACCEPTED`, `HOLDOVER`, `DEGRADED`,
  `EXPIRED`. The existing `TIME_QUALITY_*` values are only mapped for output;
  the existing enum is unchanged.
- Holdover model: `u(t) = u0 + D*t + A*t^2` where `t` is elapsed seconds since
  the last accepted sample, `D` is `holdover_drift_ppb`, and `A` is
  `holdover_aging_ppb_per_s` (ppb per second, numerically ns per second
  squared). Saturation is applied, and holdover ends at `max_holdover_ns` or
  `max_uncertainty_ns`, whichever comes first.
- Deterministic virtual NTP server and network with normal replies, packet
  loss, duplication, reordering/variable latency, asymmetric delay, server
  clock steps, oscillator drift, unavailability and rate limiting.
- NTP packets are reported as `unauthenticated = true`; this module does not
  claim cryptographic trust. NTS, TLS trust policy and unrestricted wall-clock
  modification are out of scope.

## Direct GCC test commands

Strict warning build and test:

```bash
gcc -std=c11 -Wall -Wextra -Werror -pedantic -O2 -Icore/services/include \
  core/services/time_sync/ntp_packet.c \
  core/services/time_sync/ntp_timestamp.c \
  core/services/time_sync/ntp_client.c \
  core/services/time_sync/ntp_sim.c \
  quality/tests/host/services/test_ntp_client.c \
  -o /tmp/test_ntp_client && /tmp/test_ntp_client
```

ASan and UBSan:

```bash
gcc -std=c11 -Wall -Wextra -Werror -pedantic -O1 -g \
  -fsanitize=address,undefined -fno-omit-frame-pointer \
  -Icore/services/include \
  core/services/time_sync/ntp_packet.c \
  core/services/time_sync/ntp_timestamp.c \
  core/services/time_sync/ntp_client.c \
  core/services/time_sync/ntp_sim.c \
  quality/tests/host/services/test_ntp_client.c \
  -o /tmp/test_ntp_client_asan && /tmp/test_ntp_client_asan
```

Module size:

```bash
gcc -std=c11 -O2 -Icore/services/include -c core/services/time_sync/ntp_packet.c -o /tmp/ntp_packet.o
gcc -std=c11 -O2 -Icore/services/include -c core/services/time_sync/ntp_timestamp.c -o /tmp/ntp_timestamp.o
gcc -std=c11 -O2 -Icore/services/include -c core/services/time_sync/ntp_client.c -o /tmp/ntp_client.o
gcc -std=c11 -O2 -Icore/services/include -c core/services/time_sync/ntp_sim.c -o /tmp/ntp_sim.o
size /tmp/ntp_packet.o /tmp/ntp_timestamp.o /tmp/ntp_client.o /tmp/ntp_sim.o
```

## Observed results

| Check | Result |
|---|---|
| Strict warning compile (`-std=c11 -Wall -Wextra -Werror -pedantic -O2`) | PASS |
| Host test `test_ntp_client` | PASS |
| ASan + UBSan host test | PASS |
| 100,000 deterministic malformed-packet iterations | PASS, all rejected |
| 10,000 randomized timestamp/offset/delay samples | PASS, within 3 ns rounding tolerance |
| Extended drift + loss + duplicate scenario (1200 s simulated) | PASS, 73 accepts, max synthetic offset error 4,961,357 ns |
| Connectivity loss -> holdover -> expired -> reacquisition | PASS |
| Injected monotonic clock and existing deadline untouched | PASS |

### Performance and memory (`-O2`, host x86_64)

| Metric | Observed |
|---|---|
| Valid response parse throughput | about 12–14 ns/parse |
| Offset/delay arithmetic cost | about 8 ns/sample |
| Malformed reject iteration | about 9–14 ns/iteration |
| `sizeof(bh_ntp_client_t)` | 5,040 bytes |
| `sizeof(bh_ntp_source_t)` | 576 bytes |
| Sample history per source (8 samples) | 384 bytes |
| Maximum history for 8 sources | 3,072 bytes |
| `sizeof(bh_ntp_simnet_t)` (test network) | 9,904 bytes |
| Object text size: packet codec | 821 bytes |
| Object text size: timestamp arithmetic | 2,115 bytes |
| Object text size: client engine | 6,567 bytes |
| Object text size: virtual network (test only) | 3,531 bytes |

The client uses fixed-size storage only; no dynamic allocation is performed.
The simulated server/network is for deterministic host testing and is not part
of a native network integration.

## Limitations

- Host simulation only. No QEMU, cross-compiler, native network runtime,
  physical NIC, PTP hardware or RTC was used.
- No NTS authentication, TLS policy, cryptographic source trust or wall-clock
  writeback was implemented.
- No full NTPv4 stateful daemon feature set (for example control protocol,
  broadcast/multicast modes or leap-second policy distribution) was
  implemented.
- CMake was not available in this environment; the host test and service
  CMake entries were added, but CMake configuration was not run.
