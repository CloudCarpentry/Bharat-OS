#include "bharat/stacks/storage/fs/virt_nor.h"
#include "lib/base/string.h"

#if defined(__STDC_HOSTED__) && __STDC_HOSTED__
#include <stdlib.h>
#else
#include "slab.h"
#endif
#include "bharat/stacks/storage/fs/flash.h"

/* ---- Internal helpers ---- */

static const flash_geometry_t *virt_nor_geometry(void *ctx) {
    virt_nor_t *nor = (virt_nor_t *)ctx;
    return &nor->geo;
}

static flash_result_t virt_nor_read(void *ctx, uint32_t offset, void *buf, size_t size) {
    virt_nor_t *nor = (virt_nor_t *)ctx;
    if (!nor || !buf) return FLASH_ERR_INVALID_ARG;
    if (nor->power_lost) return FLASH_ERR_POWER_LOSS;

    /* Check for failed block */
    if (nor->config.failed_block != UINT32_MAX) {
        uint32_t failed_block_start = nor->config.failed_block;
        uint32_t failed_block_end = failed_block_start + nor->config.block_size;
        if (offset < failed_block_end && offset + size > failed_block_start) {
            return FLASH_ERR_IO;
        }
    }

    memcpy(buf, nor->data + offset, size);
    nor->read_count++;
    nor->op_counter++;
    return FLASH_OK;
}

static flash_result_t virt_nor_program(void *ctx, uint32_t offset, const void *buf, size_t size) {
    virt_nor_t *nor = (virt_nor_t *)ctx;
    if (!nor || !buf) return FLASH_ERR_INVALID_ARG;
    if (nor->power_lost) return FLASH_ERR_POWER_LOSS;

    /* Check for failed block */
    if (nor->config.failed_block != UINT32_MAX) {
        uint32_t failed_block_start = nor->config.failed_block;
        uint32_t failed_block_end = failed_block_start + nor->config.block_size;
        if (offset < failed_block_end && offset + size > failed_block_start) {
            return FLASH_ERR_IO;
        }
    }

    /* Check for worn block */
    if (nor->config.worn_block != UINT32_MAX) {
        uint32_t worn_block_start = nor->config.worn_block;
        uint32_t worn_block_end = worn_block_start + nor->config.block_size;
        if (offset < worn_block_end && offset + size > worn_block_start) {
            return FLASH_ERR_WORN_BLOCK;
        }
    }

    /* Simulate program failure */
    if (nor->config.fail_program || nor->program_failed) {
        nor->program_count++;
        nor->op_counter++;
        /* Check power loss timing */
        if (nor->power_loss_threshold > 0 && nor->op_counter >= nor->power_loss_threshold) {
            nor->power_lost = true;
            return FLASH_ERR_POWER_LOSS;
        }
        return FLASH_ERR_PROGRAM_FAIL;
    }

    /* NOR flash semantics: can only change 1->0, never 0->1 */
    const uint8_t *src = (const uint8_t *)buf;
    for (size_t i = 0; i < size; i++) {
        uint8_t old_val = nor->data[offset + i];
        uint8_t new_val = old_val & src[i];  /* AND: only 1->0 allowed */
        nor->data[offset + i] = new_val;
    }

    nor->program_count++;
    nor->op_counter++;

    /* Check power loss timing */
    if (nor->power_loss_threshold > 0 && nor->op_counter >= nor->power_loss_threshold) {
        nor->power_lost = true;
        return FLASH_ERR_POWER_LOSS;
    }

    return FLASH_OK;
}

