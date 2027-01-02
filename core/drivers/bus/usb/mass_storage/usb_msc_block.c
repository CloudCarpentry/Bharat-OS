// SPDX-License-Identifier: MIT
#include <stdint.h>
#include "usb_msc_block.h"

static void zero_bytes(void *ptr, size_t len)
{
    uint8_t *p = (uint8_t *)ptr;
    for (size_t i = 0u; i < len; i++) {
        p[i] = 0u;
    }
}

static void copy_bytes(uint8_t *dst, const uint8_t *src, size_t len)
{
    for (size_t i = 0u; i < len; i++) {
        dst[i] = src[i];
    }
}

static uint64_t adapter_now(const bh_usb_msc_block_adapter_t *adapter)
{
    if (adapter->bot != NULL && adapter->bot->transport != NULL &&
        adapter->bot->transport->now_ns != NULL) {
        return adapter->bot->transport->now_ns(adapter->bot->transport_ctx);
    }
    return 0u;
}

static io_status_t map_msc_status(bh_usb_msc_status_t status)
{
    switch (status) {
    case BH_USB_MSC_STATUS_OK:
        return IO_STATUS_OK;
    case BH_USB_MSC_STATUS_IN_PROGRESS:
        return IO_STATUS_OK;
    case BH_USB_MSC_ERR_TIMEOUT:
        return IO_STATUS_TIMEOUT;
    case BH_USB_MSC_ERR_CANCELLED:
        return IO_STATUS_CANCELLED;
    case BH_USB_MSC_ERR_DISCONNECTED:
    case BH_USB_MSC_ERR_NO_DEVICE:
        return IO_STATUS_DEVICE_REMOVED;
    case BH_USB_MSC_ERR_WRITE_PROTECTED:
    case BH_USB_MSC_ERR_WRITE_DISABLED:
        return IO_STATUS_PERMISSION_DENIED;
    case BH_USB_MSC_ERR_UNSUPPORTED:
        return IO_STATUS_NOT_SUPPORTED;
    case BH_USB_MSC_ERR_NOT_READY:
    case BH_USB_MSC_ERR_MEDIUM_NOT_PRESENT:
        return IO_STATUS_NOT_READY;
    case BH_USB_MSC_ERR_INVALID_ARG:
    case BH_USB_MSC_ERR_RANGE:
        return IO_STATUS_INVALID_ARGUMENT;
    default:
        return IO_STATUS_IO_ERROR;
    }
}

static void adapter_complete(bh_usb_msc_block_adapter_t *adapter, io_status_t status,
                             uint32_t transferred_blocks)
{
    if (!adapter->request_active && !adapter->completion_pending) {
        return;
    }
    zero_bytes(&adapter->completion, sizeof(adapter->completion));
    adapter->completion.id = adapter->active_request.id;
    adapter->completion.device_id = adapter->active_request.device_id;
    adapter->completion.status = status;
    adapter->completion.transferred_blocks = transferred_blocks;
    adapter->completion.completion_time_ns = adapter_now(adapter);
    adapter->completion.completion_cookie = adapter->active_request.completion_cookie;
    adapter->completion_pending = true;
    adapter->request_active = false;
    adapter->active_chunk_kind = 0u;
    adapter->active_chunk_blocks = 0u;
    if (status == IO_STATUS_TIMEOUT) {
        adapter->timeouts++;
    } else if (status != IO_STATUS_OK && status != IO_STATUS_CANCELLED) {
        adapter->io_errors++;
    }
    adapter->completed_requests++;
}

static bool segment_layout_valid(const io_request_t *request, size_t total_bytes,
                                 uint32_t block_size)
{
    uint64_t sum = 0u;
    if (request->segments == NULL || request->segment_count == 0u ||
        request->segment_count > BH_USB_MSC_BLOCK_MAX_SEGMENTS) {
        return false;
    }
    for (uint16_t i = 0u; i < request->segment_count; i++) {
        const io_sg_entry_t *seg = &request->segments[i];
        if (seg->length == 0u || (seg->length % block_size) != 0u ||
            seg->phys_addr == 0u) {
            return false;
        }
        sum += (uint64_t)seg->length;
        if (sum > (uint64_t)((size_t)-1)) {
            return false;
        }
    }
    return sum == (uint64_t)total_bytes;
}

