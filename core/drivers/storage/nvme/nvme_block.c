/* SPDX-License-Identifier: MIT */
#include "nvme_block.h"

static bool block_size_supported(uint32_t block_size)
{
    return block_size == 512U || block_size == 1024U ||
           block_size == 2048U || block_size == 4096U;
}

io_status_t nvme_block_geometry_from_ns(nvme_block_geometry_t *geo,
                                        const nvme_namespace_info_t *ns,
                                        uint32_t max_transfer_cap,
                                        bool read_only,
                                        bool flush_supported,
                                        bool discard_supported)
{
    if (!geo || !ns || !ns->valid) {
        return IO_STATUS_INVALID_ARGUMENT;
    }
    if (!block_size_supported(ns->logical_block_size) ||
        ns->logical_block_size == 0U || ns->nsze == 0U) {
        return IO_STATUS_INVALID_ARGUMENT;
    }
    uint32_t limit = ns->max_transfer_bytes;
    if (max_transfer_cap != 0U &&
        (limit == 0U || max_transfer_cap < limit)) {
        limit = max_transfer_cap;
    }
    if (limit == 0U) {
        limit = NVME_DMA_PAGE_MAX;
    }
    if (limit < ns->logical_block_size) {
        return IO_STATUS_INVALID_ARGUMENT;
    }
    geo->nsid = ns->nsid;
    geo->block_size = ns->logical_block_size;
    geo->block_count = ns->nsze;
    geo->max_transfer_bytes = limit;
    geo->read_only = read_only;
    geo->flush_supported = flush_supported;
    geo->discard_supported = discard_supported;
    return IO_STATUS_OK;
}

io_status_t nvme_block_prepare(const nvme_block_geometry_t *geo,
                               const io_request_t *req,
                               nvme_block_op_t *out_op)
{
    if (!geo || !req || !out_op) {
        return IO_STATUS_INVALID_ARGUMENT;
    }
    if (geo->nsid == 0U || geo->nsid == 0xFFFFFFFFU ||
        !block_size_supported(geo->block_size) || geo->block_count == 0U ||
        geo->max_transfer_bytes < geo->block_size) {
        return IO_STATUS_INVALID_ARGUMENT;
    }

    nvme_block_op_t op;
    uint32_t i;
    uint8_t *bytes = (uint8_t *)&op;
    for (i = 0U; i < sizeof(op); ++i) {
        bytes[i] = 0U;
    }
    op.nsid = geo->nsid;
    op.request_id = req->id;
    op.completion_cookie = req->completion_cookie;
    op.flags = req->flags;

    switch (req->opcode) {
        case IO_OP_READ:
        case IO_OP_WRITE: {
            if (req->block_count == 0U ||
                req->block_count > NVME_MAX_TRANSFER_BLOCKS) {
                return IO_STATUS_INVALID_ARGUMENT;
            }
            if (req->lba >= geo->block_count) {
                return IO_STATUS_INVALID_ARGUMENT;
            }
            if ((uint64_t)req->block_count > geo->block_count - req->lba) {
                return IO_STATUS_INVALID_ARGUMENT;
            }
            if (req->opcode == IO_OP_WRITE && geo->read_only) {
                return IO_STATUS_PERMISSION_DENIED;
            }
            uint64_t byte_length = (uint64_t)req->block_count *
                                   (uint64_t)geo->block_size;
            if (byte_length == 0U || byte_length > 0xFFFFFFFFULL ||
                byte_length > (uint64_t)geo->max_transfer_bytes) {
                return IO_STATUS_INVALID_ARGUMENT;
            }
            nvme_codec_status_t cst;
            if (req->opcode == IO_OP_READ) {
                cst = nvme_cmd_nvm_read(0U, geo->nsid, req->lba,
                                        req->block_count, 0U, 0U, &op.command);
            } else {
                cst = nvme_cmd_nvm_write(0U, geo->nsid, req->lba,
                                         req->block_count, 0U, 0U, &op.command);
            }
            if (cst != NVME_CODEC_OK) {
                return (cst == NVME_CODEC_UNSUPPORTED)
                           ? IO_STATUS_NOT_SUPPORTED
                           : IO_STATUS_INVALID_ARGUMENT;
            }
            op.lba = req->lba;
            op.block_count = req->block_count;
            op.byte_length = (uint32_t)byte_length;
            break;
        }
        case IO_OP_FLUSH:
            if (!geo->flush_supported) {
                return IO_STATUS_NOT_SUPPORTED;
            }
            if (nvme_cmd_flush(0U, geo->nsid, &op.command) != NVME_CODEC_OK) {
                return IO_STATUS_INVALID_ARGUMENT;
            }
            op.lba = 0U;
            op.block_count = 0U;
            op.byte_length = 0U;
            break;
        case IO_OP_DISCARD:
            if (!geo->discard_supported) {
                return IO_STATUS_NOT_SUPPORTED;
            }
            return IO_STATUS_NOT_SUPPORTED;
        default:
            return IO_STATUS_NOT_SUPPORTED;
    }
    *out_op = op;
    return IO_STATUS_OK;
}

