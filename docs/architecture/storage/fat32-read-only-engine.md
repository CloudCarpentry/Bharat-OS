---
title: Read-Only FAT32 Filesystem Engine (BH-FS-P0-004A)
status: Implemented (host-verified, isolated)
last_updated: 2027-01-01
---

# Read-Only FAT32 Filesystem Engine

## Scope and authority boundary

This document describes the isolated, read-only FAT32 engine added for
BH-FS-P0-004A. It reuses the bounded block volume layer from BH-STORAGE-P0-003A
and adds a reusable storage-stack mechanism.

It does **not** implement:

- FAT32 writes, create, delete, rename, formatting, or repair.
- automatic mounting of removable or untrusted media.
- production VFS routing, mount policy, capability checks, or service authority.
- persistent filesystem service activation.

The engine is host-verified only. It does not qualify a native persistent
filesystem service and does not close the parent persistent-storage epic.

## Components

- Header: `core/stacks/include/bharat/stacks/storage/fs/fat32.h`
- Implementation: `core/stacks/storage/fs/fat32/fat32.c`
- Host test: `quality/tests/host/test_fat32.c`
- Independent fixture generator: `quality/tests/host/fat32_image_gen.py`

The engine depends only on `bh_volume_t` / `bh_block_device_t` from the storage
stack. It is independent of specific block hardware and makes no heap
allocations.

## Volume discovery and validation

Mounting reads the boot sector through the bounded volume and validates:

- Boot signature and BPB geometry (bytes per sector, sectors per cluster,
  reserved sectors, FAT count, FAT size, total sectors).
- 512-byte and 4096-byte logical sectors; the BPB value must match the bounded
  volume block size.
- FAT32 detection by geometry (zero root-entry count, zero FAT16 size, nonzero
  FAT32 size, at least 65,525 data clusters), not by the filesystem label.
- Reserved sectors, FAT region size and capacity, data region start and bounds.
- Root directory cluster range, active FAT (mirroring disabled or enabled) and
  FSInfo sector index.
- Total sectors against the underlying volume capacity, so geometry that
  exceeds the partition is rejected before any out-of-range access.
- First FAT entry media descriptor.
- Optional FSInfo sector signatures; invalid signatures are treated as absent.

Malformed or contradictory fields, unsupported variants (FAT12/16, nonzero FS
version), arithmetic overflow, invalid cluster counts, and truncated views are
rejected with specific status codes.

## FAT and cluster chains

- 28-bit FAT32 entry lookups from the selected active FAT.
- Reserved, free, bad, out-of-range and end-of-chain values are handled
  explicitly.
- Cluster-to-LBA translation is checked against the volume data region.
- File chains are validated at open: truncated, overlong and cyclic chains are
  rejected before data reads.
- Directory and file traversal use bounded step limits (volume cluster count or
  `BH_FAT32_MAX_CHAIN_STEPS`) and constant-memory Brent cycle detection.
- All block reads go through `bh_volume_read`, so the authorized volume bounds
  and parent generation/removal checks are always enforced.

## Directory and filename handling

- Root and nested directory enumeration.
- 8.3 short names, including NT lowercase flags.
- Long File Name (LFN) decoding with sequence order, last-entry flag and
  checksum validation.
- Bounded UTF-16LE to UTF-8 conversion, including surrogate pairs, with invalid
  code points and path separators rejected.
- Deleted entries and volume labels are filtered. `.` and `..` are never
  returned.
- Path validation follows the repository convention: reject empty components,
  trailing slashes, `.`, `..`, backslashes, control bytes, overlong components,
  paths over `BH_FAT32_MAX_PATH_BYTES`, and depth over
  `BH_FAT32_MAX_PATH_DEPTH`.
- If LFN metadata is invalid or cannot fit the configured UTF-8 limit, the
  validated 8.3 short name is used. A valid LFN entry is exposed by its long
  name; its 8.3 alias is not separately matched.

Filename lookup semantics: ASCII letters are matched case-insensitively.
Non-ASCII UTF-8 bytes are matched exactly. Full Unicode case folding is not
implemented and is not claimed.

## Read-only API

`bh_fat32_open`, `bh_fat32_read`, `bh_fat32_read_at`, `bh_fat32_seek`,
`bh_fat32_tell`, `bh_fat32_file_query`, `bh_fat32_stat`, `bh_fat32_opendir`,
`bh_fat32_readdir`, `bh_fat32_closedir`, `bh_fat32_close`,
`bh_fat32_get_volume_info`, `bh_fat32_mount`, `bh_fat32_unmount`.

Supported behavior:

- Empty files, partial reads, end-of-file handling, seek bounds.
- Multiple open files and directories within compile-time limits.
- Files spanning multiple clusters and fragmented files.
- Backend I/O errors, device removal, stale parent generation and closed-handle
  rejection.
- Read-only operation: no write path exists and write callbacks are never
  invoked.

All write/create/delete/rename/format/repair operations remain unsupported.

## Storage integration

The engine mounts over `bh_volume_t`, so it supports:

- FAT32 directly on a block device (superfloppy image).
- FAT32 inside an MBR partition.
- FAT32 inside a GPT partition.

The volume layer provides partition-relative I/O, read-only enforcement, and
stale-handle rejection. The engine does not modify VFS routing, mount policy,
capability enforcement, or service authority.

## Resource model and build configuration