/* Gather segments into scratch for a write chunk. */
static void gather_segments(bh_usb_msc_block_adapter_t *adapter, size_t byte_offset,
                            size_t chunk_bytes)
{
    size_t dst_pos = 0u;
    size_t skip = byte_offset;
    for (uint16_t i = 0u; i < adapter->active_request.segment_count && dst_pos < chunk_bytes; i++) {
        const io_sg_entry_t *seg = &adapter->active_request.segments[i];
        const uint8_t *src = (const uint8_t *)(uintptr_t)seg->phys_addr;
        size_t len = (size_t)seg->length;
        if (skip >= len) {
            skip -= len;
            continue;
        }
        size_t offset_in_seg = skip;
        skip = 0u;
        size_t take = len - offset_in_seg;
        if (take > chunk_bytes - dst_pos) {
            take = chunk_bytes - dst_pos;
        }
        copy_bytes(adapter->scratch + dst_pos, src + offset_in_seg, take);
        dst_pos += take;
    }
}

static void scatter_chunk(bh_usb_msc_block_adapter_t *adapter, size_t byte_offset,
                          size_t chunk_bytes)
{
    size_t src_pos = 0u;
    size_t skip = byte_offset;
    for (uint16_t i = 0u; i < adapter->active_request.segment_count && src_pos < chunk_bytes; i++) {
        const io_sg_entry_t *seg = &adapter->active_request.segments[i];
        uint8_t *dst = (uint8_t *)(uintptr_t)seg->phys_addr;
        size_t len = (size_t)seg->length;
        if (skip >= len) {
            skip -= len;
            continue;
        }
        size_t offset_in_seg = skip;
        skip = 0u;
        size_t take = len - offset_in_seg;
        if (take > chunk_bytes - src_pos) {
            take = chunk_bytes - src_pos;
        }
        copy_bytes(dst + offset_in_seg, adapter->scratch + src_pos, take);
        src_pos += take;
    }
}

