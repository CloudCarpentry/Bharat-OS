---
title: "BH-STORAGE-P0-002A: Block Cache Lifetime, Dirty Writeback and Flush Integrity"
status: Implemented
owner: Storage Working Group
last_updated: "2026-12-31"
tags:
  - review
  - storage
  - cache
  - integrity
see_also:
  - ../architecture/storage/file-system-detailed-design.md
  - ../architecture/storage/adaptive-io-fabric.md
---

# BH-STORAGE-P0-002A engineering review

Parent issue: #1327. Do not close the parent issue with this change.

## Scope

Changed files:

- `core/stacks/include/bharat/stacks/storage/cache/cache.h`: cache-block
  ownership contract, diagnostics snapshot and dirty-mark API.
- `core/stacks/storage/cache/cache.c`: fail-closed cache entry lifecycle,
  validated read-fill, dirty writeback and flush handling, pin and reference
  validation, safe reinitialization and policy/budget handling.
- `core/stacks/storage/block/block.c`: reject invalid legacy buffers, reject
  short read/write completions, and reject zero-block-size geometry in
  `block_get_info`. These changes strengthen the existing synchronous
  `block_queue_request` contract used by the cache. No request opcode, status,
  wire structure or block lifecycle semantics changed.
- `quality/tests/test_storage_cache.c`: new cache integrity host test suite.
- `quality/tests/host/test_storage_power_loss.c`: extended the existing
  volatile-disk/durable-image power-loss fixture with a cache writeback/flush
  failure case.
- `quality/tests/host/CMakeLists.txt`: register the cache tests and link the
  cache/profile sources into the power-loss test.
- `docs/architecture/storage/file-system-detailed-design.md`: update the cache
  implementation map.

No filesystem format, Linux file syscall, native filesystem service authority,
HMEM, DMA architecture, scheduler or kernel code was changed.

## Defects found and reproduced

The previous `cache.c` implementation had these defects:

1. `cache_get_block()` marked a fresh entry `CACHE_BLOCK_VALID` with
   `buffer == NULL`, so unpopulated memory was reported as valid cached data.
2. Dirty eviction called `block_queue_request()` and ignored its result, then
   overwrote the victim metadata and buffer pointer. A failed writeback lost
   the dirty block.
3. `cache_sync()` cleared `CACHE_BLOCK_DIRTY` immediately after calling the
   write wrapper, before checking completion or durable flush success. A failed
   write or flush permanently lost dirty state.
4. `cache_put_block()` returned success for a duplicate unpin when
   `pin_count == 0`; pin overflow silently saturated at 255 and still returned
   success.
5. `cache_init_with_profile()` discarded active and dirty entries without
   checking them, and forced a minimum of 32 entries even for a small budget.
6. There was no device/LBA validation, no per-device isolation check, no
   diagnostics, and no cache-owned buffer lifecycle.

Reproduced on the old cache object with a minimal block-request stub that
returns failure:

```text
old get=0 flags=0x1 valid=1 buffer_is_null=1
old sync_with_failed_write=-1 dirty_after=0 (after attaching a buffer)
old put1=0 put2_duplicate=0
```

This shows the unpopulated valid entry, dirty state cleared after a failed
sync, and duplicate unpin accepted. The new tests pass against the corrected
implementation. The exact behavior checks are listed below.

## Implementation

### Entry and buffer ownership

- `cache_block_t` remains the public metadata view. The cache keeps an internal
  `owned_buffer` pointer plus the device logical block size for every entry.
- Metadata is allocated for the configured budget at
  `cache_init_with_profile()` time using the existing hosted/freestanding
  allocator boundary (`malloc`/`free` on hosted tests, existing `kmalloc`/`kfree`
  on freestanding builds). Block buffers are allocated lazily when a block is
  read-filled and freed on eviction, reinitialization or deinitialization.
- A new entry is marked `CACHE_BLOCK_VALID` only after a successful driver read
  completion and only when its buffer is non-NULL. Failed reads leave no cache
  entry, no dirty state and no valid buffer.
- `cache_deinit()` frees clean, unpinned cache storage and refuses active or
  dirty entries.
- Reinitialization refuses to discard entries that are pinned, dirty or both.
  Clean unpinned cached data is discarded only when a new cache allocation
  succeeds, so a failed reinitialization preserves the old cache.

### Writeback and flush state

The cache now separates three states:

1. **Write acceptance**: `block_queue_request()` must accept the write and
   return a completion; submit failure is a writeback error.
2. **Write completion**: completion status and transferred block count must be
   successful (`block_queue_request` now rejects short read/write completions);
   only then is the entry marked write-completed.
