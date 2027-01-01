---
title: Native Partition Discovery and Bounded Block Volumes
status: Implemented (host-verified)
last_updated: 2027-01-01
---

# Native Partition Discovery and Bounded Block Volumes

## Scope

This document describes the partition discovery and bounded block volume
foundation added for BH-STORAGE-P0-003A. It is a mechanism layer only. It
does not implement filesystems, formatting, partition editing, or repair.

## Components

- Header: `core/stacks/include/bharat/stacks/storage/partition.h`
- Header: `core/stacks/include/bharat/stacks/storage/volume.h`
- Implementation: `core/stacks/storage/partition/partition.c`
- Implementation: `core/stacks/storage/volume/volume.c`
- Host tests: `quality/tests/host/test_storage_partition.c`

## Features

### MBR

- Signature verification (`0x55AA`).
- Four primary entries parsed with type, bootable flag, start LBA, length.
- Protective MBR detection (type `0xEE`).
- Empty entries skipped.
- Extended partition traversal with cycle detection and iteration limits.
- Overlap, invalid range, overflow and out-of-device rejection.

### GPT

- Signature (`EFI PART`), revision, header size validation.
- Header and entry-array CRC32 validation.
- Primary and backup headers with consistency checks.
- Read-only recovery from a valid backup when the primary is invalid (degraded).
- No automatic repair or overwrite.
- UTF-16 partition names decoded to bounded UTF-8.
- Usable LBA range validation.

### Block volumes

- Bounded view over a parent `bh_block_device_t`.
- Checked LBA translation and range validation.
- Read-only enforcement.
- Flush forwarding.
- Capacity reporting.
- Stale handle rejection on removal or replacement (generation check).

## Device independence

The partition engine operates on `bh_block_device_t`, which exposes read,
write and flush callbacks plus capacity and sector size. It is independent of
any specific driver. Logical sector sizes of 512 and 4096 bytes are supported.

## Build configuration

- `BH_STORAGE_ENABLE_MBR` (default 1)
- `BH_STORAGE_ENABLE_GPT` (default 1)
- `BH_PARTITION_MAX_PARTITIONS` (default 128)
- `BH_PARTITION_MAX_EXTENDED_ITERATIONS` (default 64)
- `BH_GPT_MAX_NAME_UTF16_UNITS` (default 36)

## Remaining integration limitations

- No integration with VFS mount policy or filesystem drivers.
- No capability mediation in this layer; callers must enforce authority.
- No automatic repair of corrupted tables.
- Extended partition logical partition overlap checks are basic.
- GPT recovery only from backup; no multi-copy or heuristic recovery.
- Not yet wired into kernel boot or storage service; host-verified only.
- Performance and memory measurements are not yet collected.