static bh_usb_msc_status_t block_process_active(bh_usb_msc_block_adapter_t *adapter)
{
    uint32_t guard = 0u;
    while (adapter->request_active && !adapter->completion_pending) {
        bh_usb_msc_status_t st;
        if (guard++ >= 256u) {
            adapter_complete(adapter, IO_STATUS_IO_ERROR, adapter->blocks_done);
            return BH_USB_MSC_ERR_PROTOCOL;
        }
        if (bh_usb_msc_bot_busy(adapter->bot)) {
            return BH_USB_MSC_STATUS_IN_PROGRESS;
        }
        if (adapter->active_request.opcode == IO_OP_FLUSH) {
            adapter->active_chunk_kind = 2u;
            adapter->active_chunk_blocks = 0u;
            st = bh_usb_msc_scsi_synchronize_cache(adapter->bot, adapter->lun, 0u, 0u);
            if (st == BH_USB_MSC_STATUS_IN_PROGRESS) {
                return st;
            }
            adapter_complete(adapter, map_msc_status(st), 0u);
            return BH_USB_MSC_STATUS_OK;
        }
        if (adapter->active_request.opcode != IO_OP_READ &&
            adapter->active_request.opcode != IO_OP_WRITE) {
            adapter_complete(adapter, IO_STATUS_NOT_SUPPORTED, adapter->blocks_done);
            return BH_USB_MSC_STATUS_OK;
        }
        uint32_t remaining = adapter->active_request.block_count - adapter->blocks_done;
        uint32_t chunk = (remaining > adapter->chunk_blocks_max) ?
                             adapter->chunk_blocks_max : remaining;
        uint64_t lba = adapter->active_request.lba + (uint64_t)adapter->blocks_done;
        size_t chunk_bytes = (size_t)chunk * (size_t)adapter->geometry.block_size;
        size_t byte_offset = (size_t)adapter->blocks_done * (size_t)adapter->geometry.block_size;
        adapter->active_chunk_kind = 1u;
        adapter->active_chunk_blocks = chunk;
        if (adapter->active_request.opcode == IO_OP_READ) {
            st = bh_usb_msc_scsi_read_blocks(adapter->bot, adapter->lun, lba, chunk,
                                             adapter->geometry.block_size,
                                             adapter->scratch, chunk_bytes);
            if (st == BH_USB_MSC_STATUS_IN_PROGRESS) {
                return st;
            }
            if (st != BH_USB_MSC_STATUS_OK) {
                adapter_complete(adapter, map_msc_status(st), adapter->blocks_done);
                return BH_USB_MSC_STATUS_OK;
            }
            scatter_chunk(adapter, byte_offset, chunk_bytes);
        } else {
            gather_segments(adapter, byte_offset, chunk_bytes);
            st = bh_usb_msc_scsi_write_blocks(adapter->bot, adapter->lun, lba, chunk,
                                              adapter->geometry.block_size,
                                              adapter->scratch, chunk_bytes);
            if (st == BH_USB_MSC_STATUS_IN_PROGRESS) {
                return st;
            }
            if (st != BH_USB_MSC_STATUS_OK) {
                adapter_complete(adapter, map_msc_status(st), adapter->blocks_done);
                return BH_USB_MSC_STATUS_OK;
            }
        }
        adapter->blocks_done += chunk;
        adapter->active_chunk_blocks = 0u;
        adapter->active_chunk_kind = 0u;
        if (adapter->blocks_done == adapter->active_request.block_count) {
            adapter_complete(adapter, IO_STATUS_OK, adapter->blocks_done);
            return BH_USB_MSC_STATUS_OK;
        }
    }
    return BH_USB_MSC_STATUS_OK;
}

