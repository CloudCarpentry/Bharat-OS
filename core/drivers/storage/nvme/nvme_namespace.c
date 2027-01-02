/* SPDX-License-Identifier: MIT */
#include "nvme_namespace.h"

static void zero_bytes(void *dst, size_t len)
{
    uint8_t *p = (uint8_t *)dst;
    size_t i;
    for (i = 0U; i < len; ++i) {
        p[i] = 0U;
    }
}

static bool printable_ascii(uint8_t c)
{
    return c >= 0x20U && c <= 0x7EU;
}

static bool extract_ascii_string(const uint8_t *src, size_t src_len,
                                 char *dst, size_t dst_len)
{
    size_t end = src_len;
    size_t i;
    for (i = 0U; i < src_len; ++i) {
        uint8_t c = src[i];
        if (c == 0U) {
            end = i;
            break;
        }
        if (!printable_ascii(c)) {
            return false;
        }
    }
    while (end > 0U && src[end - 1U] == 0x20U) {
        --end;
    }
    if (end >= dst_len) {
        return false;
    }
    for (i = 0U; i < end; ++i) {
        dst[i] = (char)src[i];
    }
    dst[end] = '\0';
    return true;
}

static bool decode_queue_es(uint8_t es, uint8_t *min_out, uint8_t *max_out)
{
    uint8_t min_es = (uint8_t)(es & 0x0FU);
    uint8_t max_es = (uint8_t)((es >> 4) & 0x0FU);
    if (min_es > max_es) {
        return false;
    }
    if (max_es > 15U) {
        return false;
    }
    *min_out = min_es;
    *max_out = max_es;
    return true;
}

nvme_codec_status_t nvme_parse_controller_identify(const uint8_t *buf,
                                                   size_t len,
                                                   nvme_controller_info_t *out)
{
    if (!buf || !out || len < NVME_IDENTIFY_SIZE) {
        return NVME_CODEC_INVALID_ARGUMENT;
    }
    zero_bytes(out, sizeof(*out));
    out->vid = nvme_le16_get(buf + NVME_ID_CTRL_VID);
    out->ssvid = nvme_le16_get(buf + NVME_ID_CTRL_SSVID);
    if (!extract_ascii_string(buf + NVME_ID_CTRL_SN, NVME_ID_CTRL_SN_LEN,
                              out->serial, sizeof(out->serial)) ||
        !extract_ascii_string(buf + NVME_ID_CTRL_MN, NVME_ID_CTRL_MN_LEN,
                              out->model, sizeof(out->model)) ||
        !extract_ascii_string(buf + NVME_ID_CTRL_FR, NVME_ID_CTRL_FR_LEN,
                              out->firmware, sizeof(out->firmware))) {
        return NVME_CODEC_INVALID_ARGUMENT;
    }
    out->mdts = buf[NVME_ID_CTRL_MDTS];
    out->cntlid = nvme_le16_get(buf + NVME_ID_CTRL_CNTLID);
    if (!decode_queue_es(buf[NVME_ID_CTRL_SQES], &out->min_sqes, &out->max_sqes) ||
        !decode_queue_es(buf[NVME_ID_CTRL_CQES], &out->min_cqes, &out->max_cqes)) {
        zero_bytes(out, sizeof(*out));
        return NVME_CODEC_INVALID_ARGUMENT;
    }
    out->maxcmd = nvme_le16_get(buf + NVME_ID_CTRL_MAXCMD);
    out->num_namespaces = nvme_le32_get(buf + NVME_ID_CTRL_NN);
    out->oncs = nvme_le16_get(buf + NVME_ID_CTRL_ONCS);
    out->vwc = buf[NVME_ID_CTRL_VWC];
    out->compare_supported = (out->oncs & NVME_ONCS_COMPARE) != 0U;
    out->write_uncorrectable_supported =
        (out->oncs & NVME_ONCS_WRITE_UNCORRECTABLE) != 0U;
    out->dataset_management_supported =
        (out->oncs & NVME_ONCS_DATASET_MANAGEMENT) != 0U;
    out->write_zeroes_supported = (out->oncs & NVME_ONCS_WRITE_ZEROES) != 0U;
    out->reservations_supported = (out->oncs & NVME_ONCS_RESERVATIONS) != 0U;
    out->timestamp_supported = (out->oncs & NVME_ONCS_TIMESTAMP) != 0U;
    out->volatile_write_cache_present = (out->vwc & 0x01U) != 0U;
    out->valid = true;
    return NVME_CODEC_OK;
}

nvme_codec_status_t nvme_controller_max_transfer_bytes(const nvme_controller_info_t *ctrl,
                                                       uint32_t page_size,
                                                       uint32_t *out_bytes)
{
    if (!ctrl || !ctrl->valid || !out_bytes) {
        return NVME_CODEC_INVALID_ARGUMENT;
    }
    if (ctrl->mdts == 0U) {
        *out_bytes = 0U;
        return NVME_CODEC_OK;
    }
    if (page_size < NVME_DMA_PAGE_MIN || page_size > NVME_DMA_PAGE_MAX ||
        (page_size & (page_size - 1U)) != 0U) {
        return NVME_CODEC_INVALID_ARGUMENT;
    }
    uint64_t bytes = (uint64_t)ctrl->mdts * (uint64_t)page_size;
    if (bytes > 0xFFFFFFFFULL || bytes == 0U) {
        return NVME_CODEC_OVERFLOW;
    }
    *out_bytes = (uint32_t)bytes;
    return NVME_CODEC_OK;
}

