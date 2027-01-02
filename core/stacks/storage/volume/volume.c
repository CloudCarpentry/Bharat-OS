#include "bharat/stacks/storage/volume.h"

#include <lib/base/string.h>

bh_partition_status_t bh_volume_init(bh_volume_t *vol,
                                     bh_block_device_t *parent,
                                     uint64_t start_lba,
                                     uint64_t block_count,
                                     bool read_only) {
    if (!vol || !parent) return BH_PARTITION_ERR_INVALID_ARGUMENT;
    if (parent->removed) return BH_PARTITION_ERR_DEVICE_REMOVED;
    if (parent->block_size == 0U) return BH_PARTITION_ERR_BAD_SIZE;
    if (block_count == 0U) return BH_PARTITION_ERR_BAD_SIZE;
    /* overflow check */
    if (start_lba > parent->capacity_blocks) return BH_PARTITION_ERR_OUT_OF_RANGE;
    if (block_count > parent->capacity_blocks - start_lba) return BH_PARTITION_ERR_OUT_OF_RANGE;
    /* if start+count overflow */
    if (start_lba > UINT64_MAX - block_count) return BH_PARTITION_ERR_OVERFLOW;

    memset(vol, 0, sizeof(*vol));
    vol->parent = parent;
    vol->parent_generation = parent->generation;
    vol->start_lba = start_lba;
    vol->block_count = block_count;
    vol->block_size = parent->block_size;
    vol->read_only = read_only || parent->read_only;
    vol->alive = true;
    vol->initialized = true;
    return BH_PARTITION_OK;
}

void bh_volume_invalidate(bh_volume_t *vol) {
    if (!vol) return;
    vol->alive = false;
    vol->parent = NULL;
}

bool bh_volume_is_valid(const bh_volume_t *vol) {
    if (!vol || !vol->initialized || !vol->alive) return false;
    if (!vol->parent) return false;
    if (vol->parent->removed) return false;
    if (vol->parent->generation != vol->parent_generation) return false;
    return true;
}

uint64_t bh_volume_capacity_blocks(const bh_volume_t *vol) {
    if (!vol) return 0U;
    return vol->block_count;
}

uint64_t bh_volume_capacity_bytes(const bh_volume_t *vol) {
    if (!vol) return 0U;
    return vol->block_count * (uint64_t)vol->block_size;
}

uint32_t bh_volume_block_size(const bh_volume_t *vol) {
    if (!vol) return 0U;
    return vol->block_size;
}

bh_partition_status_t bh_volume_check_range(const bh_volume_t *vol,
                                           uint64_t rel_lba,
                                           uint32_t count) {
    if (!vol) return BH_PARTITION_ERR_INVALID_ARGUMENT;
    if (!bh_volume_is_valid(vol)) return BH_PARTITION_ERR_DEVICE_REMOVED;
    if (count == 0U) return BH_PARTITION_ERR_INVALID_ARGUMENT;
    if (rel_lba >= vol->block_count) return BH_PARTITION_ERR_OUT_OF_RANGE;
    if ((uint64_t)count > vol->block_count - rel_lba) return BH_PARTITION_ERR_OUT_OF_RANGE;
    if (rel_lba > UINT64_MAX - count) return BH_PARTITION_ERR_OVERFLOW;
    return BH_PARTITION_OK;
}

bh_partition_status_t bh_volume_read(bh_volume_t *vol,
                                    uint64_t rel_lba,
                                    uint32_t count,
                                    void *buf) {
    if (!buf) return BH_PARTITION_ERR_INVALID_ARGUMENT;
    bh_partition_status_t st = bh_volume_check_range(vol, rel_lba, count);
    if (st != BH_PARTITION_OK) return st;
    /* translate */
    if (rel_lba > UINT64_MAX - vol->start_lba) return BH_PARTITION_ERR_OVERFLOW;
    uint64_t parent_lba = vol->start_lba + rel_lba;
    if (parent_lba > vol->parent->capacity_blocks) return BH_PARTITION_ERR_OUT_OF_RANGE;
    if (count > vol->parent->capacity_blocks - parent_lba) return BH_PARTITION_ERR_OUT_OF_RANGE;
    return vol->parent->read_blocks(vol->parent->ctx, parent_lba, count, buf);
}

bh_partition_status_t bh_volume_write(bh_volume_t *vol,
                                     uint64_t rel_lba,
                                     uint32_t count,
                                     const void *buf) {
    if (!buf) return BH_PARTITION_ERR_INVALID_ARGUMENT;
    if (!bh_volume_is_valid(vol)) return BH_PARTITION_ERR_DEVICE_REMOVED;
    if (vol->read_only) return BH_PARTITION_ERR_READ_ONLY;
    if (vol->parent->read_only) return BH_PARTITION_ERR_READ_ONLY;
    bh_partition_status_t st = bh_volume_check_range(vol, rel_lba, count);
    if (st != BH_PARTITION_OK) return st;
    if (rel_lba > UINT64_MAX - vol->start_lba) return BH_PARTITION_ERR_OVERFLOW;
    uint64_t parent_lba = vol->start_lba + rel_lba;
    if (parent_lba > vol->parent->capacity_blocks) return BH_PARTITION_ERR_OUT_OF_RANGE;
    if (count > vol->parent->capacity_blocks - parent_lba) return BH_PARTITION_ERR_OUT_OF_RANGE;
    if (!vol->parent->write_blocks) return BH_PARTITION_ERR_UNSUPPORTED;
    return vol->parent->write_blocks(vol->parent->ctx, parent_lba, count, buf);
}

bh_partition_status_t bh_volume_flush(bh_volume_t *vol) {
    if (!bh_volume_is_valid(vol)) return BH_PARTITION_ERR_DEVICE_REMOVED;
    if (!vol->parent->flush) return BH_PARTITION_ERR_UNSUPPORTED;
    return vol->parent->flush(vol->parent->ctx);
}

bh_partition_status_t bh_volume_from_partition(bh_volume_t *vol,
                                              bh_block_device_t *parent,
                                              const bh_partition_t *part,
                                              bool read_only) {
    if (!vol || !parent || !part) return BH_PARTITION_ERR_INVALID_ARGUMENT;
    return bh_volume_init(vol, parent, part->start_lba, part->sector_count, read_only || part->read_only);
}