bh_usb_msc_status_t bh_usb_msc_block_attach(bh_usb_msc_block_adapter_t *adapter,
                                            const bh_usb_msc_block_config_t *config,
                                            bh_usb_msc_geometry_t *out_geometry)
{
    bh_usb_msc_scsi_inquiry_t inquiry;
    bh_usb_msc_scsi_capacity_t capacity;
    bh_usb_msc_scsi_media_info_t media;
    bh_usb_msc_status_t st;
    uint32_t max_transfer;
    uint32_t chunk_blocks;
    if (adapter == NULL || config == NULL || config->bot == NULL ||
        config->scratch == NULL || config->scratch_size == 0u) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    if (adapter->attached) {
        return BH_USB_MSC_ERR_BAD_STATE;
    }
    if (bh_usb_msc_bot_busy(config->bot)) {
        return BH_USB_MSC_ERR_BAD_STATE;
    }
    if (bh_usb_msc_bot_state(config->bot) == BH_USB_MSC_BOT_DISCONNECTED) {
        st = bh_usb_msc_bot_on_reconnect(config->bot);
        if (st != BH_USB_MSC_STATUS_OK) {
            return st;
        }
    }
    if (config->lun > config->bot->config.max_lun) {
        return BH_USB_MSC_ERR_LUN_OUT_OF_RANGE;
    }

    st = bh_usb_msc_scsi_inquiry(config->bot, config->lun, &inquiry);
    if (st != BH_USB_MSC_STATUS_OK) {
        return st;
    }
    st = bh_usb_msc_scsi_test_unit_ready(config->bot, config->lun);
    if (st != BH_USB_MSC_STATUS_OK) {
        return st;
    }
    st = bh_usb_msc_scsi_read_capacity(config->bot, config->lun, &capacity);
    if (st != BH_USB_MSC_STATUS_OK) {
        return st;
    }
    st = bh_usb_msc_scsi_mode_sense(config->bot, config->lun, &media);
    if (st != BH_USB_MSC_STATUS_OK) {
        return st;
    }
    if (!bh_usb_msc_scsi_block_size_valid(capacity.block_length) ||
        capacity.block_count == 0u ||
        capacity.capacity_bytes != capacity.block_count * (uint64_t)capacity.block_length) {
        return BH_USB_MSC_ERR_PROTOCOL;
    }
    if (config->scratch_size < (size_t)capacity.block_length ||
        (config->scratch_size % (size_t)capacity.block_length) != 0u) {
        return BH_USB_MSC_ERR_NO_SPACE;
    }
    max_transfer = config->max_transfer_bytes;
    if (max_transfer == 0u) {
        max_transfer = (config->scratch_size > (size_t)BH_USB_MSC_MAX_TRANSFER_BYTES) ?
                           (uint32_t)BH_USB_MSC_MAX_TRANSFER_BYTES :
                           (uint32_t)config->scratch_size;
    }
    if (max_transfer < capacity.block_length ||
        max_transfer > BH_USB_MSC_MAX_TRANSFER_BYTES ||
        (max_transfer % capacity.block_length) != 0u) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    chunk_blocks = max_transfer / capacity.block_length;
    if ((size_t)chunk_blocks * (size_t)capacity.block_length > config->scratch_size) {
        chunk_blocks = (uint32_t)(config->scratch_size / (size_t)capacity.block_length);
    }
    if (chunk_blocks == 0u) {
        return BH_USB_MSC_ERR_NO_SPACE;
    }

    adapter->bot = config->bot;
    adapter->lun = config->lun;
    adapter->device_id = config->device_id;
    adapter->scratch = config->scratch;
    adapter->scratch_size = config->scratch_size;
    adapter->max_transfer_bytes = max_transfer;
    adapter->chunk_blocks_max = chunk_blocks;
    adapter->allow_writes = config->allow_writes;
    zero_bytes(&adapter->geometry, sizeof(adapter->geometry));
    adapter->geometry.block_size = capacity.block_length;
    adapter->geometry.block_count = capacity.block_count;
    adapter->geometry.capacity_bytes = capacity.capacity_bytes;
    adapter->geometry.write_protected = media.write_protected;
    adapter->geometry.read_only = (!config->allow_writes) || media.write_protected;
    adapter->geometry.removable = inquiry.removable;
    adapter->geometry.device_type = inquiry.device_type;
    adapter->geometry.max_lun = config->bot->config.max_lun;
    for (size_t i = 0u; i < sizeof(adapter->geometry.vendor); i++) {
        adapter->geometry.vendor[i] = inquiry.vendor[i];
    }
    for (size_t i = 0u; i < sizeof(adapter->geometry.product); i++) {
        adapter->geometry.product[i] = inquiry.product[i];
    }
    for (size_t i = 0u; i < sizeof(adapter->geometry.revision); i++) {
        adapter->geometry.revision[i] = inquiry.revision[i];
    }
    adapter->generation++;
    if (adapter->generation == 0u) {
        adapter->generation = 1u;
    }
    adapter->attached = true;
    adapter->channel_open = false;
    adapter->request_active = false;
    adapter->completion_pending = false;
    adapter->blocks_done = 0u;
    adapter->active_chunk_blocks = 0u;
    adapter->active_chunk_kind = 0u;
    adapter->active_generation = 0u;
    if (out_geometry != NULL) {
        *out_geometry = adapter->geometry;
    }
    return BH_USB_MSC_STATUS_OK;
}