io_status_t nvme_block_attach_dma(nvme_block_op_t *op,
                                  const nvme_data_descriptor_t *desc,
                                  uint32_t page_size)
{
    if (!op) {
        return IO_STATUS_INVALID_ARGUMENT;
    }
    bool is_flush = op->command.opcode == NVME_OP_NVM_FLUSH;
    if (is_flush) {
        if (op->byte_length != 0U) {
            return IO_STATUS_INVALID_ARGUMENT;
        }
        return IO_STATUS_OK;
    }
    if (!desc || !desc->mapped || desc->length != op->byte_length) {
        return IO_STATUS_INVALID_ARGUMENT;
    }
    if (nvme_prp_validate(desc->prp1, desc->prp2, desc->length, page_size) !=
        NVME_CODEC_OK) {
        return IO_STATUS_INVALID_ARGUMENT;
    }
    op->command.prp1 = desc->prp1;
    op->command.prp2 = desc->prp2;
    return IO_STATUS_OK;
}

io_status_t nvme_status_to_io_status(uint8_t sct, uint8_t sc, bool dnr)
{
    (void)dnr;
    if (sct == NVME_SCT_GENERIC) {
        switch (sc) {
            case NVME_SC_SUCCESS:
                return IO_STATUS_OK;
            case NVME_SC_INVALID_OPCODE:
                return IO_STATUS_NOT_SUPPORTED;
            case NVME_SC_INVALID_FIELD:
            case NVME_SC_COMMAND_ID_CONFLICT:
            case NVME_SC_INVALID_NAMESPACE:
                return IO_STATUS_INVALID_ARGUMENT;
            case NVME_SC_ABORTED_BY_REQUEST:
            case NVME_SC_ABORTED_QUEUE_DELETION:
            case NVME_SC_ABORTED_DUE_TO_RESET:
                return IO_STATUS_CANCELLED;
            case NVME_SC_POWER_LOSS_NOTIFICATION:
            case NVME_SC_DATA_TRANSFER_ERROR:
            case NVME_SC_INTERNAL_ERROR:
            default:
                return IO_STATUS_IO_ERROR;
        }
    }
    if (sct == NVME_SCT_COMMAND_SPECIFIC) {
        switch (sc) {
            case NVME_SC_LBA_OUT_OF_RANGE:
            case NVME_SC_CAPACITY_EXCEEDED:
                return IO_STATUS_INVALID_ARGUMENT;
            case NVME_SC_NAMESPACE_NOT_READY:
                return IO_STATUS_NOT_READY;
            case NVME_SC_RESERVATION_CONFLICT:
                return IO_STATUS_PERMISSION_DENIED;
            case NVME_SC_WRITE_PROTECTED:
                return IO_STATUS_PERMISSION_DENIED;
            case NVME_SC_FORMAT_IN_PROGRESS:
                return IO_STATUS_NOT_READY;
            default:
                return IO_STATUS_IO_ERROR;
        }
    }
    if (sct == NVME_SCT_MEDIA_ERROR) {
        return IO_STATUS_IO_ERROR;
    }
    if (sct == NVME_SCT_PATH_RELATED) {
        return IO_STATUS_DEVICE_REMOVED;
    }
    return IO_STATUS_IO_ERROR;
}
