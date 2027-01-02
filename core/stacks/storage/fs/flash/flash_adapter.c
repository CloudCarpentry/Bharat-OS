#include "bharat/stacks/storage/fs/flash.h"
#include <string.h>

flash_result_t flash_dev_init(flash_dev_t *dev, void *ctx, const flash_ops_t *ops) {
    if (!dev || !ops || !ops->read || !ops->program || !ops->erase || !ops->sync || !ops->geometry) {
        return FLASH_ERR_INVALID_ARG;
    }

    dev->ctx = ctx;
    dev->ops = ops;
    dev->geo = *ops->geometry(ctx);
    dev->read_only = false;
    dev->mounted = false;

    return flash_validate_geometry(&dev->geo);
}

flash_result_t flash_validate_geometry(const flash_geometry_t *geo) {
    if (!geo) return FLASH_ERR_INVALID_ARG;
    if (geo->total_size == 0) return FLASH_ERR_INVALID_ARG;
    if (geo->sector_size == 0) return FLASH_ERR_INVALID_ARG;
    if (geo->block_size == 0) return FLASH_ERR_INVALID_ARG;
    if (geo->program_size == 0) return FLASH_ERR_INVALID_ARG;
    if (geo->read_size == 0) return FLASH_ERR_INVALID_ARG;
    if (geo->block_size > geo->total_size) return FLASH_ERR_INVALID_ARG;
    if (geo->total_size % geo->block_size != 0) return FLASH_ERR_INVALID_ARG;
    if (geo->sector_size > geo->block_size) return FLASH_ERR_INVALID_ARG;
    if (geo->program_size > geo->sector_size) return FLASH_ERR_INVALID_ARG;
    if (geo->read_size > geo->program_size) return FLASH_ERR_INVALID_ARG;
    if (geo->program_size % geo->read_size != 0) return FLASH_ERR_INVALID_ARG;
    if (geo->sector_size % geo->program_size != 0) return FLASH_ERR_INVALID_ARG;
    if (geo->block_size % geo->sector_size != 0) return FLASH_ERR_INVALID_ARG;
    return FLASH_OK;
}

bool flash_range_valid(const flash_dev_t *dev, uint32_t offset, size_t size) {
    if (!dev) return false;
    if (offset > dev->geo.total_size) return false;
    if (size > dev->geo.total_size - offset) return false;
    return true;
}

bool flash_program_aligned(const flash_dev_t *dev, uint32_t offset, size_t size) {
    if (!dev) return false;
    if (offset % dev->geo.program_size != 0) return false;
    if (size % dev->geo.program_size != 0) return false;
    return true;
}

bool flash_read_aligned(const flash_dev_t *dev, uint32_t offset, size_t size) {
    if (!dev) return false;
    if (offset % dev->geo.read_size != 0) return false;
    if (size % dev->geo.read_size != 0) return false;
    return true;
}

bool flash_block_aligned(const flash_dev_t *dev, uint32_t offset) {
    if (!dev) return false;
    return (offset % dev->geo.block_size == 0);
}

flash_result_t flash_read(flash_dev_t *dev, uint32_t offset, void *buf, size_t size) {
    if (!dev || !dev->ops || !buf) return FLASH_ERR_INVALID_ARG;
    if (size == 0) return FLASH_OK;
    if (!flash_range_valid(dev, offset, size)) return FLASH_ERR_OUT_OF_RANGE;
    if (!flash_read_aligned(dev, offset, size)) return FLASH_ERR_ALIGNMENT;
    return dev->ops->read(dev->ctx, offset, buf, size);
}

flash_result_t flash_program(flash_dev_t *dev, uint32_t offset, const void *buf, size_t size) {
    if (!dev || !dev->ops || !buf) return FLASH_ERR_INVALID_ARG;
    if (dev->read_only) return FLASH_ERR_READ_ONLY;
    if (size == 0) return FLASH_OK;
    if (!flash_range_valid(dev, offset, size)) return FLASH_ERR_OUT_OF_RANGE;
    if (!flash_program_aligned(dev, offset, size)) return FLASH_ERR_ALIGNMENT;
    return dev->ops->program(dev->ctx, offset, buf, size);
}

flash_result_t flash_erase(flash_dev_t *dev, uint32_t block_offset) {
    if (!dev || !dev->ops) return FLASH_ERR_INVALID_ARG;
    if (dev->read_only) return FLASH_ERR_READ_ONLY;
    if (!flash_block_aligned(dev, block_offset)) return FLASH_ERR_ALIGNMENT;
    if (!flash_range_valid(dev, block_offset, dev->geo.block_size)) return FLASH_ERR_OUT_OF_RANGE;
    return dev->ops->erase(dev->ctx, block_offset);
}

flash_result_t flash_sync(flash_dev_t *dev) {
    if (!dev || !dev->ops) return FLASH_ERR_INVALID_ARG;
    return dev->ops->sync(dev->ctx);
}

uint32_t flash_capacity(flash_dev_t *dev) {
    if (!dev) return 0;
    return dev->geo.total_size;
}