void bh_usb_msc_block_detach(bh_usb_msc_block_adapter_t *adapter)
{
    if (adapter == NULL) {
        return;
    }
    if (adapter->request_active) {
        if (adapter->bot != NULL && bh_usb_msc_bot_busy(adapter->bot)) {
            bh_usb_msc_bot_on_disconnect(adapter->bot);
        }
        adapter->completion.id = adapter->active_request.id;
        adapter->completion.device_id = adapter->active_request.device_id;
        adapter->completion.status = IO_STATUS_DEVICE_REMOVED;
        adapter->completion.transferred_blocks = adapter->blocks_done;
        adapter->completion.completion_time_ns = adapter_now(adapter);
        adapter->completion.completion_cookie = adapter->active_request.completion_cookie;
        adapter->completion_pending = true;
        adapter->request_active = false;
        adapter->active_chunk_kind = 0u;
        adapter->active_chunk_blocks = 0u;
    }
    adapter->attached = false;
    adapter->channel_open = false;
    adapter->generation++;
    if (adapter->generation == 0u) {
        adapter->generation = 1u;
    }
}

const bh_usb_msc_geometry_t *bh_usb_msc_block_geometry(
    const bh_usb_msc_block_adapter_t *adapter)
{
    if (adapter == NULL) {
        return NULL;
    }
    return &adapter->geometry;
}

uint64_t bh_usb_msc_block_generation(const bh_usb_msc_block_adapter_t *adapter)
{
    if (adapter == NULL) {
        return 0u;
    }
    return adapter->generation;
}

bh_usb_msc_status_t bh_usb_msc_block_on_bot_completion(
    bh_usb_msc_block_adapter_t *adapter, const bh_usb_msc_completion_t *comp)
{
    bh_usb_msc_status_t st;
    const bh_usb_msc_bot_result_t *result;
    if (adapter == NULL || comp == NULL) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    if (!adapter->attached || !adapter->request_active ||
        adapter->active_generation != adapter->generation ||
        adapter->bot == NULL) {
        adapter->stale_completions++;
        return BH_USB_MSC_ERR_STALE;
    }
    st = bh_usb_msc_bot_on_completion(adapter->bot, comp);
    if (st == BH_USB_MSC_ERR_STALE) {
        adapter->stale_completions++;
        return BH_USB_MSC_ERR_STALE;
    }
    if (bh_usb_msc_bot_busy(adapter->bot)) {
        return BH_USB_MSC_STATUS_IN_PROGRESS;
    }
    result = bh_usb_msc_bot_last_result(adapter->bot);
    if (result == NULL) {
        adapter_complete(adapter, IO_STATUS_IO_ERROR, adapter->blocks_done);
        return BH_USB_MSC_ERR_IO;
    }
    if (result->status != BH_USB_MSC_STATUS_OK) {
        adapter_complete(adapter, map_msc_status(result->status), adapter->blocks_done);
        return result->status;
    }
    if (adapter->active_chunk_kind == 2u) {
        adapter_complete(adapter, IO_STATUS_OK, 0u);
        return BH_USB_MSC_STATUS_OK;
    }
    if (adapter->active_chunk_kind == 1u) {
        uint32_t chunk = adapter->active_chunk_blocks;
        size_t chunk_bytes = (size_t)chunk * (size_t)adapter->geometry.block_size;
        size_t byte_offset = (size_t)adapter->blocks_done * (size_t)adapter->geometry.block_size;
        if (adapter->active_request.opcode == IO_OP_READ) {
            scatter_chunk(adapter, byte_offset, chunk_bytes);
        }
        adapter->blocks_done += chunk;
        adapter->active_chunk_blocks = 0u;
        adapter->active_chunk_kind = 0u;
        if (adapter->blocks_done == adapter->active_request.block_count) {
            adapter_complete(adapter, IO_STATUS_OK, adapter->blocks_done);
            return BH_USB_MSC_STATUS_OK;
        }
        return block_process_active(adapter);
    }
    adapter_complete(adapter, IO_STATUS_IO_ERROR, adapter->blocks_done);
    return BH_USB_MSC_ERR_IO;
}

