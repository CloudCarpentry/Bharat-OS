// SPDX-License-Identifier: MIT
#include "usb_msc_virtual.h"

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

static size_t copy_string(char *dst, size_t dst_size, const char *src)
{
    size_t n = 0u;
    if (dst == NULL || dst_size == 0u) {
        return 0u;
    }
    if (src != NULL) {
        while (src[n] != '\0' && n + 1u < dst_size) {
            dst[n] = src[n];
            n++;
        }
    }
    while (n < dst_size) {
        dst[n] = ' ';
        n++;
    }
    return n;
}

static bh_usb_msc_status_t vdev_read_blocks(void *ctx, uint64_t lba, uint32_t blocks,
                                            uint8_t *buf, size_t len)
{
    bh_usb_msc_virtual_t *vdev = (bh_usb_msc_virtual_t *)ctx;
    uint64_t bytes = (uint64_t)blocks * (uint64_t)vdev->target.block_size;
    uint64_t offset;
    if (buf == NULL || bytes != (uint64_t)len) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    if (lba >= vdev->target.block_count ||
        (uint64_t)blocks > vdev->target.block_count - lba) {
        return BH_USB_MSC_ERR_RANGE;
    }
    offset = lba * (uint64_t)vdev->target.block_size;
    if (offset > UINT64_MAX - (uint64_t)len) {
        return BH_USB_MSC_ERR_OVERFLOW;
    }
    if (offset > (uint64_t)vdev->disk_size ||
        (uint64_t)len > (uint64_t)vdev->disk_size - offset) {
        return BH_USB_MSC_ERR_RANGE;
    }
    copy_bytes(buf, vdev->disk + (size_t)offset, len);
    return BH_USB_MSC_STATUS_OK;
}

static bh_usb_msc_status_t vdev_write_blocks(void *ctx, uint64_t lba, uint32_t blocks,
                                             const uint8_t *buf, size_t len)
{
    bh_usb_msc_virtual_t *vdev = (bh_usb_msc_virtual_t *)ctx;
    uint64_t bytes = (uint64_t)blocks * (uint64_t)vdev->target.block_size;
    uint64_t offset;
    if (buf == NULL || bytes != (uint64_t)len) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    if (lba >= vdev->target.block_count ||
        (uint64_t)blocks > vdev->target.block_count - lba) {
        return BH_USB_MSC_ERR_RANGE;
    }
    offset = lba * (uint64_t)vdev->target.block_size;
    if (offset > UINT64_MAX - (uint64_t)len) {
        return BH_USB_MSC_ERR_OVERFLOW;
    }
    if (offset > (uint64_t)vdev->disk_size ||
        (uint64_t)len > (uint64_t)vdev->disk_size - offset) {
        return BH_USB_MSC_ERR_RANGE;
    }
    copy_bytes(vdev->disk + (size_t)offset, buf, len);
    return BH_USB_MSC_STATUS_OK;
}

static bh_usb_msc_status_t vdev_sync_cache(void *ctx)
{
    (void)ctx;
    return BH_USB_MSC_STATUS_OK;
}

