/* SPDX-License-Identifier: MIT */
#include "bharat/stacks/storage/sd_block.h"

#include <lib/base/string.h>

#if BH_STORAGE_ENABLE_SD

static bh_partition_status_t map_sd_status(bh_sd_status_t st) {
    switch (st) {
    case BH_SD_OK:
        return BH_PARTITION_OK;
    case BH_SD_ERR_INVALID_ARGUMENT:
        return BH_PARTITION_ERR_INVALID_ARGUMENT;
    case BH_SD_ERR_DETACHED:
        return BH_PARTITION_ERR_DEVICE_REMOVED;
    case BH_SD_ERR_OUT_OF_RANGE:
        return BH_PARTITION_ERR_OUT_OF_RANGE;
    case BH_SD_ERR_OVERFLOW:
        return BH_PARTITION_ERR_OVERFLOW;
    case BH_SD_ERR_READ_ONLY:
        return BH_PARTITION_ERR_READ_ONLY;
    case BH_SD_ERR_UNSUPPORTED:
    case BH_SD_ERR_NOT_INITIALIZED:
        return BH_PARTITION_ERR_UNSUPPORTED;
    case BH_SD_ERR_IO:
    case BH_SD_ERR_TIMEOUT:
    case BH_SD_ERR_CRC:
    case BH_SD_ERR_UNEXPECTED_RESPONSE:
    case BH_SD_ERR_ILLEGAL_COMMAND:
    case BH_SD_ERR_RETRY_EXHAUSTED:
    case BH_SD_ERR_CARD_ERROR:
        return BH_PARTITION_ERR_IO;
    default:
        return BH_PARTITION_ERR_IO;
    }
}

static void record_error(bh_sd_block_t *blk, bh_sd_status_t st) {
    blk->error_count++;
    blk->last_error = st;
    if (st == BH_SD_ERR_DETACHED) {
        blk->attached = false;
        blk->dev.removed = true;
        blk->generation++;
        blk->dev.generation = blk->generation;
        if (blk->card) bh_sd_card_mark_detached(blk->card);
    }
}

static bh_partition_status_t adapter_read(void *ctx,
                                          uint64_t lba,
                                          uint32_t count,
                                          void *buf) {
    bh_sd_block_t *blk = (bh_sd_block_t *)ctx;
    if (!blk || !blk->card) return BH_PARTITION_ERR_INVALID_ARGUMENT;
    if (!buf && count > 0U) return BH_PARTITION_ERR_INVALID_ARGUMENT;
    if (count == 0U) return BH_PARTITION_ERR_INVALID_ARGUMENT;
    if (!blk->attached || blk->dev.removed || blk->card->detached) {
        return BH_PARTITION_ERR_DEVICE_REMOVED;
    }
    if (blk->dev.block_size == 0U) return BH_PARTITION_ERR_BAD_SIZE;

    /* Overflow-safe range validation against the reported capacity. */
    if (lba >= blk->dev.capacity_blocks ||
        (uint64_t)count > blk->dev.capacity_blocks - lba) {
        return BH_PARTITION_ERR_OUT_OF_RANGE;
    }
    if (lba > (UINT64_MAX / (uint64_t)blk->dev.block_size)) {
        return BH_PARTITION_ERR_OVERFLOW;
    }

    blk->read_calls++;
    uint8_t *out = (uint8_t *)buf;
    uint32_t done = 0U;
    uint32_t chunk_cap = blk->config.max_blocks_per_read;
    if (chunk_cap == 0U) chunk_cap = count;

    while (done < count) {
        uint32_t remaining = count - done;
        uint32_t chunk = remaining;
        if (blk->config.allow_multi_block) {
            if (chunk > chunk_cap) chunk = chunk_cap;
        } else {
            chunk = 1U;
        }
        bh_sd_status_t st = bh_sd_read_blocks(blk->card,
                                               lba + done,
                                               chunk,
                                               out + (size_t)done * blk->dev.block_size);
        if (st != BH_SD_OK) {
            record_error(blk, st);
            return map_sd_status(st);
        }
        done += chunk;
        blk->blocks_read += chunk;
    }
    return BH_PARTITION_OK;
}

static bool adapter_write_enabled(const bh_sd_block_t *blk) {
    if (!blk) return false;
    if (blk->dev.read_only) return false;
    return true;
}