bh_usb_msc_status_t bh_usb_msc_block_tick(bh_usb_msc_block_adapter_t *adapter,
                                          uint64_t now_ns)
{
    bh_usb_msc_status_t st;
    if (adapter == NULL) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    if (!adapter->attached || !adapter->request_active || adapter->bot == NULL) {
        return BH_USB_MSC_STATUS_OK;
    }
    if (!bh_usb_msc_bot_busy(adapter->bot)) {
        return BH_USB_MSC_STATUS_OK;
    }
    st = bh_usb_msc_bot_tick(adapter->bot, now_ns);
    if (!bh_usb_msc_bot_busy(adapter->bot)) {
        if (st == BH_USB_MSC_ERR_TIMEOUT) {
            adapter_complete(adapter, IO_STATUS_TIMEOUT, adapter->blocks_done);
        } else if (st != BH_USB_MSC_STATUS_OK) {
            adapter_complete(adapter, map_msc_status(st), adapter->blocks_done);
        }
        return st;
    }
    return BH_USB_MSC_STATUS_IN_PROGRESS;
}

bh_usb_msc_status_t bh_usb_msc_block_submit(bh_usb_msc_block_adapter_t *adapter,
                                            const io_request_t *request)
{
    size_t total_bytes = 0u;
    if (adapter == NULL || request == NULL) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    if (!adapter->attached || adapter->bot == NULL) {
        return BH_USB_MSC_ERR_DISCONNECTED;
    }
    if (request->device_id != adapter->device_id) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    if (adapter->request_active || adapter->completion_pending) {
        return BH_USB_MSC_ERR_NO_SPACE;
    }
    if (request->opcode == IO_OP_FLUSH) {
        if (request->block_count != 0u) {
            return BH_USB_MSC_ERR_INVALID_ARG;
        }
    } else if (request->opcode == IO_OP_READ || request->opcode == IO_OP_WRITE) {
        uint64_t bytes;
        if (request->opcode == IO_OP_WRITE && adapter->geometry.read_only) {
            return BH_USB_MSC_ERR_WRITE_DISABLED;
        }
        if (request->block_count == 0u ||
            request->lba >= adapter->geometry.block_count ||
            (uint64_t)request->block_count >
                adapter->geometry.block_count - request->lba) {
            return BH_USB_MSC_ERR_INVALID_ARG;
        }
        bytes = (uint64_t)request->block_count * (uint64_t)adapter->geometry.block_size;
        if (bytes == 0u || bytes > (uint64_t)adapter->max_transfer_bytes ||
            bytes > (uint64_t)((size_t)-1)) {
            return BH_USB_MSC_ERR_INVALID_ARG;
        }
        total_bytes = (size_t)bytes;
        if (!segment_layout_valid(request, total_bytes, adapter->geometry.block_size)) {
            return BH_USB_MSC_ERR_INVALID_ARG;
        }
    } else {
        return BH_USB_MSC_ERR_UNSUPPORTED;
    }

    zero_bytes(&adapter->active_request, sizeof(adapter->active_request));
    adapter->active_request = *request;
    adapter->blocks_done = 0u;
    adapter->active_chunk_blocks = 0u;
    adapter->active_chunk_kind = 0u;
    adapter->active_generation = adapter->generation;
    adapter->request_active = true;
    adapter->completion_pending = false;
    (void)block_process_active(adapter);
    return BH_USB_MSC_STATUS_OK;
}

bh_usb_msc_status_t bh_usb_msc_block_poll(bh_usb_msc_block_adapter_t *adapter,
                                          io_completion_t *completions,
                                          uint32_t capacity,
                                          uint32_t *completion_count)
{
    if (adapter == NULL || completion_count == NULL) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    if (capacity > 0u && completions == NULL) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    *completion_count = 0u;
    if (adapter->completion_pending && capacity > 0u) {
        completions[0] = adapter->completion;
        adapter->completion_pending = false;
        *completion_count = 1u;
    }
    return BH_USB_MSC_STATUS_OK;
}

