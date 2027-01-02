// SPDX-License-Identifier: MIT
#ifndef BHARAT_DRIVER_USB_MSC_BLOCK_H
#define BHARAT_DRIVER_USB_MSC_BLOCK_H

/*
 * Bounded USB mass-storage block adapter (WP4).
 *
 * Adapts the production BOT/SCSI stack to the existing Bharat-OS
 * block_driver_ops_t contract without changing the block layer, cache or
 * filesystem architecture. The adapter is caller-owned and never registers
 * itself or any synthetic device in the global block registry.
 *
 * Writes are disabled by default (allow_writes = false). Capacity, geometry
 * and read-only state come from SCSI INQUIRY / READ CAPACITY / MODE SENSE.
 */

#include <bharat/stacks/storage/block_driver.h>
#include "usb_msc_bot.h"
#include "usb_msc_scsi.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BH_USB_MSC_BLOCK_MAX_SEGMENTS 8u

typedef struct {
    uint32_t block_size;
    uint64_t block_count;
    uint64_t capacity_bytes;
    bool read_only;
    bool write_protected;
    bool removable;
    uint8_t device_type;
    uint8_t max_lun;
    char vendor[9];
    char product[17];
    char revision[5];
} bh_usb_msc_geometry_t;

typedef struct {
    bh_usb_msc_bot_t *bot;
    uint8_t lun;
    io_device_id_t device_id;
    uint8_t *scratch;     /* caller-owned bounce buffer */
    size_t scratch_size;
    uint32_t max_transfer_bytes; /* 0 selects min(scratch_size, limit) */
    bool allow_writes;           /* false by default */
} bh_usb_msc_block_config_t;

typedef struct {
    bh_usb_msc_bot_t *bot;
    uint8_t lun;
    io_device_id_t device_id;
    uint8_t *scratch;
    size_t scratch_size;
    uint32_t max_transfer_bytes;
    uint32_t chunk_blocks_max;
    bool allow_writes;
    bh_usb_msc_geometry_t geometry;
    uint64_t generation;
    bool attached;
    bool channel_open;
    bool request_active;
    bool completion_pending;
    io_request_t active_request;
    io_completion_t completion;
    uint32_t blocks_done;
    uint32_t active_chunk_blocks;
    uint8_t active_chunk_kind; /* 0 none, 1 data, 2 flush */
    uint64_t active_generation;
    uint64_t stale_completions;
    uint64_t timeouts;
    uint64_t io_errors;
    uint64_t completed_requests;
} bh_usb_msc_block_adapter_t;

/*
 * Probe the device (INQUIRY, TEST UNIT READY, READ CAPACITY, MODE SENSE),
 * validate caller scratch/limits, and mark the adapter attached.
 * Requires synchronous BOT completions; returns STATUS_IN_PROGRESS if the
 * transport defers a probe command.
 */
bh_usb_msc_status_t bh_usb_msc_block_attach(bh_usb_msc_block_adapter_t *adapter,
                                            const bh_usb_msc_block_config_t *config,
                                            bh_usb_msc_geometry_t *out_geometry);

/* Safe detach: fails any active request and invalidates the old generation. */
void bh_usb_msc_block_detach(bh_usb_msc_block_adapter_t *adapter);

const bh_usb_msc_geometry_t *bh_usb_msc_block_geometry(
    const bh_usb_msc_block_adapter_t *adapter);
uint64_t bh_usb_msc_block_generation(const bh_usb_msc_block_adapter_t *adapter);

/*
 * Route an asynchronous BOT completion into the adapter. Completions for a
 * detached or previous-generation request are rejected as stale.
 */
bh_usb_msc_status_t bh_usb_msc_block_on_bot_completion(
    bh_usb_msc_block_adapter_t *adapter, const bh_usb_msc_completion_t *comp);

/* Advance BOT deadlines for an active asynchronous request. */
bh_usb_msc_status_t bh_usb_msc_block_tick(bh_usb_msc_block_adapter_t *adapter,
                                          uint64_t now_ns);

bh_usb_msc_status_t bh_usb_msc_block_submit(bh_usb_msc_block_adapter_t *adapter,
                                            const io_request_t *request);
bh_usb_msc_status_t bh_usb_msc_block_poll(bh_usb_msc_block_adapter_t *adapter,
                                          io_completion_t *completions,
                                          uint32_t capacity,
                                          uint32_t *completion_count);
bh_usb_msc_status_t bh_usb_msc_block_cancel(bh_usb_msc_block_adapter_t *adapter,
                                            io_request_id_t request_id);

/* block_driver_ops_t table backed by a caller-owned adapter (`driver_ctx`). */
const block_driver_ops_t *bh_usb_msc_block_driver_ops(void);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_DRIVER_USB_MSC_BLOCK_H */
