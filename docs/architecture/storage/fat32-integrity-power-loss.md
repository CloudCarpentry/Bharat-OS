---
title: FAT32 Integrity Checker, Write Hardening and Power-Loss Qualification (BH-FS-P0-004C)
status: Implemented (host-verified, isolated)
last_updated: 2027-01-02
---

# FAT32 Integrity Checker and Power-Loss Qualification

## Scope

This note covers the BH-FS-P0-004C hardening work on the isolated FAT32 stack:

- Bounded, read-only integrity checker.
- Write-ordering audit and confirmed corrections.
- Deterministic power-loss simulator and read-only recovery assessment.
- Bounded crash-point and fault-qualification tests.

It does not activate a production persistent filesystem service, does not add a
journal or transactional on-disk format, and does not change VFS routing,
capability policy, NVMe hardware integration, SD, USB, scheduler, IPC, network
or board code. Ordinary FAT32 has no journal, so a crash between separate
metadata writes can still leave an incomplete update. The checker and recovery
report identify these states; they do not hide them.

## Components

- Checker header: `core/stacks/include/bharat/stacks/storage/fs/fat32_check.h`
- Checker implementation: `core/stacks/storage/fs/fat32/fat32_check.c`
- Write engine: `core/stacks/storage/fs/fat32/fat32.c`
- Power-loss simulator: `quality/tests/host/fat32_power_sim.{h,c}`
- Independent fixture builder: `quality/tests/host/fat32_test_image.h`
- Checker tests: `quality/tests/host/test_fat32_check.c`
- Crash qualification tests: `quality/tests/host/test_fat32_crash.c`

## Integrity checker

`bh_fat32_check()` uses only `bh_volume_read`. It never writes or flushes the
volume. All memory is caller-owned:

- One sector buffer (512 or 4096 bytes, matching the volume block size).
- One `uint32_t` owner tag per tracked cluster (`cluster - 2`).
- One bounded array of 64-bit name hashes for duplicate-name detection.
- Traversal limits: directories, chains, directory entries, chain steps and
  nesting depth.

The FAT table is never loaded as a whole. FAT entries are read on demand through
one cached sector. If the owner array capacity is smaller than the volume cluster
count, the result is `INCOMPLETE_SCAN`; if a configured traversal limit stops
validation, the result is `RESOURCE_LIMIT`. The checker never returns `CLEAN`
when validation is incomplete.

Result precedence:

`IO_ERROR` > `CORRUPT` > `RESOURCE_LIMIT` > `INCOMPLETE_SCAN` > `DEGRADED` > `CLEAN`

### Detected conditions

| Condition | Issue flag | Class |
|---|---|---|
| Invalid boot geometry | `INVALID_BOOT_GEOMETRY` | CORRUPT |
| Primary/backup boot mismatch | `BACKUP_BOOT_MISMATCH` | DEGRADED |
| Invalid FAT entry | `INVALID_FAT_ENTRY` | CORRUPT |
| Cyclic cluster chain | `CYCLIC_CHAIN` | CORRUPT |
| Cross-linked cluster chain | `CROSS_LINKED_CHAIN` | CORRUPT |
| Orphaned cluster | `ORPHAN_CLUSTER` | DEGRADED |
| Invalid directory entry | `INVALID_DIR_ENTRY` | CORRUPT |
| File size / chain mismatch | `SIZE_CHAIN_MISMATCH` | CORRUPT |
| Invalid root directory reference | `INVALID_ROOT_REFERENCE` | CORRUPT |
| FAT mirror disagreement | `FAT_MIRROR_MISMATCH` | DEGRADED |
| Incorrect FSInfo counter | `FSINFO_COUNTER_MISMATCH` | DEGRADED |
| Invalid long-filename metadata | `INVALID_LFN` | DEGRADED |
| Duplicate conflicting filename | `DUPLICATE_NAME` | CORRUPT |

### Coverage limitations

