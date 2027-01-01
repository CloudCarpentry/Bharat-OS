/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_STACKS_STORAGE_VOLUME_H
#define BHARAT_STACKS_STORAGE_VOLUME_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bharat/stacks/storage/partition.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Volume handle. */
typedef struct {
    bh_block_device_t *parent;
    uint64_t parent_generation;
    uint64_t start_lba;
    uint64_t block_count;
    uint32_t block_size;
    bool read_only;
    bool alive;
    bool initialized;
} bh_volume_t;

/* Initialize a bounded volume view over a parent device. */
bh_partition_status_t bh_volume_init(bh_volume_t *vol,
                                     bh_block_device_t *parent,
                                     uint64_t start_lba,
                                     uint64_t block_count,
                                     bool read_only);

/* Invalidate a volume (device removal/replacement). */
void bh_volume_invalidate(bh_volume_t *vol);

/* Validity check (including stale parent). */
bool bh_volume_is_valid(const bh_volume_t *vol);

/* Capacity reporting. */
uint64_t bh_volume_capacity_blocks(const bh_volume_t *vol);
uint64_t bh_volume_capacity_bytes(const bh_volume_t *vol);
uint32_t bh_volume_block_size(const bh_volume_t *vol);

/* Checked range validation (does not perform I/O). */
bh_partition_status_t bh_volume_check_range(const bh_volume_t *vol,
                                           uint64_t rel_lba,
                                           uint32_t count);

/* Partition-relative reads/writes. */
bh_partition_status_t bh_volume_read(bh_volume_t *vol,
                                    uint64_t rel_lba,
                                    uint32_t count,
                                    void *buf);

bh_partition_status_t bh_volume_write(bh_volume_t *vol,
                                     uint64_t rel_lba,
                                     uint32_t count,
                                     const void *buf);

bh_partition_status_t bh_volume_flush(bh_volume_t *vol);

/* Convenience: create volumes from a discovered partition table. */
bh_partition_status_t bh_volume_from_partition(bh_volume_t *vol,
                                              bh_block_device_t *parent,
                                              const bh_partition_t *part,
                                              bool read_only);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_STACKS_STORAGE_VOLUME_H */