| Macro | Default | Purpose |
|---|---|---|
| `BH_STORAGE_ENABLE_FAT32` | 1 | Exclude engine from minimal profiles when 0 |
| `BH_FAT32_MAX_OPEN_FILES` | 8 | Maximum concurrent file handles |
| `BH_FAT32_MAX_OPEN_DIRS` | 4 | Maximum concurrent directory handles |
| `BH_FAT32_MAX_PATH_DEPTH` | 16 | Maximum path components |
| `BH_FAT32_MAX_PATH_BYTES` | 512 | Maximum path length |
| `BH_FAT32_MAX_NAME_BYTES` | 256 | Maximum decoded UTF-8 name length |
| `BH_FAT32_MAX_CHAIN_STEPS` | 0 | 0 uses the volume cluster count as bound |

Design properties:

- No unbounded allocations; the engine performs no dynamic allocation.
- The FAT table is not loaded into RAM; entries are read on demand.
- The caller provides the sector buffer (at least one logical sector).
- One-sector scratch reuse avoids a second block cache; there is no parallel
  caching layer.
- All sector and file-offset arithmetic uses checked 64-bit values.
- No floating point and no external library dependencies.
- Configurable limits and compile-time exclusion for minimal profiles.

## Verification evidence

Host environment: GCC 13.3.0, Linux x86_64. CMake, mkfs.fat, mtools, Clang,
QEMU and cross-compilation tools were not available in this environment.

| Check | Command | Status |
|---|---|---|
| Host build/tests (512/4096 sectors, MBR/GPT, malformed, stress, performance) | `gcc -std=c11 -O2 -Wall -Wextra -Werror -Icore/stacks/include -Icore/kernel/include -o /tmp/test_fat32 quality/tests/host/test_fat32.c core/stacks/storage/fs/fat32/fat32.c core/stacks/storage/volume/volume.c core/stacks/storage/partition/partition.c && python3 quality/tests/host/fat32_image_gen.py /tmp/fat32_ref && /tmp/test_fat32 /tmp/fat32_ref` | PASS |
| ASan + UBSan run | same sources with `-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer` and `ASAN_OPTIONS=detect_leaks=1` | PASS |
| Deterministic malformed boot metadata fuzz | 100,000 iterations in `test_fat32.c` (`fuzz accepted=0 / 100000`) | PASS |
| Randomized file-read and lifecycle operations | 10,000 iterations in `test_fat32.c` | PASS |
| Independent reference images | Python generator writes sparse superfloppy/MBR/GPT FAT32 images and reference files; engine reads are compared byte-for-byte | PASS |
| Existing partition/volume regression | `test_storage_partition.c` with `partition.c` and `volume.c` | PASS |
| Existing block-cache regression | `test_storage_cache.c` with generated `bharat/io_config.h` stub | PASS |
| CMake build/test registration | `quality/tests/host/CMakeLists.txt` updated; CMake not installed | BLOCKED |
| mkfs.fat / mtools reference images | host tools not installed; independent Python generator used | BLOCKED |
| Clang, QEMU, cross-target builds | tools not installed | NOT_RUN |
| Real hardware / removable media | no hardware available | NOT_RUN |

The existing partition/volume layer was corrected during integration:
oversized bounded-volume views and range checks now reject `count` values that
would underflow before comparison, and the standard CRC32 table entries at
indices 168–171 were fixed so independent GPT images validate.

## Memory and performance report

Measured with GCC `-O2` on the host test fixture (single-threaded, in-memory
sparse device). These numbers describe relative behavior and footprint, not
hardware storage throughput.

| Metric | Result |
|---|---|
| `sizeof(bh_fat32_t)` | 3,352 bytes |
| Per-open-file metadata | 40 bytes x 8 = 320 bytes |
| Per-open-directory metadata | 576 bytes x 4 = 2,304 bytes |
| Caller sector buffer | 512 or 4,096 bytes minimum |
| Heap allocations in engine | 0 |
| Compiled module size (`fat32.o`, `.text`) | 10,738 bytes |
| Mount initialization time | 0.2 us per mount (avg of 200) |
| Sequential 2 MiB read | 0.489 ms, ~4,094 MB/s, 8,191 backend reads |
| Random 4 KiB reads | 10,000 reads, 12.6 us/read, 284,628 backend reads |
| Fragmented file reads | 1,000 x 2,637 bytes, 0.7 us/open+read, 13,000 backend reads |
| Root directory enumeration | 1,000 enumerations, 1.1 us/enum, 3,000 backend reads |

Notes:

- Sequential reads perform one backend read per data sector through the
  caller's sector buffer; no second cache is introduced.
- Random reads traverse the FAT chain to the requested cluster from the start
  (or from the last cached cluster when forward), so cost grows with cluster
  index for large files.
- Peak temporary memory is the caller-provided filesystem context plus sector
  buffer; directory LFN scratch space is included in the directory handle and
  context sizes above.

## Remaining limitations and gates

- Not wired into kernel boot, VFS mount policy, or filesystem service.
- No capability mediation in this layer; callers must enforce authority.
- No automatic mounting of untrusted removable media.
- No write, formatting, repair, or filesystem checking support.
- Full Unicode case folding is not supported; ASCII-only case-insensitive
  lookup is documented above.
- Service integration remains gated on approved authority mechanisms and is
  addressed separately.