3. **Durable flush completion**: only a successful flush completion clears
   `CACHE_BLOCK_DIRTY` for entries whose write completed in that sync. If the
   flush fails, dirty state is preserved even for writes that completed.

`cache_sync(device_id)`:

- writes only dirty entries for the selected device;
- keeps dirty state on write submission/completion failure;
- flushes the selected device;
- preserves dirty state for all entries on flush failure;
- on successful flush clears dirty only for entries whose write completed;
- returns an error if any write or the flush failed.

Dirty eviction performs the same write-completion plus flush sequence before
reusing the slot. If either fails, the victim stays in the cache with its dirty
flag and data, and the allocation tries another unpinned victim. If every
candidate is pinned or cannot be written back, `cache_get_block()` fails
closed and does not overwrite any entry.

### Policies, bounds and diagnostics

- `cache_block_budget` is honored down to the requested small budget (zero uses
  the default of 32) and clamped only at the existing maximum of 4096 entries.
- `STORAGE_CACHE_WRITETHROUGH` performs writeback plus flush when marking dirty
  or unpinning a dirty entry. Failure preserves dirty state and the pin.
- `STORAGE_CACHE_WRITEBACK` and `STORAGE_CACHE_NUMA_WRITEBACK` keep dirty entries
  until explicit sync, eviction or reinitialization rules require writeback.
- Every get/put verifies device registration, non-zero block size, block-size
  bound (up to 4096 bytes), and `lba < total_blocks`.
- Pin count is bounded by `CACHE_PIN_MAX` (255). Saturation returns an error
  instead of silently saturating.
- `cache_get_stats()` exposes hits, misses, current/current-cumulative dirty
  counts, writeback attempts/completions/errors, flush attempts/completions/
  errors, eviction/dirty-eviction/failure counts, read errors, pin saturation,
  duplicate unpins and invalid references.

## Static and dynamic memory

Measured with `gcc -O2 -c` on the cache object:

| Object | text (bytes) | data (bytes) | bss (bytes) | total (bytes) |
|---|---:|---:|---:|---:|
| Before (`HEAD` cache.c) | 1,283 | 4 | 163,872 | 165,159 |
| After (new cache.c) | 4,101 | 4 | 160 | 4,265 |

- Static BSS falls from 163,872 bytes to 160 bytes because the fixed
  `g_cache[4096]` array is removed.
- Runtime metadata is `capacity * sizeof(cache_entry_t)` (48 bytes per entry in
  the 64-bit host build), allocated only for the selected profile budget. For
  example, a 32-entry RT budget uses 1,536 bytes of metadata, not 160 KiB.
- Block buffers are `logical_block_size` bytes per populated entry, allocated
  only when a block is cached and freed on eviction/reinit/deinit. Embedded and
  RT budgets therefore avoid paying for unused maximum-capacity buffers.

## Failure-path evidence

All tests are in `quality/tests/test_storage_cache.c` unless noted. Plain GCC
and ASan/UBSan builds both pass.

| Scenario | Evidence / expected behavior |
|---|---|
| Failed dirty writeback (submit and completion) | `cache_sync` returns error; `writeback_errors` increases; `writebacks == 0`; entry stays `DIRTY`; durable image unchanged; clearing the fault and syncing recovers. |
| Failed dirty eviction (write and flush failure) | A miss with a dirty victim fails; both dirty victims remain readable with data; `eviction_failures` increments; after fault clear the new block can be cached and all dirty data reaches durable storage. |
| Failed flush (submit and completion) | Writes complete (`writebacks` increases) but `flush_errors` increments, `flush_completions == 0`, both entries remain `DIRTY`, and durable storage keeps old data; a later successful sync clears dirty and persists data. |
| Successful write and flush recovery | Sync clears dirty only after successful flush; durable image contains updated data. |
| All entries pinned | Miss fails with `eviction_failures`; no entry is overwritten; after unpin, a subsequent miss evicts a clean entry. |
| Pin overflow and duplicate unpin | 254 extra pins reach `CACHE_PIN_MAX`; next pin fails with `pin_saturations == 1`; 255 unpins succeed; next unpin fails with `duplicate_unpins == 1`. |
| Invalid block or buffer | Out-of-range LBA, unknown device, null output, fake block reference and failed read all fail; failed read leaves zero cache entries; null dirty buffer fails sync and preserves dirty. |
| Multiple storage devices | Two devices with the same LBA keep independent dirty entries; syncing device 0 does not flush device 1; each device persists its own data. |
| Cache capacity exhaustion | Budget 2 creates two entries and clean eviction serves the third; `evictions` increments; capacity stays bounded. |
| Reinitialization with dirty/active entries | Reinit returns error and preserves capacity/dirty data; active pinned entry also blocks reinit; after sync and unpin, reinit succeeds with the new budget. |
| Write-through policy | `cache_mark_dirty` and dirty unpin write and flush immediately; failed flush keeps dirty and pin set; retry succeeds. |
| Simulated power loss between write and flush | Custom driver and existing `test_storage_power_loss.c` `sim_pl_dev_t` fixture: write updates volatile disk, flush failure leaves durable image old, entries stay dirty; volatile disk loss restores old image; retry sync succeeds and updates durable image. |