bh_usb_msc_status_t bh_usb_msc_virtual_init(bh_usb_msc_virtual_t *vdev,
                                            const bh_usb_msc_virtual_config_t *config)
{
    uint64_t needed;
    if (vdev == NULL || config == NULL || config->disk == NULL || config->disk_size == 0u) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    if (!bh_usb_msc_scsi_block_size_valid(config->block_size) || config->block_count == 0u) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    if (config->max_lun > BH_USB_MSC_MAX_LUN) {
        return BH_USB_MSC_ERR_LUN_OUT_OF_RANGE;
    }
    if (config->block_count > UINT64_MAX / (uint64_t)config->block_size) {
        return BH_USB_MSC_ERR_OVERFLOW;
    }
    needed = config->block_count * (uint64_t)config->block_size;
    if (needed > (uint64_t)config->disk_size) {
        return BH_USB_MSC_ERR_NO_SPACE;
    }
    if (config->device_type != 0x00u && config->device_type != 0x05u) {
        return BH_USB_MSC_ERR_UNSUPPORTED;
    }
    zero_bytes(vdev, sizeof(*vdev));
    vdev->disk = config->disk;
    vdev->disk_size = config->disk_size;
    vdev->target.ops.ctx = vdev;
    vdev->target.ops.read_blocks = vdev_read_blocks;
    vdev->target.ops.write_blocks = vdev_write_blocks;
    vdev->target.ops.synchronize_cache = vdev_sync_cache;
    vdev->target.max_lun = config->max_lun;
    vdev->target.device_type = config->device_type;
    vdev->target.removable = config->removable;
    vdev->target.block_size = config->block_size;
    vdev->target.block_count = config->block_count;
    vdev->target.medium_present = config->medium_present;
    vdev->target.write_protected = config->write_protected;
    vdev->target.not_ready = config->not_ready;
    vdev->target.unit_attention = config->unit_attention;
    (void)copy_string(vdev->target.vendor, sizeof(vdev->target.vendor),
                      config->vendor != NULL ? config->vendor : "BHARAT");
    (void)copy_string(vdev->target.product, sizeof(vdev->target.product),
                      config->product != NULL ? config->product : "USB MSC DISK");
    (void)copy_string(vdev->target.revision, sizeof(vdev->target.revision),
                      config->revision != NULL ? config->revision : "0001");
    vdev->connected = true;
    vdev->phase = BH_USB_MSC_VPHASE_READY_CBW;
    vdev->async_delay_ns = config->async_delay_ns;
    vdev->async_cancel_in_progress = config->async_cancel_in_progress;
    return BH_USB_MSC_STATUS_OK;
}

bh_usb_msc_status_t bh_usb_msc_virtual_reset(bh_usb_msc_virtual_t *vdev)
{
    if (vdev == NULL) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    vdev->phase = BH_USB_MSC_VPHASE_READY_CBW;
    vdev->pending_valid = false;
    vdev->pending_cancelled = false;
    vdev->csw_status = BH_USB_MSC_CSW_STATUS_PASSED;
    vdev->csw_residue = 0u;
    vdev->resets++;
    return BH_USB_MSC_STATUS_OK;
}

void bh_usb_msc_virtual_disconnect(bh_usb_msc_virtual_t *vdev)
{
    if (vdev == NULL) {
        return;
    }
    vdev->connected = false;
    vdev->disconnects++;
    vdev->pending_valid = false;
    vdev->pending_cancelled = false;
    vdev->phase = BH_USB_MSC_VPHASE_READY_CBW;
}

bh_usb_msc_status_t bh_usb_msc_virtual_reconnect(bh_usb_msc_virtual_t *vdev)
{
    if (vdev == NULL) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    vdev->connected = true;
    vdev->phase = BH_USB_MSC_VPHASE_READY_CBW;
    vdev->pending_valid = false;
    vdev->pending_cancelled = false;
    return BH_USB_MSC_STATUS_OK;
}

void bh_usb_msc_virtual_advance_ns(bh_usb_msc_virtual_t *vdev, uint64_t delta_ns)
{
    if (vdev == NULL) {
        return;
    }
    if (UINT64_MAX - vdev->now_ns < delta_ns) {
        vdev->now_ns = UINT64_MAX;
    } else {
        vdev->now_ns += delta_ns;
    }
}

static uint64_t virtual_now_ns(void *ctx)
{
    const bh_usb_msc_virtual_t *vdev = (const bh_usb_msc_virtual_t *)ctx;
    return vdev->now_ns;
}

static bool phase_match(uint8_t selected, uint8_t phase)
{
    if (selected == BH_USB_MSC_STALL_PHASE_ANY) {
        return true;
    }
    if (selected == BH_USB_MSC_STALL_PHASE_CBW) {
        return phase == BH_USB_MSC_VPHASE_READY_CBW;
    }
    if (selected == BH_USB_MSC_STALL_PHASE_DATA) {
        return phase == BH_USB_MSC_VPHASE_DATA_IN || phase == BH_USB_MSC_VPHASE_DATA_OUT;
    }
    if (selected == BH_USB_MSC_STALL_PHASE_CSW) {
        return phase == BH_USB_MSC_VPHASE_SEND_CSW;
    }
    return false;
}