static uint32_t adapter_write_chunk_cap(const bh_sd_block_t *blk) {
    uint32_t cap = blk->config.max_blocks_per_write;
    if (cap == 0U) cap = blk->config.max_blocks_per_transfer;
    if (cap == 0U) cap = blk->config.max_write_blocks;
    if (cap == 0U) cap = blk->config.max_blocks_per_read;
    if (cap == 0U) cap = 16U;
    if (blk->config.max_transfer_bytes != 0U && blk->dev.block_size != 0U) {
        uint32_t t = blk->config.max_transfer_bytes / blk->dev.block_size;
        if (t != 0U && t < cap) cap = t;
    }
    if (blk->config.max_write_bytes != 0U && blk->dev.block_size != 0U) {
        uint32_t t = blk->config.max_write_bytes / blk->dev.block_size;
        if (t != 0U && t < cap) cap = t;
    }
    if (blk->config.max_transfer_size != 0U && blk->dev.block_size != 0U) {
        uint32_t t = blk->config.max_transfer_size / blk->dev.block_size;
        if (t != 0U && t < cap) cap = t;
    }
    if (blk->config.max_write_transfer != 0U && blk->dev.block_size != 0U) {
        uint32_t t = blk->config.max_write_transfer / blk->dev.block_size;
        if (t != 0U && t < cap) cap = t;
    }
    if (blk->config.max_transfer != 0U && blk->dev.block_size != 0U) {
        uint32_t t = blk->config.max_transfer / blk->dev.block_size;
        if (t != 0U && t < cap) cap = t;
    }
    if (cap == 0U) cap = 1U;
    return cap;
}

static bh_partition_status_t adapter_write(void *ctx,
                                           uint64_t lba,
                                           uint32_t count,
                                           const void *buf) {
    bh_sd_block_t *blk = (bh_sd_block_t *)ctx;
    if (!blk || !blk->card) return BH_PARTITION_ERR_INVALID_ARGUMENT;
    if (!buf && count > 0U) return BH_PARTITION_ERR_INVALID_ARGUMENT;
    if (count == 0U) return BH_PARTITION_ERR_INVALID_ARGUMENT;
    if (!blk->attached || blk->dev.removed || blk->card->detached) {
        return BH_PARTITION_ERR_DEVICE_REMOVED;
    }
    if (blk->generation != blk->dev.generation) {
        return BH_PARTITION_ERR_DEVICE_REMOVED;
    }
    if (!adapter_write_enabled(blk)) {
        blk->error_count++;
        blk->last_error = BH_SD_ERR_READ_ONLY;
        return BH_PARTITION_ERR_READ_ONLY;
    }
    if (blk->dev.block_size == 0U) return BH_PARTITION_ERR_BAD_SIZE;

    if (lba >= blk->dev.capacity_blocks ||
        (uint64_t)count > blk->dev.capacity_blocks - lba) {
        return BH_PARTITION_ERR_OUT_OF_RANGE;
    }

    blk->write_calls++;
    const uint8_t *in = (const uint8_t *)buf;
    uint32_t done = 0U;
    uint32_t chunk_cap = adapter_write_chunk_cap(blk);

    while (done < count) {
        uint32_t remaining = count - done;
        uint32_t chunk = remaining;
        if (chunk > chunk_cap) chunk = chunk_cap;
        if (chunk == 0U) chunk = 1U;

        bh_sd_status_t st = bh_sd_write_blocks(blk->card,
                                                lba + done,
                                                chunk,
                                                in + (size_t)done * blk->dev.block_size);
        if (st != BH_SD_OK) {
            record_error(blk, st);
            /* Partial completion: done blocks already written. */
            return map_sd_status(st);
        }
        done += chunk;
        blk->blocks_written += chunk;
    }
    return BH_PARTITION_OK;
}

static bh_partition_status_t adapter_flush(void *ctx) {
    bh_sd_block_t *blk = (bh_sd_block_t *)ctx;
    if (!blk) return BH_PARTITION_ERR_INVALID_ARGUMENT;
    if (!blk->attached || blk->dev.removed) return BH_PARTITION_ERR_DEVICE_REMOVED;
    return BH_PARTITION_OK;
}

void bh_sd_block_config_default(bh_sd_block_config_t *cfg) {
    if (!cfg) return;
    memset(cfg, 0, sizeof(*cfg));
    cfg->allow_multi_block = true;
    cfg->max_blocks_per_read = 16U;
    cfg->propagate_card_errors = true;
}

static void fill_device_fields(bh_sd_block_t *blk) {
    blk->dev.block_size = blk->card->block_size;
    blk->dev.capacity_blocks = blk->card->capacity_blocks;
    blk->dev.read_only = !(blk->config.enable_write || blk->config.allow_write ||
                           blk->config.allow_writes || blk->config.writable ||
                           blk->config.write_enabled || blk->config.writes_enabled ||
                           blk->config.enable_writes);
    blk->dev.removed = false;
    blk->dev.generation = blk->generation;
    blk->dev.read_blocks = adapter_read;
    blk->dev.write_blocks = adapter_write;
    blk->dev.flush = adapter_flush;
    blk->dev.ctx = blk;
}

