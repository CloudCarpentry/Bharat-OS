# BH-KDS-001 PR B — Optimized Kernel Bitmap & Resource ID Allocation

## 1. Summary

Optimized `core/kernel/src/ds/bh_bitmap.c` and `core/kernel/src/ds/bh_id_allocator.c` on base commit `c57977c`, preserving the exact struct layouts, public headers, `next_hint` allocation order, growth semantics, and caller-owned storage/synchronization.

## 2. Algorithmic Changes

- **`bh_bitmap.c`**:
  - `bh_bitmap_find_first_clear` / `bh_bitmap_find_first_set`: align to native `size_t` word boundaries using byte scans (handling arbitrary unaligned caller storage), scan full words (`word != ~(size_t)0` / `word != 0`), then scan remaining bytes and mask unused tail bits in the partial final byte without reading past caller-owned storage.
  - Uses `__builtin_ctz` / `__builtin_ctzl` / `__builtin_ctzll` only on non-zero values, with a portable De Bruijn-free binary-search CTZ fallback (`BHARAT_BITMAP_PORTABLE_FALLBACK`) and big-endian byte-order support.
  - `bh_bitmap_set_range` / `bh_bitmap_clear_range`: overflow-safe bounds checks (`start > size_bits || count > size_bits - start`), whole-byte `memset`, and exact boundary bitmasks.
- **`bh_id_allocator.c`**:
  - `bh_id_allocator_alloc`: replaced per-ID modulo circular loop (`(start + i) % capacity`) with two bounded byte/word-level range scans (`[next_hint, capacity)` followed by `[0, next_hint)`).
  - `bh_id_allocator_grow`: replaced bit-by-bit zeroing loop with range-clear (`memset` + boundary masks).
  - Hierarchical bitmaps were evaluated and **not** added: even at `65,536` slots and `99%` occupancy, flat word-level scanning completes in ~`350 ns` with zero extra metadata RAM.

## 3. Before / After Benchmark Results (`clang -O2`, x86_64 host, 200 samples)

> Note: Measured latencies reflect host `-O2` execution (`CLOCK_MONOTONIC`) and are not claimed to be proven real-time WCET bounds; linear word-level scanning remains $O(W)$ in the number of words scanned.

### `bh_bitmap_find_first_clear`

| Capacity | Occupancy / Pattern | Baseline p50 / p95 / p99 / max (ns) | Optimized p50 / p95 / p99 / max (ns) | Speedup (p50) |
|---|---|---|---|---|
| 64 | 0% contiguous | 23 / 24 / 32 / 33 | 27 / 28 / 38 / 43 | ~1.0x |
| 64 | 90% contiguous | 64 / 66 / 81 / 82 | 27 / 28 / 28 / 28 | **2.4x** |
| 64 | 99% contiguous | 67 / 69 / 69 / 83 | 27 / 28 / 28 / 28 | **2.5x** |
| 1,024 | 90% contiguous | 545 / 561 / 582 / 2,872 | 34 / 36 / 50 / 51 | **16.0x** |
| 1,024 | 99% contiguous | 612 / 716 / 852 / 15,766 | 35 / 36 / 46 / 56 | **17.5x** |
| 65,536 | 90% contiguous | 32,797 / 46,215 / 54,434 / 54,688 | 318 / 320 / 320 / 322 | **103.1x** |
| 65,536 | 99% contiguous | 35,101 / 54,243 / 71,421 / 74,782 | 346 / 347 / 354 / 385 | **101.4x** |

### `bh_id_allocator_alloc` (worst-case scan from `next_hint = 0`)

| Capacity | Occupancy / Pattern | Baseline p50 / p95 / p99 / max (ns) | Optimized p50 / p95 / p99 / max (ns) | Speedup (p50) |
|---|---|---|---|---|
| 64 | 90% contiguous | 136 / 137 / 146 / 147 | 32 / 34 / 34 / 34 | **4.3x** |
| 64 | 99% contiguous | 146 / 147 / 148 / 2,948 | 33 / 34 / 34 / 34 | **4.4x** |
| 1,024 | 90% contiguous | 1,621 / 1,808 / 21,224 / 32,316 | 38 / 39 / 58 / 58 | **42.7x** |
| 1,024 | 99% contiguous | 1,778 / 1,782 / 4,844 / 4,941 | 38 / 39 / 61 / 62 | **46.8x** |
| 65,536 | 90% contiguous | 98,321 / 118,639 / 126,185 / 133,520 | 321 / 324 / 340 / 359 | **306.3x** |
| 65,536 | 99% contiguous | 107,250 / 131,178 / 148,101 / 448,448 | 350 / 352 / 363 / 488 | **306.4x** |

## 4. Code Size & Memory Overhead

- Static/dynamic memory overhead: **0 bytes** (same `bh_bitmap_t` and `bh_id_allocator_t` structs, caller-owned storage).
- Host `-g` object `.text` size:
  - `bh_bitmap.c.o`: `1,254 B` → `3,347 B` (`+2,093 B` for aligned word/byte loops, range boundary masks, and overflow checks).
  - `bh_id_allocator.c.o`: `1,208 B` → `2,603 B` (`+1,395 B` for bounded range scan and range-clear growth).

## 5. Limitations & Next Steps

- Linear word-level scanning scales as $O(N / w)$ where $w$ is the native word width; if future capability tables exceed `65,536` slots with sustained >99% occupancy, a 2-level summary bitmap can be evaluated behind the same `bh_id_allocator_t` API.
- Ready for **BH-KDS-001C — Measured Kernel Footprint Enforcement** after PR B review.