static bh_usb_msc_status_t vdev_process_cbw(bh_usb_msc_virtual_t *vdev,
                                            const bh_usb_msc_bulk_request_t *req,
                                            size_t *out_actual)
{
    bh_usb_msc_cbw_t cbw;
    bh_usb_msc_status_t st;
    bh_usb_msc_dir_t dir = BH_USB_MSC_DIR_NONE;
    size_t transfer = 0u;
    size_t out_len = 0u;
    uint8_t csw_status = BH_USB_MSC_CSW_STATUS_PASSED;

    if (req->out_data == NULL || req->length != BH_USB_MSC_CBW_SIZE) {
        return BH_USB_MSC_ERR_PROTOCOL;
    }
    st = bh_usb_msc_cbw_parse(req->out_data, req->length, &cbw);
    if (st != BH_USB_MSC_STATUS_OK) {
        vdev->phase = BH_USB_MSC_VPHASE_READY_CBW;
        return st;
    }
    vdev->commands++;
    vdev->cbw_tag = cbw.tag;
    vdev->cbw_data_len = cbw.data_transfer_length;
    vdev->cbw_flags = cbw.flags;
    vdev->lun = cbw.lun;
    vdev->cdb_len = cbw.cb_length;
    zero_bytes(vdev->cdb, sizeof(vdev->cdb));
    copy_bytes(vdev->cdb, cbw.cdb, cbw.cb_length);
    vdev->csw_status = BH_USB_MSC_CSW_STATUS_PASSED;
    vdev->csw_residue = 0u;

    st = bh_usb_msc_scsi_target_prepare(&vdev->target, cbw.lun, vdev->cdb,
                                        cbw.cb_length, &dir, &transfer);
    if (st == BH_USB_MSC_STATUS_OK &&
        (dir == BH_USB_MSC_DIR_IN || dir == BH_USB_MSC_DIR_OUT) && transfer > 0u) {
        vdev->direction = dir;
        vdev->expected_bytes = transfer;
        vdev->phase = (dir == BH_USB_MSC_DIR_IN) ? BH_USB_MSC_VPHASE_DATA_IN :
                                                   BH_USB_MSC_VPHASE_DATA_OUT;
        *out_actual = BH_USB_MSC_CBW_SIZE;
        return BH_USB_MSC_STATUS_OK;
    }

    /* No-data, unsupported or malformed command: execute to obtain CSW status. */
    st = bh_usb_msc_scsi_target_execute(&vdev->target, cbw.lun, vdev->cdb,
                                        cbw.cb_length, NULL, 0u, &out_len, &dir,
                                        &csw_status);
    if (st != BH_USB_MSC_STATUS_OK) {
        return st;
    }
    vdev->csw_status = csw_status;
    vdev->csw_residue = cbw.data_transfer_length;
    vdev->direction = BH_USB_MSC_DIR_NONE;
    vdev->expected_bytes = 0u;
    vdev->phase = BH_USB_MSC_VPHASE_SEND_CSW;
    *out_actual = BH_USB_MSC_CBW_SIZE;
    return BH_USB_MSC_STATUS_OK;
}

