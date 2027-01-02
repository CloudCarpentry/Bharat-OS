# BH-TIME-003A PTP Host Evidence

Status: host-verified protocol and estimator foundation; not physical PTP
qualification.

## Scope

The implementation adds:

- bounded PTPv2 parsing/building for Sync, Follow_Up, Delay_Req, Delay_Resp
  and Announce in a single configured domain
- checked PTP timestamp and 48.16 correction-field arithmetic
- two-step sync/follow-up and delay-request/response correlation
- bounded pending packets and sample history
- stale reference, holdover, reference-loss and candidate quality reporting
- explicit PTP clock backend discovery/acquisition/correlation contract
- deterministic host simulation with drift, asymmetric delays, loss,
  duplication, reference failure, clock jumps and Follow_Up-before-Sync
- no kernel, scheduler, realtime adjustment or NIC driver implementation

Pdelay, BMCA, transparent clocks and specialized telecom profiles are rejected
or intentionally omitted.

## Verification commands

```sh
gcc -std=c11 -UNDEBUG -Wall -Wextra -Werror -pedantic \
  -fsanitize=address,undefined -fno-omit-frame-pointer \
  -Icore/services/include -Icore/drivers/include \
  quality/tests/host/services/test_ptp_003a.c \
  core/services/time_sync/ptp_packet.c \
  core/services/time_sync/ptp_timestamp.c \
  core/services/time_sync/ptp_engine.c \
  core/services/time_sync/ptp_sim.c \
  core/drivers/devices/ptp_clock/ptp_clock.c \
  -o build-ptp/test_ptp_003a
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 \
  build-ptp/test_ptp_003a

gcc -std=c11 -UNDEBUG -Wall -Wextra -Werror -pedantic \
  -fsanitize=address,undefined -fno-omit-frame-pointer \
  -Icore/services/include \
  quality/tests/host/services/test_ntp_client.c \
  core/services/time_sync/ntp_packet.c \
  core/services/time_sync/ntp_timestamp.c \
  core/services/time_sync/ntp_client.c \
  core/services/time_sync/ntp_sim.c \
  -o build-ptp/test_ntp_client
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 \
  build-ptp/test_ntp_client
```

The PTP test includes 100,000 deterministic malformed/random packet cases,
10,000 randomized synchronization samples, independent fixed-point arithmetic
checks, unsupported-hardware checks and virtual-network scenarios.

The focused test reports PTP engine/sample/pending/simulation structure sizes
and the measured maximum randomized synthetic offset error at host exit.
These are host memory measurements, not hardware precision.
