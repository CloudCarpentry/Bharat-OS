#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <bharat/stacks/storage/block.h>
#include <bharat/stacks/storage/block_driver.h>
#include "virtio_blk_queue.h"

/*
 * virtio_blk.c
 *
 * VirtIO block device driver wired to the split virtqueue engine in
 * virtio_blk_queue.c. Never invents disk capacity when no device is attached.
 */

static bh_virtio_blk_t g_virtio_hw;
static bh_virtio_blk_place_t g_virtio_place;
static bool g_has_place = false;
static bool g_channel_open = false;
static block_device_t g_virtio_blk_dev;
static bool g_registered = false;

/* Unfinished raw SG helper without channel context must return unsupported. */
int virtio_blk_submit_request(void *sg_list, uint32_t num_sgs) {
    (void)sg_list;
    (void)num_sgs;
    return -5; /* -K_ERR_UNSUPPORTED */
}

static io_status_t virtio_blk_drv_probe(void *driver_ctx) {
    (void)driver_ctx;
    if (!g_has_place) {
        return IO_STATUS_NOT_SUPPORTED;
    }
    io_status_t st = bh_virtio_blk_probe(&g_virtio_hw, &g_virtio_place, g_virtio_blk_dev.id);
    if (st == IO_STATUS_OK) {
        bh_virtio_blk_get_caps(&g_virtio_hw, &g_virtio_blk_dev.caps);
        g_virtio_blk_dev.state = IO_DEV_STATE_READY;
    } else {
        bh_virtio_blk_get_caps(NULL, &g_virtio_blk_dev.caps);
        g_virtio_blk_dev.state = IO_DEV_STATE_ERROR;
    }
    return st;
}

static io_status_t virtio_blk_drv_start(void *driver_ctx) {
    (void)driver_ctx;
    if (!g_has_place) {
        return IO_STATUS_NOT_SUPPORTED;
    }
    return bh_virtio_blk_start(&g_virtio_hw);
}

static io_status_t virtio_blk_drv_stop(void *driver_ctx) {
    (void)driver_ctx;
    if (!g_has_place) {
        return IO_STATUS_NOT_SUPPORTED;
    }
    return bh_virtio_blk_stop(&g_virtio_hw);
}

static io_status_t virtio_blk_drv_get_caps(void *driver_ctx, io_device_caps_t *out_caps) {
    (void)driver_ctx;
    if (!out_caps) {
        return IO_STATUS_INVALID_ARGUMENT;
    }
    if (!g_has_place || !g_virtio_hw.initialized) {
        /* Report zero capacity when no hardware/transport is discovered. */
        return bh_virtio_blk_get_caps(NULL, out_caps);
    }
    return bh_virtio_blk_get_caps(&g_virtio_hw, out_caps);
}

static io_status_t virtio_blk_drv_open_channel(void *driver_ctx,
                                               const io_channel_config_t *config,
                                               void **out_channel) {
    (void)driver_ctx;
    (void)config;
    if (!out_channel) {
        return IO_STATUS_INVALID_ARGUMENT;
    }
    if (!g_has_place || !g_virtio_hw.initialized) {
        return IO_STATUS_NOT_SUPPORTED;
    }
    if (g_channel_open) {
        return IO_STATUS_QUEUE_FULL;
    }
    if (!g_virtio_hw.started) {
        io_status_t st = bh_virtio_blk_start(&g_virtio_hw);
        if (st != IO_STATUS_OK) {
            return st;
        }
    }
    g_channel_open = true;
    *out_channel = &g_virtio_hw;
    return IO_STATUS_OK;
}

static io_status_t virtio_blk_drv_close_channel(void *channel) {
    if (channel != &g_virtio_hw || !g_channel_open) {
        return IO_STATUS_INVALID_ARGUMENT;
    }
    g_channel_open = false;
    return IO_STATUS_OK;
}

static io_status_t virtio_blk_drv_submit(void *channel, const io_request_t *request) {
    if (channel != &g_virtio_hw || !g_has_place) {
        return IO_STATUS_NOT_SUPPORTED;
    }
    return bh_virtio_blk_submit(&g_virtio_hw, request);
}

static io_status_t virtio_blk_drv_poll(void *channel,
                                       io_completion_t *completions,
                                       uint32_t capacity,
                                       uint32_t *completion_count) {
    if (channel != &g_virtio_hw || !g_has_place) {
        return IO_STATUS_NOT_SUPPORTED;
    }
    return bh_virtio_blk_poll_completions(&g_virtio_hw, completions, capacity, completion_count);
}

static io_status_t virtio_blk_drv_flush(void *channel, io_request_id_t request_id) {
    if (channel != &g_virtio_hw || !g_has_place) {
        return IO_STATUS_NOT_SUPPORTED;
    }
    return bh_virtio_blk_flush(&g_virtio_hw, request_id);
}

static io_status_t virtio_blk_drv_reset(void *driver_ctx) {
    (void)driver_ctx;
    if (!g_has_place) {
        return IO_STATUS_NOT_SUPPORTED;
    }
    g_channel_open = false;
    return bh_virtio_blk_reset(&g_virtio_hw);
}

static const block_driver_ops_t g_virtio_blk_ops = {
    .probe = virtio_blk_drv_probe,
    .start = virtio_blk_drv_start,
    .stop = virtio_blk_drv_stop,
    .get_caps = virtio_blk_drv_get_caps,
    .open_channel = virtio_blk_drv_open_channel,
    .close_channel = virtio_blk_drv_close_channel,
    .submit = virtio_blk_drv_submit,
    .submit_batch = NULL,
    .poll_completions = virtio_blk_drv_poll,
    .cancel = NULL,
    .flush = virtio_blk_drv_flush,
    .discard = NULL,
    .reset = virtio_blk_drv_reset
};

void virtio_blk_init(void) {
    if (g_registered) {
        return;
    }

    g_virtio_blk_dev.id = 101U;
    g_virtio_blk_dev.name = "virtio-blk0";
    g_virtio_blk_dev.ops = &g_virtio_blk_ops;
    g_virtio_blk_dev.driver_context = NULL;
    bh_virtio_blk_get_caps(NULL, &g_virtio_blk_dev.caps);
    g_virtio_blk_dev.state = IO_DEV_STATE_UNINITIALIZED;
    g_virtio_blk_dev.role = IO_DEVICE_ROLE_DATA;

    block_driver_register(&g_virtio_blk_ops);
    block_device_register(&g_virtio_blk_dev);
    g_registered = true;
}

io_status_t virtio_blk_attach_device(const bh_virtio_blk_place_t *place) {
    if (!place) {
        return IO_STATUS_INVALID_ARGUMENT;
    }
    virtio_blk_init();
    g_virtio_place = *place;
    g_has_place = true;
    g_channel_open = false;

    io_status_t st = virtio_blk_drv_probe(NULL);
    if (st != IO_STATUS_OK) {
        g_has_place = false;
        return st;
    }
    return IO_STATUS_OK;
}

void virtio_blk_detach_device(void) {
    g_has_place = false;
    g_channel_open = false;
    g_virtio_hw.initialized = false;
    g_virtio_hw.started = false;
    g_virtio_hw.broken = false;
    bh_virtio_blk_get_caps(NULL, &g_virtio_blk_dev.caps);
    g_virtio_blk_dev.state = IO_DEV_STATE_UNINITIALIZED;
}