## Verification commands and results

Environment: Ubuntu Linux, GCC 13.3.0, CMake/Ninja, Python 3.12. No QEMU or
Clang installed; host tests were built with the repository GCC host toolchain
and an explicit ASan/UBSan build.

| Gate | Command | Status |
|---|---|---|
| Storage host tests (GCC) | `cmake -S . -B build/host-test-gcc -G Ninja -DCMAKE_TOOLCHAIN_FILE=delivery/cmake/toolchains/host-linux-gcc.cmake -DBHARAT_BUILD_HOST_TESTS=ON -DCMAKE_BUILD_TYPE=Debug -DBHARAT_DEVICE_PROFILE=DESKTOP -DBHARAT_PERSONALITY_PROFILE=LINUX && cmake --build build/host-test-gcc --target test_storage_cache test_storage_power_loss test_storage_lifecycle test_storage_integrity_e5s1 && ctest --test-dir build/host-test-gcc -R 'host_test_storage_(cache|power_loss|lifecycle|integrity_e5s1)' --output-on-failure` | PASS (4/4) |
| Storage host tests (ASan/UBSan) | Configure `build/host-test-gcc-asan` with `-DCMAKE_C_FLAGS="-fsanitize=address,undefined -g -fno-omit-frame-pointer" -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=address,undefined"`, build the same targets, run same CTest regex | PASS (4/4) |
| Existing storage fabric (ASan/UBSan) | `gcc -std=c11 -UNDEBUG -Wall -Wextra -g -fsanitize=address,undefined -fno-omit-frame-pointer -Icore/stacks/include -Icore/drivers/include -Iinterface/include -Iinterface/uapi -Icore/lib/include -Icore/kernel/include -Ibuild/host-test-gcc/generated/include quality/tests/test_storage_fabric.c core/stacks/storage/block/block.c core/stacks/storage/persistent/health.c core/drivers/block/memblk/memblk.c core/drivers/block/virtio_blk/virtio_blk.c core/drivers/block/virtio_blk/virtio_blk_queue.c -o /tmp/test_storage_fabric_asan && ASAN_OPTIONS=detect_leaks=1 /tmp/test_storage_fabric_asan` | PASS |
| Storage profile test | `gcc -std=c11 -UNDEBUG -Wall -Wextra -Icore/stacks/include -Iinterface/include -Iinterface/uapi -Icore/lib/include quality/tests/test_storage_profile.c core/stacks/storage/profile.c -o /tmp/test_storage_profile && /tmp/test_storage_profile` | PASS |
| Existing storage integrity (ASan/UBSan) | CMake ASan target `test_storage_integrity_e5s1` CTest | PASS |
| Filesystem service and virtio-blk host tests | Normal and ASan targets `test_filesystem_service`, `test_virtio_blk` CTest | PASS (2/2 each) |
| Existing storage lifecycle (ASan/UBSan) | CMake ASan target `test_storage_lifecycle` CTest | PASS |
| Existing power-loss test with cache case (ASan/UBSan) | CMake ASan target `test_storage_power_loss` CTest | PASS |
| Syscall ABI | `python3 tools/abi/syscall_abi.py --check` | PASS |
| Diff hygiene | `git diff --check` | PASS |
| Static linters | `python3 tools/agents/verify.py --changed-files <files> --linters-only` | PASS (agent config, layer references, display tiers, UI assets, scheduler ownership; syscall ABI skipped: no ABI changes) |
| QEMU boot/guest | QEMU absent and no kernel changes | BLOCKED / NOT_RUN |

## Limitations

- This change hardens the cache component and its existing synchronous block
  request contract. It does not add a filesystem journal, change filesystem
  format or claims crash consistency for filesystem metadata.
- The power-loss fixture proves that dirty cache state is preserved on write
  completion failure or flush failure and that data is not reported durable
  until flush succeeds. Real power loss also destroys volatile host RAM; after
  loss, only data that reached the durable image is guaranteed by the driver
  model.
- Tests are host-level tests with deterministic memory-backed fault drivers.
  Native guest execution was not run because QEMU is not installed.