- The owner map tracks clusters from 2 to `cluster_capacity + 1`. Disks with
  more clusters than the caller-provided map are reported as
  `INCOMPLETE_SCAN`; orphan inference is skipped when coverage is partial.
- Orphan inference is also skipped when a traversal limit stops the scan.
- Backup-boot comparison uses the BPB backup sector field, or sector 6.
- FAT mirror comparison is bounded to 64 reported mismatched sectors.
- `.` and `..` directory entries are skipped and not treated as cross-links.
- Duplicate-name detection compares case-insensitive decoded long names and 8.3
  short-name hashes; it does not perform full Unicode case folding.
- Caller workspace is single-owner and not reentrant.

### Build-time exclusion

`BH_STORAGE_ENABLE_FAT32_CHECK` defaults to 1. When set to 0, or when
`BH_STORAGE_ENABLE_FAT32` is 0, the checker compiles to small stubs that return
`BH_FAT32_ERR_DISABLED`. CMake option: `BH_STORAGE_ENABLE_FAT32_CHECK`.

### Resource profiles

The checker itself contains no large static buffers and no heap use. Callers
size the workspace to the product profile:

| Profile class | Typical owner map | Traversal limits | Result on larger disk |
|---|---|---|---|
| MPU / MMU-Lite (ARM32, RISC-V32) | 1,024–8,192 tags (4–32 KiB) | small chain/dir/entry limits | `INCOMPLETE_SCAN` or `RESOURCE_LIMIT` |
| ARM64 / RISC-V64 / x86_64 | up to full cluster count | full bounded limits | `CLEAN` when valid |

Coverage must be reported as partial (`INCOMPLETE_SCAN` / `RESOURCE_LIMIT`) when
the caller supplies a small profile. No desktop-sized recovery buffer is
required by the module.

### Recovery assessment and dry-run recommendations

`bh_fat32_check_report_t` includes a `bh_fat32_recovery_report_t` with:

- `orphaned_clusters`
- `fat_mirror_disagreement`
- `incomplete_file_updates`
- `invalid_directory_references`
- `allocation_counter_incorrect`
- `potentially_recoverable_files`
- `manual_repair_required`
- bounded dry-run `proposals[]` (sync backup boot, sync FAT mirror sector,
  clear orphan cluster, update FSInfo, and related proposals)

Proposals describe changes only. The checker never applies them.

## Write-ordering audit and corrections

Audited sequences in the BH-STORAGE-P0-004B write path:

1. **Stale-data exposure (confirmed defect, corrected).** Cluster allocation
   previously published the FAT end-of-chain entry before zeroing the cluster.
   A power loss between those writes could expose stale data when the cluster was
   later read. Order is now: find free cluster → zero all data sectors → publish
   the FAT entry as allocated → update FSInfo. Allocation never selects a cluster
   whose FAT entry is non-zero, so another file's allocated cluster is not
   overwritten.
2. **Chain link publication (confirmed defect, corrected).** New clusters were
   marked end-of-chain twice, once before zeroing and again after linking. Order
   is now: zero new cluster → publish new cluster end-of-chain → link the
   previous cluster to the new cluster. A crash between the last two steps leaves
   an orphaned but zeroed cluster, not a stale or cross-linked chain.
3. **FAT mirror ordering (hardened).** Mirror copies are written before the
   active FAT. A crash between copies leaves the active view at its previous
   value and the checker reports `FAT_MIRROR_MISMATCH` for manual repair.
4. **Directory-entry publication order (hardened).** `bh_fat32_sync()` now
   flushes data and FAT publications before writing the updated directory entry
   (first cluster and size), then flushes again. This adds one flush per sync
   (two flushes total). A crash between the flush and directory write can leave
   an incomplete file update, which the checker reports as
   `SIZE_CHAIN_MISMATCH` or orphaned clusters; it does not affect other files.
