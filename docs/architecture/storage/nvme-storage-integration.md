# NVMe Storage Integration (BH-STORAGE-P0-006B)

## Scope

This document describes the host-qualified integration of the existing NVMe
command/queue/namespace engine with the Bharat-OS block I/O abstraction, block
cache, GPT/MBR partition discovery, bounded volumes and read-only FAT32
filesystem.

Host simulation results are not real-device qualification.

## Reusable Adapter

`core/drivers/storage/nvme/nvme_block_device.h` and `.c` provide a minimal
NVMe-to-`bh_block_device_t` adapter (`nvme_block_adapter_ctx_t`). The adapter
binds an NVMe simulated controller, submission/completion queue and parsed
geometry to the authoritative block device structures. It exposes:

- `nvme_adapter_bh_read/write/flush` for partition/volume/FAT32 consumers.
- `bh_block_device_t` access via `nvme_block_adapter_bh_device`.
- `block_device_t` with driver ops via `nvme_block_adapter_block_device`.

Synchronous operations use the real `nvme_queue_submit`, `nvme_sim_process`
and `nvme_queue_poll` path; they do not read simulated storage directly.

## Integrated Pipeline

FAT32 reader -> bounded volume -> partition discovery -> bh block device ->
NVMe command preparation -> submission/completion queues -> simulated NVMe
backend.

Verified by `quality/tests/host/drivers/test_nvme_storage_integration.c`:
superfloppy, MBR and GPT images; root/nested enumeration and file reads;
fault injection; 20,000 lifecycle reads.

## Performance (host software, simulated backend)

- 20,000 sequential single-block reads: 0.36 s (~55,000 software IOPS).
- Adapter object size: 7,672 bytes (text 7,536).
- No floating point dependency; caller-owned buffers.

## Fault Injection

Backend read/write failure, failed flush, command timeout, queue exhaustion,
invalid completion, device removal/replacement and corrupted partition/FAT
metadata propagate to the original consumer. A failed operation never returns
successful data.

## Verification Commands

Direct GCC (strict):

```
gcc -std=c11 -D_FILE_OFFSET_BITS=64 -D_POSIX_C_SOURCE=200809L \\
  -Wall -Wextra -Werror -Wpedantic -Wconversion -Wshadow \\
  -I interface/include -I core/stacks/include -I core/kernel/include \\
  -I core/drivers/storage/nvme \\
  quality/tests/host/drivers/test_nvme_storage_integration.c \\
  core/drivers/storage/nvme/nvme_protocol.c \\
  core/drivers/storage/nvme/nvme_namespace.c \\
  core/drivers/storage/nvme/nvme_queue.c \\
  core/drivers/storage/nvme/nvme_block.c \\
  core/drivers/storage/nvme/nvme_sim.c \\
  core/drivers/storage/nvme/nvme_block_device.c \\
  core/stacks/storage/partition/partition.c \\
  core/stacks/storage/volume/volume.c \\
  core/stacks/storage/fs/fat32/fat32.c \\
  -o test_nvme_storage_integration
```

ASan/UBSan:

```
... -fsanitize=address,undefined -g ...
```
