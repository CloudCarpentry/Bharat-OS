/* SPDX-License-Identifier: MIT */
#ifndef BHARATOS_NVME_BLOCK_DEVICE_H
#define BHARATOS_NVME_BLOCK_DEVICE_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <bharat/io/block.h>
#include <bharat/stacks/storage/block.h>
#include <bharat/stacks/storage/block_driver.h>
#include <bharat/stacks/storage/partition.h>
#include <bharat/stacks/storage/volume.h>
#include "nvme_protocol.h"
#include "nvme_namespace.h"
#include "nvme_queue.h"
#include "nvme_block.h"
#include "nvme_sim.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct nvme_block_adapter_ctx {
    nvme_sim_controller_t *sim;
    nvme_queue_t *queue;
    nvme_block_geometry_t geo;
    uint64_t dma_base;
    void *dma_host;
    uint32_t dma_length;
    uint32_t page_size;
    uint64_t generation;
    bool removed;
    uint32_t outstanding;
    bh_block_device_t bh_dev;
    block_device_t blk_dev;

    /* Block driver op state (bounded, fixed capacity). */
    io_request_t blk_pending[64];
    bool blk_pending_active[64];
    io_completion_t blk_completions[64];
    uint32_t blk_comp_head;
    uint32_t blk_comp_tail;
    uint32_t blk_comp_count;
} nvme_block_adapter_ctx_t;

typedef struct nvme_block_adapter_config {
    nvme_sim_controller_t *sim;
    nvme_queue_t *queue;
    const nvme_block_geometry_t *geometry;
    uint64_t dma_base;
    void *dma_host;
    uint32_t dma_length;
    uint32_t page_size;
    uint64_t generation;
} nvme_block_adapter_config_t;

io_status_t nvme_block_adapter_init(nvme_block_adapter_ctx_t *ctx,
                                    const nvme_block_adapter_config_t *cfg);

void nvme_block_adapter_remove(nvme_block_adapter_ctx_t *ctx);
void nvme_block_adapter_reset(nvme_block_adapter_ctx_t *ctx);

bh_block_device_t *nvme_block_adapter_bh_device(nvme_block_adapter_ctx_t *ctx);
block_device_t *nvme_block_adapter_block_device(nvme_block_adapter_ctx_t *ctx);

/* Synchronous bounded operations for partition/volume/FAT32 consumers. */
bh_partition_status_t nvme_adapter_bh_read(void *ctx, uint64_t lba, uint32_t count, void *buf);
bh_partition_status_t nvme_adapter_bh_write(void *ctx, uint64_t lba, uint32_t count, const void *buf);
bh_partition_status_t nvme_adapter_bh_flush(void *ctx);

/* Block I/O driver ops callbacks for the block cache. */
io_status_t nvme_adapter_open_channel(void *driver_ctx, const io_channel_config_t *config, void **out_channel);
io_status_t nvme_adapter_close_channel(void *channel);
io_status_t nvme_adapter_submit(void *channel, const io_request_t *request);
io_status_t nvme_adapter_submit_batch(void *channel, const io_request_t *requests, uint32_t request_count, uint32_t *accepted_count);
io_status_t nvme_adapter_poll_completions(void *channel, io_completion_t *completions, uint32_t capacity, uint32_t *completion_count);
io_status_t nvme_adapter_cancel(void *channel, io_request_id_t request_id);
io_status_t nvme_adapter_flush_driver(void *channel, io_request_id_t request_id);
io_status_t nvme_adapter_reset_driver(void *driver_ctx);

#ifdef __cplusplus
}
#endif

#endif /* BHARATOS_NVME_BLOCK_DEVICE_H */