# BH-NET-P0-013A Firewall Performance

Host: Linux x86_64, GCC 13.3.0, single thread, `-O2`.
Benchmark: `quality/tests/host/firewall/bench_firewall.c`.
Measurement: 200,000 `bh_firewall_evaluate()` calls per rule count after 1,000
warmup calls. The packet matches no rule, so every call scans the full rule
table and takes the default policy (worst-case software lookup). Latency is
measured per call with `clock_gettime(CLOCK_MONOTONIC)`.

Memory sizes reported by `bh_firewall_memory_per_rule()` and
`bh_firewall_memory_per_flow()`:

- Memory per rule: 112 bytes (rule descriptor + per-rule counters).
- Memory per flow: 112 bytes (tuple, state, generation, lifetime, counters).

| Rules | Throughput | p50 | p95 | p99 |
|---|---|---|---|---|
| 16 | 13.303 Mpps | 40 ns | 60 ns | 60 ns |
| 64 | 8.365 Mpps | 80 ns | 120 ns | 150 ns |
| 256 | 3.240 Mpps | 220 ns | 390 ns | 440 ns |
| 1024 | 0.924 Mpps | 900 ns | 1370 ns | 1560 ns |

Notes:

- Lookup is a deterministic ordered scan: throughput scales approximately as
  1/rule count, consistent with O(n) first-match evaluation.
- Classification, rule matching and flow lookup inspect the frame/metadata in
  place; there is no per-packet allocation or logging.
- Rule-table replacement builds and sorts a bounded copy off-line and swaps it
  atomically; replacement cost is not on the packet path.
