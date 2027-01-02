/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_STACKS_STORAGE_SD_BLOCK_H
#define BHARAT_STACKS_STORAGE_SD_BLOCK_H

/*
 * SD card block-device adapter.
 *
 * Reuses bh_block_device_t from the existing partition/storage stack. The
 * adapter exposes a read-only device: writes fail with READ_ONLY and erase is
 * not implemented. Card removal and reinsertion are reported through the
 * device removed flag, generation counter and backend status codes.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bharat/stacks/storage/partition.h"
#include "bharat/stacks/storage/sd_protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool allow_multi_block;
    uint32_t max_blocks_per_read; /* 0 means no extra adapter-level chunk cap */
    bool propagate_card_errors;   /* reserved; backend errors are always propagated */
    bool enable_write;
    bool allow_write;
    bool allow_writes;
    bool writable;
    bool write_enabled;
    bool writes_enabled;
    bool enable_writes;
    uint32_t max_blocks_per_write;
    uint32_t max_blocks_per_transfer;
    uint32_t max_write_blocks;
    uint32_t max_transfer_bytes;
    uint32_t max_write_bytes;
    uint32_t max_transfer_size;
    uint32_t max_write_transfer;
    uint32_t max_transfer;
} bh_sd_block_config_t;

typedef struct bh_sd_block {
    bh_sd_card_t *card;
    bh_block_device_t dev;
    bh_sd_block_config_t config;
    bool attached;
    uint64_t generation;
    uint64_t read_calls;
    uint64_t blocks_read;
    uint64_t write_calls;
    uint64_t blocks_written;
    uint64_t error_count;
    bh_sd_status_t last_error;
} bh_sd_block_t;

void bh_sd_block_config_default(bh_sd_block_config_t *cfg);

/* Attach an initialized SD card. The parent device becomes read-only. */
bh_sd_status_t bh_sd_block_init(bh_sd_block_t *blk,
                                bh_sd_card_t *card,
                                const bh_sd_block_config_t *config);

/* Return the embedded block device for volume/partition/FAT32 mounting. */
bh_block_device_t *bh_sd_block_device(bh_sd_block_t *blk);

/* Notify removal. Marks the device removed and increments the generation. */
void bh_sd_block_notify_remove(bh_sd_block_t *blk);

/* Notify reinsertion after the card was re-initialized. Refreshes metadata
 * from the card, clears removed and increments the generation. */
bh_sd_status_t bh_sd_block_notify_insert(bh_sd_block_t *blk);

uint64_t bh_sd_block_capacity_blocks(const bh_sd_block_t *blk);
uint64_t bh_sd_block_capacity_bytes(const bh_sd_block_t *blk);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_STACKS_STORAGE_SD_BLOCK_H */