bh_usb_msc_status_t bh_usb_msc_block_cancel(bh_usb_msc_block_adapter_t *adapter,
                                            io_request_id_t request_id)
{
    bh_usb_msc_status_t st;
    if (adapter == NULL) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    if (adapter->completion_pending && adapter->completion.id == request_id) {
        adapter->completion.status = IO_STATUS_CANCELLED;
        adapter->completion.transferred_blocks = 0u;
        return BH_USB_MSC_STATUS_OK;
    }
    if (!adapter->request_active || adapter->active_request.id != request_id) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    if (adapter->bot != NULL && bh_usb_msc_bot_busy(adapter->bot)) {
        st = bh_usb_msc_bot_cancel(adapter->bot);
        if (st == BH_USB_MSC_STATUS_IN_PROGRESS) {
            return BH_USB_MSC_STATUS_IN_PROGRESS;
        }
    }
    adapter_complete(adapter, IO_STATUS_CANCELLED, 0u);
    return BH_USB_MSC_STATUS_OK;
}

/* ------------------------------------------------------------------------- */
/* block_driver_ops_t adapter                                                */
/* ------------------------------------------------------------------------- */

static io_status_t block_ops_probe(void *driver_ctx)
{
    bh_usb_msc_block_adapter_t *adapter = (bh_usb_msc_block_adapter_t *)driver_ctx;
    if (adapter == NULL) {
        return IO_STATUS_INVALID_ARGUMENT;
    }
    return adapter->attached ? IO_STATUS_OK : IO_STATUS_NOT_SUPPORTED;
}

static io_status_t block_ops_start(void *driver_ctx)
{
    bh_usb_msc_block_adapter_t *adapter = (bh_usb_msc_block_adapter_t *)driver_ctx;
    if (adapter == NULL) {
        return IO_STATUS_INVALID_ARGUMENT;
    }
    return adapter->attached ? IO_STATUS_OK : IO_STATUS_NOT_READY;
}

static io_status_t block_ops_stop(void *driver_ctx)
{
    bh_usb_msc_block_adapter_t *adapter = (bh_usb_msc_block_adapter_t *)driver_ctx;
    if (adapter == NULL) {
        return IO_STATUS_INVALID_ARGUMENT;
    }
    return adapter->attached ? IO_STATUS_OK : IO_STATUS_NOT_SUPPORTED;
}

static io_status_t block_ops_get_caps(void *driver_ctx, io_device_caps_t *out_caps)
{
    bh_usb_msc_block_adapter_t *adapter = (bh_usb_msc_block_adapter_t *)driver_ctx;
    if (adapter == NULL || out_caps == NULL) {
        return IO_STATUS_INVALID_ARGUMENT;
    }
    if (!adapter->attached) {
        return IO_STATUS_NOT_READY;
    }
    zero_bytes(out_caps, sizeof(*out_caps));
    /* Existing contract has no USB enum values; use generic removable flash. */
    out_caps->media_class = IO_MEDIA_FLASH_NOR;
    out_caps->transport = IO_TRANSPORT_MEM;
    out_caps->logical_block_size = adapter->geometry.block_size;
    out_caps->physical_block_size = adapter->geometry.block_size;
    out_caps->optimal_io_size = adapter->geometry.block_size;
    out_caps->capacity_bytes = adapter->geometry.capacity_bytes;
    out_caps->max_transfer_bytes = adapter->max_transfer_bytes;
    out_caps->max_segments = BH_USB_MSC_BLOCK_MAX_SEGMENTS;
    out_caps->max_hw_queues = 1u;
    out_caps->max_queue_depth = 1u;
    out_caps->rotational = false;
    out_caps->removable = adapter->geometry.removable;
    out_caps->read_only = adapter->geometry.read_only;
    out_caps->scatter_gather_supported = true;
    out_caps->flush_supported = true;
    out_caps->polling_supported = true;
    return IO_STATUS_OK;
}