static bh_usb_msc_status_t vdev_process_data_in(bh_usb_msc_virtual_t *vdev,
                                                const bh_usb_msc_bulk_request_t *req,
                                                size_t *out_actual)
{
    size_t out_len = 0u;
    bh_usb_msc_dir_t dir = BH_USB_MSC_DIR_NONE;
    uint8_t csw_status = BH_USB_MSC_CSW_STATUS_PASSED;
    bh_usb_msc_status_t st;
    size_t actual;
    size_t expected = (size_t)vdev->cbw_data_len;
    if (req->in_data == NULL) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    st = bh_usb_msc_scsi_target_execute(&vdev->target, vdev->lun, vdev->cdb,
                                        vdev->cdb_len, req->in_data, req->length,
                                        &out_len, &dir, &csw_status);
    if (st != BH_USB_MSC_STATUS_OK) {
        return st;
    }
    vdev->csw_status = csw_status;
    actual = out_len;
    if (actual > req->length) {
        actual = req->length;
    }
    if (actual > expected) {
        actual = expected;
    }
    if (vdev->inject_short_transfer) {
        vdev->inject_short_transfer = false;
        if (actual > vdev->short_transfer_bytes) {
            size_t tail_start = vdev->short_transfer_bytes;
            actual = vdev->short_transfer_bytes;
            if (tail_start < out_len && tail_start < req->length) {
                zero_bytes(req->in_data + tail_start,
                           ((out_len < req->length) ? out_len : req->length) - tail_start);
            }
        }
    }
    /* For commands with no response data, residue equals the requested length. */
    vdev->csw_residue = (expected >= actual) ? (uint32_t)(expected - actual) : 0u;
    vdev->phase = BH_USB_MSC_VPHASE_SEND_CSW;
    *out_actual = actual;
    return BH_USB_MSC_STATUS_OK;
}

static bh_usb_msc_status_t vdev_process_data_out(bh_usb_msc_virtual_t *vdev,
                                                 const bh_usb_msc_bulk_request_t *req,
                                                 size_t *out_actual)
{
    size_t out_len = 0u;
    bh_usb_msc_dir_t dir = BH_USB_MSC_DIR_NONE;
    uint8_t csw_status = BH_USB_MSC_CSW_STATUS_PASSED;
    bh_usb_msc_status_t st;
    size_t received = req->length;
    size_t expected = (size_t)vdev->cbw_data_len;
    if (req->out_data == NULL) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    if (vdev->inject_short_transfer) {
        vdev->inject_short_transfer = false;
        if (received > vdev->short_transfer_bytes) {
            received = vdev->short_transfer_bytes;
        }
    }
    st = bh_usb_msc_scsi_target_execute(&vdev->target, vdev->lun, vdev->cdb,
                                        vdev->cdb_len, (uint8_t *)(uintptr_t)req->out_data,
                                        received, &out_len, &dir, &csw_status);
    if (st != BH_USB_MSC_STATUS_OK) {
        return st;
    }
    vdev->csw_status = csw_status;
    vdev->csw_residue = (expected >= received) ? (uint32_t)(expected - received) : 0u;
    vdev->phase = BH_USB_MSC_VPHASE_SEND_CSW;
    *out_actual = received;
    return BH_USB_MSC_STATUS_OK;
}

static bh_usb_msc_status_t vdev_process_csw(bh_usb_msc_virtual_t *vdev,
                                            const bh_usb_msc_bulk_request_t *req,
                                            size_t *out_actual)
{
    uint8_t wire[BH_USB_MSC_CSW_SIZE];
    bh_usb_msc_csw_t csw;
    bh_usb_msc_status_t st;
    size_t actual;
    if (req->in_data == NULL) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    csw.signature = BH_USB_MSC_CSW_SIGNATURE;
    csw.tag = vdev->cbw_tag;
    csw.data_residue = vdev->csw_residue;
    csw.status = vdev->csw_status;
    if (vdev->inject_phase_error) {
        vdev->inject_phase_error = false;
        csw.status = BH_USB_MSC_CSW_STATUS_PHASE_ERROR;
    }
    if (vdev->inject_invalid_residue) {
        vdev->inject_invalid_residue = false;
        csw.data_residue = (vdev->csw_residue == UINT32_MAX) ? UINT32_MAX :
                           (vdev->csw_residue + 1u);
    }
    if (vdev->inject_wrong_csw_tag) {
        vdev->inject_wrong_csw_tag = false;
        csw.tag = vdev->cbw_tag + 1u;
    }
    st = bh_usb_msc_csw_build(&csw, wire);
    if (st != BH_USB_MSC_STATUS_OK) {
        return st;
    }
    if (vdev->inject_invalid_csw_signature) {
        vdev->inject_invalid_csw_signature = false;
        wire[0] = 0xEFu;
        wire[1] = 0xBEu;
        wire[2] = 0xADu;
        wire[3] = 0xDEu;
    }
    actual = BH_USB_MSC_CSW_SIZE;
    if (actual > req->length) {
        actual = req->length;
    }
    if (vdev->inject_short_transfer) {
        vdev->inject_short_transfer = false;
        if (actual > vdev->short_transfer_bytes) {
            actual = vdev->short_transfer_bytes;
        }
    }
    copy_bytes(req->in_data, wire, actual);
    vdev->phase = BH_USB_MSC_VPHASE_READY_CBW;
    *out_actual = actual;
    return BH_USB_MSC_STATUS_OK;
}