5. **Directory slot extension (corrected).** Directory-chain extension now uses
   the same zero → publish end-of-chain → link order and has a bounded chain
   step limit.
6. **Resource leaks and bounds (corrected).** File slot capacity is checked
   before directory-entry publication. The directory scan in `find_dir_slot`
   and chain walk in `ensure_cluster_at` are bounded against cyclic chains.
   Partial writes (for example disk-full after one cluster) now update the file
   size and mark the handle dirty before returning the error, so `sync` publishes
   the consistent partial file.
7. **FSInfo unknown free count (hardened).** An unknown FSInfo free count
   (`0xFFFFFFFF`) is no longer decremented on allocation.

Degraded-mode behavior is preserved: metadata/failed-flush errors set
`degraded`, and later writes return `BH_FAT32_ERR_DEGRADED`.

No journal or transaction guarantee is claimed for ordinary FAT32.

## Deterministic power-loss simulator

`sim_power_disk_t` implements `bh_block_device_t` with separate persisted and
volatile sector images and a dirty-sector list. It models:

- successful flush (commits volatile to persisted),
- failed flush (returns I/O error, no commit),
- failed sector write,
- partial/torn sector write (`torn_bytes` prefix; configurable atomic-sector
  assumption makes torn injection all-or-nothing),
- unexpected device removal,
- simulated power loss (discards volatile state),
- simulated restart (discards volatile, clears removal, advances generation).

Fault injection is specified by a 1-based write/flush boundary index. Tests
enumerate every observed boundary for selected workloads in both volatile-cache
and write-through device modes. After power loss the tests restart the device,
reopen the persisted image, run the integrity checker, verify unrelated files,
verify neighbor sectors outside the partition, and assert that the checker made
no writes.

## Verification evidence

Host environment: GCC 13.3.0, Linux x86_64, Python 3 available. CMake, mkfs.fat,
fsck.fat, Clang, QEMU and cross-compilers were not available.

| Check | Command | Status |
|---|---|---|
| Existing FAT32 read regression | `gcc -std=c11 -O2 -Wall -Wextra -Werror -Icore/stacks/include -Icore/kernel/include -o /tmp/test_fat32 quality/tests/host/test_fat32.c core/stacks/storage/fs/fat32/fat32.c core/stacks/storage/volume/volume.c core/stacks/storage/partition/partition.c && python3 quality/tests/host/fat32_image_gen.py /tmp/fat32_ref && /tmp/test_fat32 /tmp/fat32_ref` | PASS |
| Checker + recovery + 100,000 malformed metadata iterations | `gcc -std=c11 -O2 -Wall -Wextra -Werror -Icore/stacks/include -Icore/kernel/include -Iinterface/include -Iquality/tests/host -o /tmp/test_fat32_check quality/tests/host/test_fat32_check.c quality/tests/host/fat32_power_sim.c core/stacks/storage/fs/fat32/fat32_check.c core/stacks/storage/fs/fat32/fat32.c core/stacks/storage/volume/volume.c core/stacks/storage/partition/partition.c && /tmp/test_fat32_check` | PASS |
| Power-loss crash points + 20,000 lifecycle ops | `gcc -std=c11 -O2 -Wall -Wextra -Werror -DBH_STORAGE_ENABLE_FAT32_WRITE=1 -DBH_FAT32_ENABLE_WRITE=1 -Icore/stacks/include -Icore/kernel/include -Iinterface/include -Iquality/tests/host -o /tmp/test_fat32_crash quality/tests/host/test_fat32_crash.c quality/tests/host/fat32_power_sim.c core/stacks/storage/fs/fat32/fat32_check.c core/stacks/storage/fs/fat32/fat32.c core/stacks/storage/volume/volume.c core/stacks/storage/partition/partition.c && /tmp/test_fat32_crash` | PASS |
| ASan + UBSan (read, checker, crash) | same sources with `-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer`, `ASAN_OPTIONS=detect_leaks=1` | PASS |
| GCC strict warnings (checker and write engine) | `-std=c11 -O2 -Wall -Wextra -Werror -Wpedantic -Wstrict-prototypes -Wmissing-prototypes -Wshadow` | PASS |
| Build-time exclusion | `-DBH_STORAGE_ENABLE_FAT32_CHECK=0` and `-DBH_STORAGE_ENABLE_FAT32=0` compile | PASS |
| Existing GPT/MBR partition tests | `test_storage_partition.c` with `partition.c` and `volume.c` | PASS |
| Existing block-cache integrity test | `test_storage_cache.c` with generated `bharat/io_config.h` stub | PASS |
| Existing storage lifecycle test | `test_storage_lifecycle.c` with `block.c`, `health.c`, `memblk.c` | PASS |
| CMake build/test registration | `quality/tests/host/CMakeLists.txt` and `core/stacks/storage/CMakeLists.txt` updated; CMake not installed | BLOCKED |
| fsck.fat independent reference | host tool not installed | BLOCKED |
| mkfs.fat / mtools reference images | host tools not installed; independent Python/C fixture builders used | BLOCKED |
| QEMU five-target matrix | QEMU and cross-compilers not installed | NOT_RUN |
| Real hardware / removable media | no hardware available | NOT_RUN |