bh_sd_status_t bh_sd_block_init(bh_sd_block_t *blk,
                                bh_sd_card_t *card,
                                const bh_sd_block_config_t *config) {
    if (!blk || !card) return BH_SD_ERR_INVALID_ARGUMENT;
    if (!bh_sd_card_is_ready(card)) return BH_SD_ERR_NOT_INITIALIZED;
    if (card->block_size != BH_SD_BLOCK_SIZE) return BH_SD_ERR_UNSUPPORTED;
    if (card->capacity_blocks == 0U) return BH_SD_ERR_BAD_METADATA;
    if (card->capacity_blocks > (UINT64_MAX / card->block_size)) {
        return BH_SD_ERR_OVERFLOW;
    }
    memset(blk, 0, sizeof(*blk));
    blk->card = card;
    if (config) {
        blk->config = *config;
    } else {
        bh_sd_block_config_default(&blk->config);
    }
    if (!blk->config.allow_multi_block) {
        blk->config.max_blocks_per_read = 1U;
    } else if (blk->config.max_blocks_per_read == 0U) {
        blk->config.max_blocks_per_read = 16U;
    }
    blk->attached = true;
    blk->generation = 1U;
    blk->last_error = BH_SD_OK;
    fill_device_fields(blk);
    if (card->write_protected) blk->dev.read_only = true;
    return BH_SD_OK;
}

bh_block_device_t *bh_sd_block_device(bh_sd_block_t *blk) {
    if (!blk) return NULL;
    return &blk->dev;
}

void bh_sd_block_notify_remove(bh_sd_block_t *blk) {
    if (!blk) return;
    if (blk->attached || !blk->dev.removed) {
        blk->generation++;
        blk->dev.generation = blk->generation;
    }
    blk->attached = false;
    blk->dev.removed = true;
    if (blk->card) bh_sd_card_mark_detached(blk->card);
}

bh_sd_status_t bh_sd_block_notify_insert(bh_sd_block_t *blk) {
    if (!blk || !blk->card) return BH_SD_ERR_INVALID_ARGUMENT;
    if (!bh_sd_card_is_ready(blk->card)) return BH_SD_ERR_NOT_INITIALIZED;
    if (blk->card->block_size != BH_SD_BLOCK_SIZE) return BH_SD_ERR_UNSUPPORTED;
    if (blk->card->capacity_blocks == 0U) return BH_SD_ERR_BAD_METADATA;
    if (blk->card->capacity_blocks > (UINT64_MAX / blk->card->block_size)) {
        return BH_SD_ERR_OVERFLOW;
    }
    blk->generation++;
    blk->attached = true;
    blk->last_error = BH_SD_OK;
    fill_device_fields(blk);
    if (blk->card->write_protected) blk->dev.read_only = true;
    return BH_SD_OK;
}

uint64_t bh_sd_block_capacity_blocks(const bh_sd_block_t *blk) {
    if (!blk) return 0U;
    return blk->dev.capacity_blocks;
}

uint64_t bh_sd_block_capacity_bytes(const bh_sd_block_t *blk) {
    if (!blk || blk->dev.block_size == 0U) return 0U;
    if (blk->dev.capacity_blocks > (UINT64_MAX / blk->dev.block_size)) return 0U;
    return blk->dev.capacity_blocks * (uint64_t)blk->dev.block_size;
}

#else /* !BH_STORAGE_ENABLE_SD */

void bh_sd_block_config_default(bh_sd_block_config_t *cfg) {
    if (cfg) memset(cfg, 0, sizeof(*cfg));
}
bh_sd_status_t bh_sd_block_init(bh_sd_block_t *blk,
                                bh_sd_card_t *card,
                                const bh_sd_block_config_t *config) {
    (void)blk; (void)card; (void)config; return BH_SD_ERR_DISABLED;
}
bh_block_device_t *bh_sd_block_device(bh_sd_block_t *blk) {
    (void)blk; return NULL;
}
void bh_sd_block_notify_remove(bh_sd_block_t *blk) { (void)blk; }
bh_sd_status_t bh_sd_block_notify_insert(bh_sd_block_t *blk) {
    (void)blk; return BH_SD_ERR_DISABLED;
}
uint64_t bh_sd_block_capacity_blocks(const bh_sd_block_t *blk) {
    (void)blk; return 0U;
}
uint64_t bh_sd_block_capacity_bytes(const bh_sd_block_t *blk) {
    (void)blk; return 0U;
}

#endif /* BH_STORAGE_ENABLE_SD */