static bh_usb_msc_status_t vdev_submit_bulk(void *ctx,
                                            const bh_usb_msc_bulk_request_t *req,
                                            uint64_t transaction_id,
                                            size_t *out_transferred)
{
    bh_usb_msc_virtual_t *vdev = (bh_usb_msc_virtual_t *)ctx;
    bh_usb_msc_status_t st;
    size_t actual = 0u;
    bh_usb_msc_status_t result_status;

    if (vdev == NULL || req == NULL || out_transferred == NULL) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    *out_transferred = 0u;
    if (!vdev->connected) {
        return BH_USB_MSC_ERR_DISCONNECTED;
    }
    if (req->endpoint_address == 0u || req->length == 0u) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    if (vdev->inject_transport_status_next != BH_USB_MSC_STATUS_OK) {
        st = vdev->inject_transport_status_next;
        vdev->inject_transport_status_next = BH_USB_MSC_STATUS_OK;
        return st;
    }
    if (vdev->inject_stall_next &&
        phase_match(vdev->inject_stall_phase, (uint8_t)vdev->phase)) {
        vdev->inject_stall_next = false;
        vdev->stalls++;
        return BH_USB_MSC_ERR_STALLED;
    }
    if (vdev->inject_disconnect_next &&
        phase_match(vdev->inject_disconnect_phase, (uint8_t)vdev->phase)) {
        vdev->inject_disconnect_next = false;
        bh_usb_msc_virtual_disconnect(vdev);
        return BH_USB_MSC_ERR_DISCONNECTED;
    }
    if (vdev->inject_reset_next &&
        phase_match(vdev->inject_reset_phase, (uint8_t)vdev->phase)) {
        vdev->inject_reset_next = false;
        (void)bh_usb_msc_virtual_reset(vdev);
        return BH_USB_MSC_ERR_RESET;
    }

    if (vdev->phase == BH_USB_MSC_VPHASE_READY_CBW) {
        if (req->direction != BH_USB_MSC_DIR_OUT) {
            return BH_USB_MSC_ERR_PROTOCOL;
        }
        st = vdev_process_cbw(vdev, req, &actual);
    } else if (vdev->phase == BH_USB_MSC_VPHASE_DATA_IN) {
        if (req->direction != BH_USB_MSC_DIR_IN) {
            return BH_USB_MSC_ERR_PROTOCOL;
        }
        st = vdev_process_data_in(vdev, req, &actual);
    } else if (vdev->phase == BH_USB_MSC_VPHASE_DATA_OUT) {
        if (req->direction != BH_USB_MSC_DIR_OUT) {
            return BH_USB_MSC_ERR_PROTOCOL;
        }
        st = vdev_process_data_out(vdev, req, &actual);
    } else {
        if (req->direction != BH_USB_MSC_DIR_IN) {
            return BH_USB_MSC_ERR_PROTOCOL;
        }
        st = vdev_process_csw(vdev, req, &actual);
    }
    if (st != BH_USB_MSC_STATUS_OK) {
        return st;
    }

    result_status = BH_USB_MSC_STATUS_OK;
    if (vdev->async_delay_ns > 0u) {
        if (UINT64_MAX - vdev->now_ns < vdev->async_delay_ns) {
            vdev->pending_ready_ns = UINT64_MAX;
        } else {
            vdev->pending_ready_ns = vdev->now_ns + vdev->async_delay_ns;
        }
        vdev->pending_comp.transaction_id = transaction_id;
        vdev->pending_comp.endpoint_address = req->endpoint_address;
        vdev->pending_comp.direction = req->direction;
        vdev->pending_comp.status = BH_USB_MSC_STATUS_OK;
        vdev->pending_comp.bytes_transferred = actual;
        vdev->pending_valid = true;
        vdev->pending_cancelled = false;
        return BH_USB_MSC_STATUS_IN_PROGRESS;
    }
    *out_transferred = actual;
    return result_status;
}