static io_status_t block_ops_open_channel(void *driver_ctx,
                                          const io_channel_config_t *config,
                                          void **out_channel)
{
    bh_usb_msc_block_adapter_t *adapter = (bh_usb_msc_block_adapter_t *)driver_ctx;
    (void)config;
    if (adapter == NULL || out_channel == NULL) {
        return IO_STATUS_INVALID_ARGUMENT;
    }
    if (!adapter->attached) {
        return IO_STATUS_NOT_READY;
    }
    if (adapter->channel_open) {
        return IO_STATUS_QUEUE_FULL;
    }
    adapter->channel_open = true;
    *out_channel = adapter;
    return IO_STATUS_OK;
}

static io_status_t block_ops_close_channel(void *channel)
{
    bh_usb_msc_block_adapter_t *adapter = (bh_usb_msc_block_adapter_t *)channel;
    if (adapter == NULL || !adapter->channel_open) {
        return IO_STATUS_INVALID_ARGUMENT;
    }
    adapter->channel_open = false;
    return IO_STATUS_OK;
}

static io_status_t block_ops_submit(void *channel, const io_request_t *request)
{
    bh_usb_msc_block_adapter_t *adapter = (bh_usb_msc_block_adapter_t *)channel;
    return map_msc_status(bh_usb_msc_block_submit(adapter, request));
}

static io_status_t block_ops_poll(void *channel, io_completion_t *completions,
                                  uint32_t capacity, uint32_t *completion_count)
{
    bh_usb_msc_block_adapter_t *adapter = (bh_usb_msc_block_adapter_t *)channel;
    return map_msc_status(bh_usb_msc_block_poll(adapter, completions, capacity,
                                                completion_count));
}

static io_status_t block_ops_cancel(void *channel, io_request_id_t request_id)
{
    bh_usb_msc_block_adapter_t *adapter = (bh_usb_msc_block_adapter_t *)channel;
    return map_msc_status(bh_usb_msc_block_cancel(adapter, request_id));
}

static io_status_t block_ops_flush(void *channel, io_request_id_t request_id)
{
    bh_usb_msc_block_adapter_t *adapter = (bh_usb_msc_block_adapter_t *)channel;
    io_request_t request;
    if (adapter == NULL) {
        return IO_STATUS_INVALID_ARGUMENT;
    }
    zero_bytes(&request, sizeof(request));
    request.id = request_id;
    request.device_id = adapter->device_id;
    request.opcode = IO_OP_FLUSH;
    return map_msc_status(bh_usb_msc_block_submit(adapter, &request));
}

static io_status_t block_ops_reset(void *driver_ctx)
{
    bh_usb_msc_block_adapter_t *adapter = (bh_usb_msc_block_adapter_t *)driver_ctx;
    if (adapter == NULL) {
        return IO_STATUS_INVALID_ARGUMENT;
    }
    if (!adapter->attached || adapter->bot == NULL) {
        return IO_STATUS_NOT_READY;
    }
    if (bh_usb_msc_bot_busy(adapter->bot)) {
        return IO_STATUS_QUEUE_FULL;
    }
    return map_msc_status(bh_usb_msc_bot_reset_recovery(adapter->bot));
}

static const block_driver_ops_t g_block_ops = {
    .probe = block_ops_probe,
    .start = block_ops_start,
    .stop = block_ops_stop,
    .get_caps = block_ops_get_caps,
    .open_channel = block_ops_open_channel,
    .close_channel = block_ops_close_channel,
    .submit = block_ops_submit,
    .submit_batch = NULL,
    .poll_completions = block_ops_poll,
    .cancel = block_ops_cancel,
    .flush = block_ops_flush,
    .discard = NULL,
    .reset = block_ops_reset
};

const block_driver_ops_t *bh_usb_msc_block_driver_ops(void)
{
    return &g_block_ops;
}