nvme_codec_status_t nvme_parse_namespace_identify(const uint8_t *buf,
                                                  size_t len, uint32_t nsid,
                                                  const nvme_controller_info_t *ctrl,
                                                  uint32_t page_size,
                                                  nvme_namespace_info_t *out)
{
    if (!buf || !out || len < NVME_IDENTIFY_SIZE) {
        return NVME_CODEC_INVALID_ARGUMENT;
    }
    if (nsid == 0U || nsid == 0xFFFFFFFFU) {
        return NVME_CODEC_INVALID_ARGUMENT;
    }
    zero_bytes(out, sizeof(*out));
    uint64_t nsze = nvme_le64_get(buf + NVME_ID_NS_NSZE);
    uint64_t ncap = nvme_le64_get(buf + NVME_ID_NS_NCAP);
    uint64_t nuse = nvme_le64_get(buf + NVME_ID_NS_NUSE);
    if (nsze == 0U || ncap < nsze || nuse > nsze) {
        return NVME_CODEC_INVALID_ARGUMENT;
    }
    uint8_t nlbaf = buf[NVME_ID_NS_NLBAF];
    uint8_t flbas = buf[NVME_ID_NS_FLBAS];
    if ((uint32_t)nlbaf >= NVME_MAX_LBA_FORMATS) {
        return NVME_CODEC_INVALID_ARGUMENT;
    }
    if ((flbas & 0xE0U) != 0U) {
        return NVME_CODEC_INVALID_ARGUMENT;
    }
    uint8_t active = (uint8_t)(flbas & 0x0FU);
    if (active > nlbaf) {
        return NVME_CODEC_INVALID_ARGUMENT;
    }
    out->nsid = nsid;
    out->nsze = nsze;
    out->ncap = ncap;
    out->nuse = nuse;
    out->nlbaf = nlbaf;
    out->flbas = flbas;
    out->active_lba_format = active;
    out->lba_format_count = (uint8_t)(nlbaf + 1U);

    uint32_t i;
    for (i = 0U; i <= (uint32_t)nlbaf; ++i) {
        const uint8_t *p = buf + NVME_ID_NS_LBAF + (i * 4U);
        uint32_t raw = nvme_le32_get(p);
        if ((raw & 0xFC000000U) != 0U) {
            zero_bytes(out, sizeof(*out));
            return NVME_CODEC_INVALID_ARGUMENT;
        }
        nvme_lba_format_t *fmt = &out->lba_formats[i];
        fmt->metadata_size = (uint16_t)(raw & 0xFFFFU);
        fmt->lba_data_size = (uint8_t)((raw >> 16) & 0xFFU);
        fmt->relative_performance = (uint8_t)((raw >> 24) & 0x03U);
        fmt->supported = fmt->lba_data_size >= 9U && fmt->lba_data_size <= 12U;
        if (fmt->lba_data_size <= 16U) {
            fmt->block_size = 1U << fmt->lba_data_size;
        } else {
            fmt->block_size = 0U;
            fmt->supported = false;
        }
    }
    nvme_lba_format_t *active_fmt = &out->lba_formats[active];
    if (!active_fmt->supported || active_fmt->block_size < 512U) {
        zero_bytes(out, sizeof(*out));
        return NVME_CODEC_UNSUPPORTED;
    }
    out->logical_block_size = active_fmt->block_size;
    if (nsze > UINT64_MAX / (uint64_t)out->logical_block_size) {
        zero_bytes(out, sizeof(*out));
        return NVME_CODEC_OVERFLOW;
    }
    out->capacity_bytes = nsze * (uint64_t)out->logical_block_size;
    if (ctrl && ctrl->valid && page_size != 0U) {
        uint32_t max_bytes = 0U;
        nvme_codec_status_t st =
            nvme_controller_max_transfer_bytes(ctrl, page_size, &max_bytes);
        if (st != NVME_CODEC_OK) {
            zero_bytes(out, sizeof(*out));
            return st;
        }
        out->max_transfer_bytes = max_bytes;
    }
    out->valid = true;
    return NVME_CODEC_OK;
}

nvme_codec_status_t nvme_parse_ns_list(const uint8_t *buf, size_t len,
                                       uint32_t *out, size_t capacity,
                                       size_t *out_count)
{
    if (!buf || !out_count || len < 4U || (len % 4U) != 0U) {
        return NVME_CODEC_INVALID_ARGUMENT;
    }
    if (len > NVME_IDENTIFY_SIZE) {
        len = NVME_IDENTIFY_SIZE;
    }
    if (capacity > 0U && !out) {
        return NVME_CODEC_INVALID_ARGUMENT;
    }
    size_t limit = len / 4U;
    if (limit > (NVME_IDENTIFY_SIZE / 4U)) {
        limit = NVME_IDENTIFY_SIZE / 4U;
    }
    size_t count = 0U;
    size_t i;
    for (i = 0U; i < limit; ++i) {
        uint32_t nsid = nvme_le32_get(buf + (i * 4U));
        if (nsid == 0U) {
            break;
        }
        if (nsid == 0xFFFFFFFFU) {
            return NVME_CODEC_INVALID_ARGUMENT;
        }
        if (count >= capacity) {
            /* Bounded: never read or write past the caller's capacity. */
            *out_count = count + 1U;
            return NVME_CODEC_OUT_OF_RANGE;
        }
        size_t j;
        for (j = 0U; j < count; ++j) {
            if (out[j] == nsid) {
                return NVME_CODEC_INVALID_ARGUMENT;
            }
        }
        out[count] = nsid;
        ++count;
    }
    *out_count = count;
    return NVME_CODEC_OK;
}