static bh_usb_msc_status_t vdev_cancel(void *ctx, uint64_t transaction_id)
{
    bh_usb_msc_virtual_t *vdev = (bh_usb_msc_virtual_t *)ctx;
    if (vdev == NULL) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    if (!vdev->pending_valid || vdev->pending_comp.transaction_id != transaction_id) {
        return BH_USB_MSC_STATUS_OK;
    }
    if (vdev->async_cancel_in_progress) {
        vdev->pending_cancelled = true;
        vdev->pending_ready_ns = vdev->now_ns;
        return BH_USB_MSC_STATUS_IN_PROGRESS;
    }
    vdev->pending_valid = false;
    vdev->pending_cancelled = false;
    return BH_USB_MSC_STATUS_OK;
}

static bh_usb_msc_status_t vdev_reset_recovery(void *ctx)
{
    bh_usb_msc_virtual_t *vdev = (bh_usb_msc_virtual_t *)ctx;
    if (vdev == NULL) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    return bh_usb_msc_virtual_reset(vdev);
}

static const bh_usb_msc_transport_ops_t g_virtual_transport_ops = {
    .submit_bulk = vdev_submit_bulk,
    .cancel = vdev_cancel,
    .reset_recovery = vdev_reset_recovery,
    .now_ns = virtual_now_ns
};

const bh_usb_msc_transport_ops_t *bh_usb_msc_virtual_transport_ops(void)
{
    return &g_virtual_transport_ops;
}

bool bh_usb_msc_virtual_take_completion(bh_usb_msc_virtual_t *vdev, uint64_t now_ns,
                                        bh_usb_msc_completion_t *out)
{
    if (vdev == NULL || out == NULL) {
        return false;
    }
    if (!vdev->pending_valid || now_ns < vdev->pending_ready_ns) {
        return false;
    }
    *out = vdev->pending_comp;
    if (vdev->pending_cancelled) {
        out->status = BH_USB_MSC_ERR_CANCELLED;
        out->bytes_transferred = 0u;
    }
    vdev->pending_valid = false;
    vdev->pending_cancelled = false;
    return true;
}

bh_usb_msc_status_t bh_usb_msc_virtual_step(bh_usb_msc_virtual_t *vdev,
                                            bh_usb_msc_bot_t *bot)
{
    bh_usb_msc_status_t st = BH_USB_MSC_STATUS_OK;
    bh_usb_msc_completion_t comp;
    if (vdev == NULL || bot == NULL) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    if (bh_usb_msc_virtual_take_completion(vdev, vdev->now_ns, &comp)) {
        st = bh_usb_msc_bot_on_completion(bot, &comp);
        if (st == BH_USB_MSC_STATUS_IN_PROGRESS) {
            return st;
        }
    }
    return bh_usb_msc_bot_tick(bot, vdev->now_ns);
}

bh_usb_msc_status_t bh_usb_msc_virtual_inject_completion(bh_usb_msc_virtual_t *vdev,
                                                        bh_usb_msc_bot_t *bot,
                                                        const bh_usb_msc_completion_t *comp)
{
    if (vdev == NULL || bot == NULL || comp == NULL) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    (void)vdev;
    return bh_usb_msc_bot_on_completion(bot, comp);
}