static flash_result_t virt_nor_erase(void *ctx, uint32_t block_offset) {
    virt_nor_t *nor = (virt_nor_t *)ctx;
    if (!nor) return FLASH_ERR_INVALID_ARG;
    if (nor->power_lost) return FLASH_ERR_POWER_LOSS;

    /* Check for failed block */
    if (nor->config.failed_block != UINT32_MAX && block_offset == nor->config.failed_block) {
        return FLASH_ERR_IO;
    }

    /* Check for worn block */
    if (nor->config.worn_block != UINT32_MAX && block_offset == nor->config.worn_block) {
        /* Check erase cycles */
        uint32_t block_idx = block_offset / nor->config.block_size;
        if (nor->erase_cycles[block_idx] >= nor->config.max_erase_cycles && nor->config.max_erase_cycles > 0) {
            return FLASH_ERR_WORN_BLOCK;
        }
    }

    /* Simulate erase failure */
    if (nor->config.fail_erase || nor->erase_failed) {
        nor->erase_count++;
        nor->op_counter++;
        if (nor->power_loss_threshold > 0 && nor->op_counter >= nor->power_loss_threshold) {
            nor->power_lost = true;
            return FLASH_ERR_POWER_LOSS;
        }
        return FLASH_ERR_ERASE_FAIL;
    }

    /* Check erase cycles for worn block */
    uint32_t block_idx = block_offset / nor->config.block_size;
    if (nor->config.max_erase_cycles > 0) {
        if (nor->erase_cycles[block_idx] >= nor->config.max_erase_cycles) {
            return FLASH_ERR_WORN_BLOCK;
        }
    }

    /* Erase: set all bits to 1 (0xFF) */
    memset(nor->data + block_offset, 0xFF, nor->config.block_size);

    /* Update erase cycle count */
    nor->erase_cycles[block_idx]++;

    nor->erase_count++;
    nor->op_counter++;

    /* Check power loss timing */
    if (nor->power_loss_threshold > 0 && nor->op_counter >= nor->power_loss_threshold) {
        nor->power_lost = true;
        return FLASH_ERR_POWER_LOSS;
    }

    return FLASH_OK;
}

static flash_result_t virt_nor_sync(void *ctx) {
    virt_nor_t *nor = (virt_nor_t *)ctx;
    if (!nor) return FLASH_ERR_INVALID_ARG;
    if (nor->power_lost) return FLASH_ERR_POWER_LOSS;
    nor->sync_count++;
    nor->op_counter++;
    return FLASH_OK;
}

static void virt_nor_power_loss_fn(void *ctx) {
    virt_nor_t *nor = (virt_nor_t *)ctx;
    if (nor) {
        nor->power_lost = true;
    }
}

static void virt_nor_restart_fn(void *ctx) {
    virt_nor_t *nor = (virt_nor_t *)ctx;
    if (nor) {
        nor->power_lost = false;
        nor->restart_pending = false;
        nor->op_counter = 0;
    }
}

static uint32_t virt_nor_erase_cycles_used_fn(void *ctx, uint32_t block_offset) {
    virt_nor_t *nor = (virt_nor_t *)ctx;
    if (!nor) return 0;
    uint32_t block_idx = block_offset / nor->config.block_size;
    uint32_t num_blocks = nor->total_size / nor->config.block_size;
    if (block_idx >= num_blocks) return 0;
    return nor->erase_cycles[block_idx];
}

static const flash_ops_t virt_nor_ops = {
    .read = virt_nor_read,
    .program = virt_nor_program,
    .erase = virt_nor_erase,
    .sync = virt_nor_sync,
    .geometry = virt_nor_geometry,
    .power_loss = virt_nor_power_loss_fn,
    .restart = virt_nor_restart_fn,
    .erase_cycles_used = virt_nor_erase_cycles_used_fn
};

/* ---- Public API ---- */

flash_result_t virt_nor_init(virt_nor_t *nor, const virt_nor_config_t *config) {
    if (!nor || !config) return FLASH_ERR_INVALID_ARG;

    memset(nor, 0, sizeof(*nor));
    nor->config = *config;

    /* Set up geometry */
    nor->geo.total_size = config->total_size;
    nor->geo.sector_size = config->sector_size;
    nor->geo.block_size = config->block_size;
    nor->geo.program_size = config->program_size;
    nor->geo.read_size = config->read_size;
    nor->geo.erase_cycles = config->max_erase_cycles;

    /* Validate geometry */
    flash_result_t res = flash_validate_geometry(&nor->geo);
    if (res != FLASH_OK) return res;

    /* Allocate backing memory (erased state = 0xFF) */
#if defined(__STDC_HOSTED__) && __STDC_HOSTED__
    nor->data = (uint8_t *)malloc(config->total_size);
#else
    nor->data = (uint8_t *)kmalloc(config->total_size);
#endif
    if (!nor->data) return FLASH_ERR_NO_SPACE;
    memset(nor->data, 0xFF, config->total_size);

    nor->total_size = config->total_size;

    /* Allocate erase cycle tracking */
    uint32_t num_blocks = config->total_size / config->block_size;
#if defined(__STDC_HOSTED__) && __STDC_HOSTED__
    nor->erase_cycles = (uint32_t *)calloc(num_blocks, sizeof(uint32_t));
#else
    nor->erase_cycles = (uint32_t *)kmalloc(num_blocks * sizeof(uint32_t));
    if (nor->erase_cycles) memset(nor->erase_cycles, 0, num_blocks * sizeof(uint32_t));
#endif
    if (!nor->erase_cycles) {
#if defined(__STDC_HOSTED__) && __STDC_HOSTED__
        free(nor->data);
#else
        kfree(nor->data);
#endif
        nor->data = NULL;
        return FLASH_ERR_NO_SPACE;
    }

    /* Initialize fault injection state */
    nor->power_lost = false;
    nor->op_counter = 0;
    nor->power_loss_threshold = config->power_loss_at;
    nor->restart_pending = false;
    nor->program_failed = config->fail_program;
    nor->erase_failed = config->fail_erase;

    /* Default: no worn/failed blocks */
    if (config->worn_block == UINT32_MAX) {
        nor->config.worn_block = UINT32_MAX;
    }
    if (config->failed_block == UINT32_MAX) {
        nor->config.failed_block = UINT32_MAX;
    }

    return FLASH_OK;
}