## Performance and memory evidence

Measured with GCC 13.3.0 `-O2` on the host in-memory sparse simulator. These are
relative software measurements, not hardware storage throughput or durability.

| Metric | Result |
|---|---|
| `sizeof(bh_fat32_check_workspace_t)` | 3,608 bytes |
| Caller sector buffer | 4,096 bytes (512 or 4096 by volume) |
| Owner map for 65,525 clusters | 262,100 bytes |
| Name hash array (1,024 entries) | 8,192 bytes |
| Heap allocations in checker | 0 |
| Full clean check on 65,525-cluster fixture | 0.38–0.52 ms/check (repeated host runs) |
| Clusters checked | 65,534 (all FAT entries + referenced chains) |
| Clusters checked per second | ~125–171 million (in-memory simulator) |
| Backend sector reads per full check | 1,562 |
| Recovery report size | 160 bytes (8 bounded proposals) |
| `fat32_check.o` `.text` | 8,960 bytes (`.bss` 4,128 bytes) |
| `fat32.o` `.text` | 12,083 bytes read-only; 19,151 bytes with write support enabled |
| Crash points tested (volatile + write-through) | 209 |
| Crash outcomes | 125 CLEAN, 82 DEGRADED, 2 CORRUPT, 0 INCOMPLETE_SCAN/IO_ERROR |
| Torn-write sweep outcomes | 2 write-boundary points: 1 CLEAN, 1 CORRUPT (target directory entry) |
| Unrelated files and neighbor partition sectors | verified unchanged at every crash point |
| Checker writes during crash validation | 0 |
| Randomized lifecycle operations | 20,000 operations, 20 CLEAN integrity checkpoints |
| Per-workload write/flush boundaries | new_file 14/2, append 2/2, overwrite 3/2, dir_publish 2/2, fragmented 36/4, repeated_flush 18/6, multi_file 15/4 |
| Additional flush per sync | +1 (data/FAT flush before directory publication) |

The two CORRUPT crash outcomes are interrupted metadata updates (size/chain
mismatch or incomplete directory entry on torn sector writes) on the file being
modified. Recovery assessment reports them for manual repair; unaffected files
and neighbor sectors stay intact.

## Remaining limitations and gates

- FAT32 still has no journal; power loss between separate metadata writes can
  require recovery or read-only operation for the affected file.
- Automatic destructive repair is out of scope; only dry-run proposals exist.
- Real-device and emulator qualification is NOT_RUN on this host.
- Production persistent filesystem service activation remains gated on the
  relevant authority approvals; this work does not close the full
  persistent-storage roadmap.
