# Flash Filesystem Adapter and Virtual NOR Backend

## Status

- **Status**: Implemented (isolated host-qualified mechanism)
- **Task**: BH-FS-P0-005A
- **littlefs integration**: BLOCKED (upstream source not available in repository)

## Overview

This document describes the generic flash storage adapter and virtual SPI NOR backend
implemented as part of BH-FS-P0-005A. These components provide a portable, power-loss-resilient
foundation for small embedded persistent storage.

## Components

### 1. Generic Flash Adapter (`core/stacks/storage/fs/flash/flash_adapter.c`)

A portable flash backend abstraction that models NOR flash behavior correctly.

**Key features:**
- Read, program, erase, and sync operations
- Read/program alignment enforcement
- Erase-block geometry validation
- Checked block ranges (bounds checking)
- Configurable total capacity
- Error propagation with detailed result codes
- NOR flash semantics: program changes bits 1→0 only; erase restores bits to 1

**API:**
- `flash_dev_init()` — Initialize a flash device
- `flash_validate_geometry()` — Validate flash geometry
- `flash_read()` — Read from flash (with alignment checks)
- `flash_program()` — Program to flash (with alignment checks)
- `flash_erase()` — Erase a block (with alignment checks)
- `flash_sync()` — Sync pending operations
- `flash_capacity()` — Get total capacity
- `flash_range_valid()` — Check if offset+size is within bounds
- `flash_program_aligned()` — Check program alignment
- `flash_read_aligned()` — Check read alignment
- `flash_block_aligned()` — Check block alignment

### 2. Virtual SPI NOR Backend (`core/stacks/storage/fs/flash/virt_nor.c`)

A deterministic virtual SPI NOR flash device for testing.

**Key features:**
- Erase-before-write constraints (NOR semantics)
- Failed programming simulation
- Failed erase simulation
- Worn block simulation (erase cycle limits)
- Failed block simulation (I/O errors)
- Power loss during programming
- Power loss during metadata operations
- Simulated restart
- Erase-cycle statistics

**Configuration profiles:**
- 256 KiB storage partition
- 512 KiB storage partition
- 1 MiB storage partition

**API:**
- `virt_nor_init()` — Initialize virtual NOR
- `virt_nor_destroy()` — Free resources
- `virt_nor_get_dev()` — Get flash device handle
- `virt_nor_power_loss()` — Simulate power loss
- `virt_nor_restart()` — Simulate restart
- `virt_nor_reset()` — Reset to erased state
- `virt_nor_read_count()` / `virt_nor_program_count()` / `virt_nor_erase_count()` / `virt_nor_sync_count()` — Statistics
- `virt_nor_erase_cycles()` — Per-block erase cycle count
- `virt_nor_set_fail_program()` / `virt_nor_set_fail_erase()` — Fault injection
- `virt_nor_set_worn_block()` / `virt_nor_set_failed_block()` — Block failure injection
- `virt_nor_set_power_loss_at()` — Power loss timing

### 3. Configuration Profiles

Test configurations for three partition sizes:

| Profile | Total Size | Block Size | Sector Size | Program Size | Read Size |
|---------|-----------|------------|-------------|--------------|-----------|
| Small   | 256 KiB   | 4096       | 4096        | 256          | 1         |
| Medium  | 512 KiB   | 4096       | 4096        | 256          | 1         |
| Large   | 1 MiB     | 4096       | 4096        | 256          | 1         |

Geometry is configurable; no particular physical flash chip is assumed.

## littlefs Integration Status: BLOCKED

The upstream littlefs library is not present in the repository. No standalone `lfs.h` or littlefs source
was found. The only littlefs references are in the LVGL graphics library (third-party), which is not
suitable for direct integration.

**Required for unblocking:**
- Acquire a pinned, reviewed upstream littlefs release
- Place it under `third_party/` following repository license/provenance requirements
- Wire the flash adapter as the littlefs block device backend

Until littlefs is available, file operations (mount, unmount, create, read, write, directory enumeration,
sync, rename, delete, capacity reporting) remain unimplemented. The flash adapter and virtual NOR
backend are independently tested and verified.

## Verification

- Host tests: `quality/tests/host/test_flash_virt_nor.c`
- ASan and UBSan: PASS
- Freestanding compile: PASS
- Strict GCC (-Wall -Wextra): PASS

## Resource Measurements

Measured on host (x86_64, GCC, -O0, no optimization):

| Component | Text (bytes) | Data (bytes) | BSS (bytes) |
|-----------|-------------|-------------|-------------|
| flash_adapter.o | 2030 | 0 | 0 |
| virt_nor.o | 4137 | 64 | 48 |

- The flash adapter has no dynamic allocation and uses caller-owned buffers.
- The virtual NOR backend allocates backing memory proportional to configured capacity
  (e.g., 256 KiB for the small profile, 1 MiB for the large profile).
- Per-block erase cycle tracking: 4 bytes per block (e.g., 64 bytes for 256 KiB / 4 KiB blocks).
- The flash adapter itself has zero BSS (no global state).
- RAM workspace for the adapter is limited to the flash_dev_t struct (pointer + geometry + flags).

### Erase Cycle Statistics

Erase cycle counts are tracked per-block in the virtual NOR backend.
Software write amplification and mount cost measurements require the littlefs integration
which is currently BLOCKED.
