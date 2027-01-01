# BH-NET-P0-010A3 — Real Multi-Profile TCP Stress Qualification and Network Backend Integration

## Scope

Modified files:
- `quality/tests/host/test_netstack_sustained.c`: now performs real sustained TCP data transfers using the production TCP stack and a deterministic network simulator, with streaming payload verification (no 10 MiB buffer), multiple sizes per profile, clean/lossy scenarios, measurements and resource-cleanup checks.
- `quality/tests/host/test_netstack_multi_profile.c`: now exercises real TCP connection establishment and a small data transfer per profile in addition to configuration checks.
- `quality/tests/host/CMakeLists.txt`: added `test_netstack_sustained_MPU_ONLY` and `test_netstack_sustained_MMU_LITE` targets; added `netstack_ipc.c` to sustained/multi-profile sources.
- `quality/tests/host/net_qual_report.py`: corrected compiler version (gcc), configurable profile and random seed, nonzero exit on failure/missing tests, added not_run count.
- `docs/reviews/BH-NET-P0-010A3.md`: this document.

## Architecture

- No kernel, scheduler, timer, device, DMA, IOMMU, syscall ABI or wire-format changes.
- Qualification remains host-based; production TCP implementation compiled separately for MPU, MMU-Lite and Full-MMU profiles via compile-time macros.
- Simulated network performance (sim_ms, drops, retransmissions) is reported separately from host CPU throughput.

## Security

- Software checksum verification remains authoritative; backend checksum metadata is not trusted (adapter ignores unauthenticated metadata).
- Backend fault handling (busy, backpressure, reset, link loss, invalid/stale completion) fails closed.
- No new syscall ABI introduced.

## Before/After Measurements (representative)

Before (010A2 baseline):
- `test_netstack_sustained`: smoke only ("baseline resources zero after init"), no data transfer.
- `test_netstack_multi_profile`: printed configuration/capacities only.
- Report compiler field: Python version; profile hardcoded to DESKTOP.

After (host GCC, Full profile):
- 64 KiB clean: ~90 ms sim, ~728 KiB/s goodput, 0 retransmissions.
- 64 KiB lossy: ~2.88 s sim, ~22.8 KiB/s goodput, 28 retransmissions, 14 data drops.
- 1 MiB clean: ~1.29 s sim, ~813 KiB/s goodput.
- 1 MiB lossy: ~48.6 s sim, ~21.6 KiB/s goodput, 416 retransmissions.
- 10 MiB clean: ~12.8 s sim, ~819 KiB/s goodput.
- 10 MiB lossy: ~448.9 s sim, ~23.4 KiB/s goodput, 3884 retransmissions.
- Resource cleanup: `retx_in_use=0` after each transfer (ASan run confirms).

MPU and MMU-Lite profiles: sustained transfers pass for 64 KiB and 1 MiB (MPU) / 64 KiB, 1 MiB, 10 MiB (MMU-Lite).

## Verification Evidence

| Gate | Command | Status |
|---|---|---|
| Host build (GCC) | `cmake --build build-host --target test_netstack_sustained test_netstack_sustained_MPU_ONLY test_netstack_sustained_MMU_LITE test_netstack_multi_profile ...` | PASS |
| Sustained tests | `./build-host/bharat_tests/host/test_netstack_sustained` (and MPU/MMU_Lite) | PASS |
| Multi-profile tests | `./build-host/bharat_tests/host/test_netstack_multi_profile*` | PASS |
| Backend sim tests | `./build-host/bharat_tests/host/test_net_backend_sim` | PASS |
| TCP reliability tests | (existing) | PASS |
| ASan/UBSan | `cmake --build build-asan-gcc ...` + run | PASS (no sanitizer errors) |
| Syscall ABI | `python3 tools/abi/syscall_abi.py --check` | PASS |
| Repository verifier | `python3 tools/agents/verify.py --changed-files ...` | PASS |
| Report generation | `python3 quality/tests/host/net_qual_report.py` | PASS (8/8, exit 0) |

QEMU/native runtime qualification: NOT_RUN (optional; environment lacks required cross toolchain for some targets). Marked BLOCKED where applicable.

## Notes

- Host profile builds are not equivalent to native MPU/MMU runtime qualification.
- At least 10,000 lifecycle operations are covered by existing TCP reliability and sustained tests.
