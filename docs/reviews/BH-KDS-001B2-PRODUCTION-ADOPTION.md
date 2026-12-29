# BH-KDS-001B2 — Production Kernel Algorithm Adoption Report

## 1. Kernel Data Structure Inventory Audit

Audited all 12 canonical kernel DS primitives (machine-readable authority: `interface/contracts/kernel_ds_inventory.json`):
- **Production-qualified (`REAL`)**: `bh_id_allocator` (`cap_cspace.c`, `cap_remote.c`, `cap_revoke.c`, and now `dma_grant.c`), `bh_ring` (`bh_core_msgq.c`), `bh_handle_table` (`process_manager.c`, `vm_manager.c`, `accelmgr_broker.c`), `bh_range_tree` (`vm_region_index.c`), `bh_mpsc_queue` (`irq_deferred.c`), `bh_refcount` (`pmm/*`, `shared_pages.c`, `accel_mem.c`).
- **Compiled but test-only (`TEST_ONLY`)**: `bh_list`, `bh_registry`, `bh_cpumask`, `bh_seqlock` — none have production callers yet and are explicitly NOT classified as production-qualified.
- **`PARTIAL`**: `bh_bitmap` (`iova.c` since BH-DMA-002, but no driver creates an I/O address domain yet), `radix_tree.c` (used in `zswap.c`, relies on dynamic node allocation).

## 2. Actual Kernel Capability Benchmark (Pre vs Post PR #1276)

Verified `core/kernel/include/capability.h` limits: `BH_CAP_FIRST_SLOTS = 20`, `BH_CAP_BLOCK_SLOTS = 25`, `BH_CAP_MAX_BLOCKS = 40`, `BH_CAP_MAX_SLOTS = 1020`.
Measured via `quality/tests/host/bench_cap_id_ops.c` (`clang -O2`, 100 samples, `CLOCK_MONOTONIC`, host simulation — not hardware WCET):

| Kernel Operation (`BH_CAP_MAX_SLOTS = 1020`) | Pre-PR-1276 p50 / p95 / max (ns) | Post-PR-1276 p50 / p95 / max (ns) | Speedup (p50) |
|---|---|---|---|
| `cap_table_create` | 93 / 108 / 24,566 | 94 / 135 / 59,159 | ~1.0x |
| `cap_grant_occ_0%` | 46 / 48 / 157 | 49 / 70 / 424 | ~1.0x |
| `cap_grant_occ_50%` (worst-case `next_hint=0`) | 989 / 1,102 / 75,821 | **51 / 54 / 150** | **19.4x** |
| `cap_grant_occ_90%` (worst-case `next_hint=0`) | 1,726 / 1,728 / 1,755 | **54 / 59 / 118** | **32.0x** |
| `cap_grant_occ_99%` (worst-case `next_hint=0`) | 1,891 / 1,893 / 1,914 | **54 / 58 / 117** | **35.0x** |
| `cap_delegate_local` | 58 / 62 / 812 | 60 / 87 / 624 | ~1.0x |
| `cap_revoke_and_reuse` | 137 / 165 / 220 | 138 / 171 / 187 | ~1.0x |

## 3. Production Adoption: `core/kernel/src/mm/dma/dma_grant.c`

Evaluated `irq_vector.c` (needs contiguous aligned range search; 32 B bitmap), `mk_endpoint.c` (64 slots), and `dma_grant.c` (`MAX_DMA_GRANTS = 256` linear scan from slot 0).
Integrated `bh_id_allocator_t` into `dma_grant.c`:
- **Memory overhead**: 56 bytes static BSS (`32 B` bitmap + `24 B` `bh_id_allocator_t`).
- **Preserved invariants**: `g_dma_grants[slot].allocated`, `bh_dma_grant_state_t` lifecycle, IOMMU revocation fail-closed behavior, and double-destroy rejection.
- **Tests**: Added exhaustion (`256` slots -> `K_ERR_NO_MEMORY`), middle-slot reuse, and double-destroy tests in `quality/tests/host/test_dma_grant.c` (`host_test_dma_grant`).