void virt_nor_destroy(virt_nor_t *nor) {
    if (!nor) return;
#if defined(__STDC_HOSTED__) && __STDC_HOSTED__
    free(nor->data);
    free(nor->erase_cycles);
#else
    kfree(nor->data);
    kfree(nor->erase_cycles);
#endif
    nor->data = NULL;
    nor->erase_cycles = NULL;
}

flash_result_t virt_nor_get_dev(virt_nor_t *nor, flash_dev_t *dev) {
    if (!nor || !dev) return FLASH_ERR_INVALID_ARG;
    flash_result_t res = flash_dev_init(dev, nor, &virt_nor_ops);
    if (res != FLASH_OK) return res;
    dev->geo = nor->geo;
    return FLASH_OK;
}

void virt_nor_power_loss(virt_nor_t *nor) {
    if (nor) {
        nor->power_lost = true;
    }
}

void virt_nor_restart(virt_nor_t *nor) {
    if (nor) {
        nor->power_lost = false;
        nor->restart_pending = false;
        nor->op_counter = 0;
    }
}

void virt_nor_reset(virt_nor_t *nor) {
    if (!nor || !nor->data) return;
    memset(nor->data, 0xFF, nor->total_size);
    uint32_t num_blocks = nor->total_size / nor->config.block_size;
    memset(nor->erase_cycles, 0, num_blocks * sizeof(uint32_t));
    nor->read_count = 0;
    nor->program_count = 0;
    nor->erase_count = 0;
    nor->sync_count = 0;
    nor->power_lost = false;
    nor->op_counter = 0;
    nor->restart_pending = false;
    nor->program_failed = nor->config.fail_program;
    nor->erase_failed = nor->config.fail_erase;
}

uint64_t virt_nor_read_count(const virt_nor_t *nor) {
    return nor ? nor->read_count : 0;
}

uint64_t virt_nor_program_count(const virt_nor_t *nor) {
    return nor ? nor->program_count : 0;
}

uint64_t virt_nor_erase_count(const virt_nor_t *nor) {
    return nor ? nor->erase_count : 0;
}

uint64_t virt_nor_sync_count(const virt_nor_t *nor) {
    return nor ? nor->sync_count : 0;
}

uint32_t virt_nor_erase_cycles(const virt_nor_t *nor, uint32_t block_offset) {
    if (!nor || !nor->erase_cycles) return 0;
    uint32_t block_idx = block_offset / nor->config.block_size;
    uint32_t num_blocks = nor->total_size / nor->config.block_size;
    if (block_idx >= num_blocks) return 0;
    return nor->erase_cycles[block_idx];
}

void virt_nor_set_fail_program(virt_nor_t *nor, bool fail) {
    if (nor) {
        nor->program_failed = fail;
        nor->config.fail_program = fail;
    }
}

void virt_nor_set_fail_erase(virt_nor_t *nor, bool fail) {
    if (nor) {
        nor->erase_failed = fail;
        nor->config.fail_erase = fail;
    }
}

void virt_nor_set_worn_block(virt_nor_t *nor, uint32_t block_offset) {
    if (nor) nor->config.worn_block = block_offset;
}

void virt_nor_set_failed_block(virt_nor_t *nor, uint32_t block_offset) {
    if (nor) nor->config.failed_block = block_offset;
}

void virt_nor_set_power_loss_at(virt_nor_t *nor, uint32_t threshold) {
    if (nor) nor->power_loss_threshold = threshold;
}

bool virt_nor_power_was_lost(const virt_nor_t *nor) {
    return nor ? nor->power_lost : false;
}
