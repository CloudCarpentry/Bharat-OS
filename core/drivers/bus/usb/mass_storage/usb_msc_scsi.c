// SPDX-License-Identifier: MIT
#include <stdint.h>
#include "usb_msc_scsi.h"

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

static size_t trim_string(char *dst, size_t dst_size, const uint8_t *src, size_t src_len)
{
    size_t n = src_len;
    while (n > 0u && src[n - 1u] == (uint8_t)' ') {
        n--;
    }
    if (n >= dst_size) {
        n = dst_size - 1u;
    }
    for (size_t i = 0u; i < n; i++) {
        dst[i] = (char)src[i];
    }
    dst[n] = '\0';
    return n;
}

bool bh_usb_msc_scsi_block_size_valid(uint32_t block_size)
{
    return block_size == 512u || block_size == 1024u ||
           block_size == 2048u || block_size == 4096u;
}

/* ------------------------------------------------------------------------- */
/* CDB builders                                                              */
/* ------------------------------------------------------------------------- */

bh_usb_msc_status_t bh_usb_msc_scsi_build_inquiry(bool evpd, uint8_t page,
                                                  uint16_t alloc_len,
                                                  uint8_t out[16])
{
    if (out == NULL) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    zero_bytes(out, 16u);
    out[0] = BH_USB_MSC_SCSI_OP_INQUIRY;
    out[1] = evpd ? 0x01u : 0x00u;
    out[2] = page;
    bh_usb_msc_write_be16(out + 3u, alloc_len);
    return BH_USB_MSC_STATUS_OK;
}

bh_usb_msc_status_t bh_usb_msc_scsi_build_test_unit_ready(uint8_t out[16])
{
    if (out == NULL) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    zero_bytes(out, 16u);
    out[0] = BH_USB_MSC_SCSI_OP_TEST_UNIT_READY;
    return BH_USB_MSC_STATUS_OK;
}

bh_usb_msc_status_t bh_usb_msc_scsi_build_request_sense(bool desc,
                                                        uint8_t alloc_len,
                                                        uint8_t out[16])
{
    if (out == NULL) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    zero_bytes(out, 16u);
    out[0] = BH_USB_MSC_SCSI_OP_REQUEST_SENSE;
    out[1] = desc ? 0x01u : 0x00u;
    out[4] = alloc_len;
    return BH_USB_MSC_STATUS_OK;
}

bh_usb_msc_status_t bh_usb_msc_scsi_build_read_capacity10(uint8_t out[16])
{
    if (out == NULL) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    zero_bytes(out, 16u);
    out[0] = BH_USB_MSC_SCSI_OP_READ_CAPACITY10;
    return BH_USB_MSC_STATUS_OK;
}

bh_usb_msc_status_t bh_usb_msc_scsi_build_read_capacity16(uint32_t alloc_len,
                                                          uint8_t out[16])
{
    if (out == NULL || alloc_len < BH_USB_MSC_SCSI_READ_CAPACITY16_SIZE ||
        alloc_len > BH_USB_MSC_MAX_TRANSFER_BYTES) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    zero_bytes(out, 16u);
    out[0] = BH_USB_MSC_SCSI_OP_READ_CAPACITY16;
    out[1] = BH_USB_MSC_SCSI_SERVICE_ACTION_READ_CAPACITY16;
    bh_usb_msc_write_be32(out + 10u, alloc_len);
    return BH_USB_MSC_STATUS_OK;
}

bh_usb_msc_status_t bh_usb_msc_scsi_build_read10(uint32_t lba, uint16_t blocks,
                                                 uint8_t out[16])
{
    if (out == NULL || blocks == 0u) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    zero_bytes(out, 16u);
    out[0] = BH_USB_MSC_SCSI_OP_READ10;
    bh_usb_msc_write_be32(out + 2u, lba);
    bh_usb_msc_write_be16(out + 7u, blocks);
    return BH_USB_MSC_STATUS_OK;
}

bh_usb_msc_status_t bh_usb_msc_scsi_build_read16(uint64_t lba, uint32_t blocks,
                                                 uint8_t out[16])
{
    if (out == NULL || blocks == 0u) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    zero_bytes(out, 16u);
    out[0] = BH_USB_MSC_SCSI_OP_READ16;
    bh_usb_msc_write_be64(out + 2u, lba);
    bh_usb_msc_write_be32(out + 10u, blocks);
    return BH_USB_MSC_STATUS_OK;
}

bh_usb_msc_status_t bh_usb_msc_scsi_build_write10(uint32_t lba, uint16_t blocks,
                                                  uint8_t out[16])
{
    if (out == NULL || blocks == 0u) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    zero_bytes(out, 16u);
    out[0] = BH_USB_MSC_SCSI_OP_WRITE10;
    bh_usb_msc_write_be32(out + 2u, lba);
    bh_usb_msc_write_be16(out + 7u, blocks);
    return BH_USB_MSC_STATUS_OK;
}

bh_usb_msc_status_t bh_usb_msc_scsi_build_write16(uint64_t lba, uint32_t blocks,
                                                  uint8_t out[16])
{
    if (out == NULL || blocks == 0u) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    zero_bytes(out, 16u);
    out[0] = BH_USB_MSC_SCSI_OP_WRITE16;
    bh_usb_msc_write_be64(out + 2u, lba);
    bh_usb_msc_write_be32(out + 10u, blocks);
    return BH_USB_MSC_STATUS_OK;
}

bh_usb_msc_status_t bh_usb_msc_scsi_build_mode_sense6(uint8_t page, uint8_t alloc_len,
                                                      uint8_t out[16])
{
    if (out == NULL || alloc_len == 0u) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    zero_bytes(out, 16u);
    out[0] = BH_USB_MSC_SCSI_OP_MODE_SENSE6;
    out[2] = page;
    out[4] = alloc_len;
    return BH_USB_MSC_STATUS_OK;
}

bh_usb_msc_status_t bh_usb_msc_scsi_build_mode_sense10(uint8_t page, uint16_t alloc_len,
                                                       uint8_t out[16])
{
    if (out == NULL || alloc_len == 0u) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    zero_bytes(out, 16u);
    out[0] = BH_USB_MSC_SCSI_OP_MODE_SENSE10;
    out[2] = page;
    bh_usb_msc_write_be16(out + 7u, alloc_len);
    return BH_USB_MSC_STATUS_OK;
}

bh_usb_msc_status_t bh_usb_msc_scsi_build_synchronize_cache10(uint32_t lba,
                                                              uint16_t blocks,
                                                              uint8_t out[16])
{
    if (out == NULL) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    zero_bytes(out, 16u);
    out[0] = BH_USB_MSC_SCSI_OP_SYNCHRONIZE_CACHE10;
    bh_usb_msc_write_be32(out + 2u, lba);
    bh_usb_msc_write_be16(out + 7u, blocks);
    return BH_USB_MSC_STATUS_OK;
}

/* ------------------------------------------------------------------------- */
/* Response parsers                                                          */
/* ------------------------------------------------------------------------- */

bh_usb_msc_status_t bh_usb_msc_scsi_parse_inquiry(const uint8_t *buf, size_t len,
                                                  bh_usb_msc_scsi_inquiry_t *out)
{
    uint8_t qualifier;
    uint8_t dev_type;
    if (buf == NULL || out == NULL) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    if (len < BH_USB_MSC_SCSI_INQUIRY_SIZE) {
        return BH_USB_MSC_ERR_PROTOCOL;
    }
    qualifier = (uint8_t)((buf[0] >> 5) & 0x07u);
    dev_type = (uint8_t)(buf[0] & 0x1Fu);
    if (qualifier != 0u || (dev_type != 0x00u && dev_type != 0x05u)) {
        return BH_USB_MSC_ERR_UNSUPPORTED;
    }
    out->device_type = dev_type;
    out->removable = (buf[1] & 0x80u) != 0u;
    (void)trim_string(out->vendor, sizeof(out->vendor), buf + 8u, 8u);
    (void)trim_string(out->product, sizeof(out->product), buf + 16u, 16u);
    (void)trim_string(out->revision, sizeof(out->revision), buf + 32u, 4u);
    return BH_USB_MSC_STATUS_OK;
}

bh_usb_msc_status_t bh_usb_msc_scsi_parse_sense(const uint8_t *buf, size_t len,
                                                bh_usb_msc_scsi_sense_t *out)
{
    uint8_t response_code;
    if (buf == NULL || out == NULL) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    if (len < BH_USB_MSC_SCSI_REQUEST_SENSE_SIZE) {
        return BH_USB_MSC_ERR_PROTOCOL;
    }
    response_code = (uint8_t)(buf[0] & 0x7Fu);
    if (response_code != 0x70u && response_code != 0x71u) {
        return BH_USB_MSC_ERR_PROTOCOL;
    }
    out->valid = true;
    out->deferred = (response_code == 0x71u);
    out->sense_key = (uint8_t)(buf[2] & 0x0Fu);
    out->asc = buf[12];
    out->ascq = buf[13];
    return BH_USB_MSC_STATUS_OK;
}

static bh_usb_msc_status_t finish_capacity(uint64_t last_lba, uint32_t block_length,
                                           bh_usb_msc_scsi_capacity_t *out)
{
    uint64_t blocks;
    if (!bh_usb_msc_scsi_block_size_valid(block_length)) {
        return BH_USB_MSC_ERR_PROTOCOL;
    }
    if (last_lba == UINT64_MAX) {
        return BH_USB_MSC_ERR_OVERFLOW;
    }
    blocks = last_lba + 1u;
    if (blocks > UINT64_MAX / (uint64_t)block_length) {
        return BH_USB_MSC_ERR_OVERFLOW;
    }
    out->block_count = blocks;
    out->block_length = block_length;
    out->capacity_bytes = blocks * (uint64_t)block_length;
    return BH_USB_MSC_STATUS_OK;
}

bh_usb_msc_status_t bh_usb_msc_scsi_parse_read_capacity10(const uint8_t *buf, size_t len,
                                                          bh_usb_msc_scsi_capacity_t *out)
{
    uint32_t last_lba;
    uint32_t block_length;
    if (buf == NULL || out == NULL) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    if (len < BH_USB_MSC_SCSI_READ_CAPACITY10_SIZE) {
        return BH_USB_MSC_ERR_PROTOCOL;
    }
    last_lba = bh_usb_msc_read_be32(buf + 0u);
    block_length = bh_usb_msc_read_be32(buf + 4u);
    if (last_lba == UINT32_MAX) {
        /* Sentinel: capacity needs READ CAPACITY(16). */
        return BH_USB_MSC_ERR_OVERFLOW;
    }
    return finish_capacity((uint64_t)last_lba, block_length, out);
}

bh_usb_msc_status_t bh_usb_msc_scsi_parse_read_capacity16(const uint8_t *buf, size_t len,
                                                          bh_usb_msc_scsi_capacity_t *out)
{
    uint64_t last_lba;
    uint32_t block_length;
    if (buf == NULL || out == NULL) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    if (len < BH_USB_MSC_SCSI_READ_CAPACITY16_SIZE) {
        return BH_USB_MSC_ERR_PROTOCOL;
    }
    last_lba = bh_usb_msc_read_be64(buf + 0u);
    block_length = bh_usb_msc_read_be32(buf + 8u);
    return finish_capacity(last_lba, block_length, out);
}

static bh_usb_msc_status_t parse_mode_sense_common(const uint8_t *buf, size_t len,
                                                   size_t header_len, size_t bd_len_offset,
                                                   size_t bd_start,
                                                   bh_usb_msc_scsi_media_info_t *out)
{
    uint32_t declared;
    uint32_t bd_len;
    if (header_len == 4u) {
        declared = buf[0];
        bd_len = buf[3];
    } else {
        declared = bh_usb_msc_read_be16(buf + 0u);
        bd_len = bh_usb_msc_read_be16(buf + 6u);
    }
    if (len < header_len) {
        return BH_USB_MSC_ERR_PROTOCOL;
    }
    if ((uint64_t)declared + (uint64_t)((header_len == 4u) ? 1u : 2u) > (uint64_t)len) {
        return BH_USB_MSC_ERR_PROTOCOL;
    }
    (void)bd_len_offset;
    out->write_protected = (buf[header_len == 4u ? 2u : 3u] & 0x80u) != 0u;
    out->block_descriptor_valid = false;
    out->block_length = 0u;
    out->block_count = 0u;
    if (bd_len >= 8u) {
        if ((size_t)bd_len + header_len > len) {
            return BH_USB_MSC_ERR_PROTOCOL;
        }
        out->block_descriptor_valid = true;
        out->block_count = ((uint32_t)buf[bd_start + 1u] << 16) |
                           ((uint32_t)buf[bd_start + 2u] << 8) |
                           (uint32_t)buf[bd_start + 3u];
        out->block_length = ((uint32_t)buf[bd_start + 5u] << 16) |
                            ((uint32_t)buf[bd_start + 6u] << 8) |
                            (uint32_t)buf[bd_start + 7u];
    }
    return BH_USB_MSC_STATUS_OK;
}

bh_usb_msc_status_t bh_usb_msc_scsi_parse_mode_sense6(const uint8_t *buf, size_t len,
                                                      bh_usb_msc_scsi_media_info_t *out)
{
    if (buf == NULL || out == NULL) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    if (len < BH_USB_MSC_SCSI_MODE_SENSE6_SIZE) {
        return BH_USB_MSC_ERR_PROTOCOL;
    }
    return parse_mode_sense_common(buf, len, 4u, 3u, 4u, out);
}

bh_usb_msc_status_t bh_usb_msc_scsi_parse_mode_sense10(const uint8_t *buf, size_t len,
                                                       bh_usb_msc_scsi_media_info_t *out)
{
    if (buf == NULL || out == NULL) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    if (len < BH_USB_MSC_SCSI_MODE_SENSE10_SIZE) {
        return BH_USB_MSC_ERR_PROTOCOL;
    }
    return parse_mode_sense_common(buf, len, 8u, 6u, 8u, out);
}

/* ------------------------------------------------------------------------- */
/* Host high-level helpers                                                   */
/* ------------------------------------------------------------------------- */

static bh_usb_msc_status_t sense_to_status(const bh_usb_msc_scsi_sense_t *sense)
{
    if (!sense->valid) {
        return BH_USB_MSC_ERR_CHECK_CONDITION;
    }
    if (sense->sense_key == BH_USB_MSC_SCSI_SENSE_UNIT_ATTENTION) {
        return BH_USB_MSC_ERR_UNIT_ATTENTION;
    }
    if (sense->sense_key == BH_USB_MSC_SCSI_SENSE_NOT_READY) {
        if (sense->asc == 0x3Au) {
            return BH_USB_MSC_ERR_MEDIUM_NOT_PRESENT;
        }
        return BH_USB_MSC_ERR_NOT_READY;
    }
    if (sense->sense_key == BH_USB_MSC_SCSI_SENSE_DATA_PROTECT) {
        return BH_USB_MSC_ERR_WRITE_PROTECTED;
    }
    if (sense->sense_key == BH_USB_MSC_SCSI_SENSE_ILLEGAL_REQUEST &&
        sense->asc == 0x20u) {
        return BH_USB_MSC_ERR_UNSUPPORTED;
    }
    return BH_USB_MSC_ERR_CHECK_CONDITION;
}

static bh_usb_msc_status_t scsi_bot_start(bh_usb_msc_bot_t *bot, const bh_usb_msc_command_t *cmd)
{
    bh_usb_msc_status_t st = bh_usb_msc_bot_start(bot, cmd);
    if (st == BH_USB_MSC_STATUS_IN_PROGRESS) {
        return st;
    }
    if (st != BH_USB_MSC_STATUS_OK) {
        return st;
    }
    return BH_USB_MSC_STATUS_OK;
}

static bh_usb_msc_status_t fetch_sense_locked(bh_usb_msc_bot_t *bot, uint8_t lun,
                                              bh_usb_msc_scsi_sense_t *out)
{
    uint8_t cdb[16];
    uint8_t buf[BH_USB_MSC_SCSI_REQUEST_SENSE_SIZE];
    bh_usb_msc_command_t cmd;
    bh_usb_msc_status_t st;
    zero_bytes(buf, sizeof(buf));
    st = bh_usb_msc_scsi_build_request_sense(false, (uint8_t)sizeof(buf), cdb);
    if (st != BH_USB_MSC_STATUS_OK) {
        return st;
    }
    zero_bytes(&cmd, sizeof(cmd));
    cmd.lun = lun;
    cmd.cdb = cdb;
    cmd.cdb_length = 6u;
    cmd.data_direction = BH_USB_MSC_DIR_IN;
    cmd.data = buf;
    cmd.data_length = sizeof(buf);
    st = bh_usb_msc_bot_start(bot, &cmd);
    if (st == BH_USB_MSC_STATUS_IN_PROGRESS) {
        return st;
    }
    if (st != BH_USB_MSC_STATUS_OK) {
        return st;
    }
    return bh_usb_msc_scsi_parse_sense(buf, sizeof(buf), out);
}

static bh_usb_msc_status_t map_command_failure(bh_usb_msc_bot_t *bot, uint8_t lun,
                                               bh_usb_msc_status_t st)
{
    bh_usb_msc_scsi_sense_t sense;
    bh_usb_msc_status_t sst;
    if (st == BH_USB_MSC_STATUS_IN_PROGRESS) {
        return st;
    }
    if (st == BH_USB_MSC_STATUS_OK) {
        return st;
    }
    if (st != BH_USB_MSC_ERR_FAILED) {
        return st;
    }
    sst = fetch_sense_locked(bot, lun, &sense);
    if (sst == BH_USB_MSC_STATUS_IN_PROGRESS) {
        return sst;
    }
    if (sst != BH_USB_MSC_STATUS_OK) {
        return BH_USB_MSC_ERR_CHECK_CONDITION;
    }
    return sense_to_status(&sense);
}

bh_usb_msc_status_t bh_usb_msc_scsi_test_unit_ready(bh_usb_msc_bot_t *bot, uint8_t lun)
{
    uint8_t cdb[16];
    bh_usb_msc_command_t cmd;
    bh_usb_msc_status_t st;
    if (bot == NULL) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    st = bh_usb_msc_scsi_build_test_unit_ready(cdb);
    if (st != BH_USB_MSC_STATUS_OK) {
        return st;
    }
    zero_bytes(&cmd, sizeof(cmd));
    cmd.lun = lun;
    cmd.cdb = cdb;
    cmd.cdb_length = 6u;
    cmd.data_direction = BH_USB_MSC_DIR_NONE;
    st = scsi_bot_start(bot, &cmd);
    return map_command_failure(bot, lun, st);
}

bh_usb_msc_status_t bh_usb_msc_scsi_request_sense(bh_usb_msc_bot_t *bot, uint8_t lun,
                                                  bh_usb_msc_scsi_sense_t *out)
{
    uint8_t cdb[16];
    uint8_t buf[BH_USB_MSC_SCSI_REQUEST_SENSE_SIZE];
    bh_usb_msc_command_t cmd;
    bh_usb_msc_status_t st;
    if (bot == NULL || out == NULL) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    st = bh_usb_msc_scsi_build_request_sense(false, (uint8_t)sizeof(buf), cdb);
    if (st != BH_USB_MSC_STATUS_OK) {
        return st;
    }
    zero_bytes(buf, sizeof(buf));
    zero_bytes(&cmd, sizeof(cmd));
    cmd.lun = lun;
    cmd.cdb = cdb;
    cmd.cdb_length = 6u;
    cmd.data_direction = BH_USB_MSC_DIR_IN;
    cmd.data = buf;
    cmd.data_length = sizeof(buf);
    st = bh_usb_msc_bot_start(bot, &cmd);
    if (st == BH_USB_MSC_STATUS_IN_PROGRESS) {
        return st;
    }
    if (st != BH_USB_MSC_STATUS_OK) {
        return st;
    }
    return bh_usb_msc_scsi_parse_sense(buf, sizeof(buf), out);
}

bh_usb_msc_status_t bh_usb_msc_scsi_inquiry(bh_usb_msc_bot_t *bot, uint8_t lun,
                                            bh_usb_msc_scsi_inquiry_t *out)
{
    uint8_t cdb[16];
    uint8_t buf[BH_USB_MSC_SCSI_INQUIRY_SIZE];
    bh_usb_msc_command_t cmd;
    bh_usb_msc_status_t st;
    if (bot == NULL || out == NULL) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    st = bh_usb_msc_scsi_build_inquiry(false, 0u, (uint16_t)sizeof(buf), cdb);
    if (st != BH_USB_MSC_STATUS_OK) {
        return st;
    }
    zero_bytes(buf, sizeof(buf));
    zero_bytes(&cmd, sizeof(cmd));
    cmd.lun = lun;
    cmd.cdb = cdb;
    cmd.cdb_length = 6u;
    cmd.data_direction = BH_USB_MSC_DIR_IN;
    cmd.data = buf;
    cmd.data_length = sizeof(buf);
    st = bh_usb_msc_bot_start(bot, &cmd);
    if (st == BH_USB_MSC_STATUS_IN_PROGRESS) {
        return st;
    }
    if (st != BH_USB_MSC_STATUS_OK) {
        return map_command_failure(bot, lun, st);
    }
    return bh_usb_msc_scsi_parse_inquiry(buf, sizeof(buf), out);
}

bh_usb_msc_status_t bh_usb_msc_scsi_read_capacity10(bh_usb_msc_bot_t *bot, uint8_t lun,
                                                    bh_usb_msc_scsi_capacity_t *out)
{
    uint8_t cdb[16];
    uint8_t buf[BH_USB_MSC_SCSI_READ_CAPACITY10_SIZE];
    bh_usb_msc_command_t cmd;
    bh_usb_msc_status_t st;
    if (bot == NULL || out == NULL) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    st = bh_usb_msc_scsi_build_read_capacity10(cdb);
    if (st != BH_USB_MSC_STATUS_OK) {
        return st;
    }
    zero_bytes(buf, sizeof(buf));
    zero_bytes(&cmd, sizeof(cmd));
    cmd.lun = lun;
    cmd.cdb = cdb;
    cmd.cdb_length = 10u;
    cmd.data_direction = BH_USB_MSC_DIR_IN;
    cmd.data = buf;
    cmd.data_length = sizeof(buf);
    st = bh_usb_msc_bot_start(bot, &cmd);
    if (st == BH_USB_MSC_STATUS_IN_PROGRESS) {
        return st;
    }
    if (st != BH_USB_MSC_STATUS_OK) {
        return map_command_failure(bot, lun, st);
    }
    return bh_usb_msc_scsi_parse_read_capacity10(buf, sizeof(buf), out);
}

bh_usb_msc_status_t bh_usb_msc_scsi_read_capacity16(bh_usb_msc_bot_t *bot, uint8_t lun,
                                                    bh_usb_msc_scsi_capacity_t *out)
{
    uint8_t cdb[16];
    uint8_t buf[BH_USB_MSC_SCSI_READ_CAPACITY16_SIZE];
    bh_usb_msc_command_t cmd;
    bh_usb_msc_status_t st;
    if (bot == NULL || out == NULL) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    st = bh_usb_msc_scsi_build_read_capacity16((uint32_t)sizeof(buf), cdb);
    if (st != BH_USB_MSC_STATUS_OK) {
        return st;
    }
    zero_bytes(buf, sizeof(buf));
    zero_bytes(&cmd, sizeof(cmd));
    cmd.lun = lun;
    cmd.cdb = cdb;
    cmd.cdb_length = 16u;
    cmd.data_direction = BH_USB_MSC_DIR_IN;
    cmd.data = buf;
    cmd.data_length = sizeof(buf);
    st = bh_usb_msc_bot_start(bot, &cmd);
    if (st == BH_USB_MSC_STATUS_IN_PROGRESS) {
        return st;
    }
    if (st != BH_USB_MSC_STATUS_OK) {
        return map_command_failure(bot, lun, st);
    }
    return bh_usb_msc_scsi_parse_read_capacity16(buf, sizeof(buf), out);
}

bh_usb_msc_status_t bh_usb_msc_scsi_read_capacity(bh_usb_msc_bot_t *bot, uint8_t lun,
                                                  bh_usb_msc_scsi_capacity_t *out)
{
    bh_usb_msc_status_t st;
    if (bot == NULL || out == NULL) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    st = bh_usb_msc_scsi_read_capacity10(bot, lun, out);
    if (st == BH_USB_MSC_ERR_OVERFLOW || st == BH_USB_MSC_ERR_UNSUPPORTED) {
        return bh_usb_msc_scsi_read_capacity16(bot, lun, out);
    }
    return st;
}

static bool validate_block_transfer(uint64_t lba, uint32_t blocks, uint32_t block_size,
                                    uint8_t *buf, size_t len, size_t *out_bytes)
{
    uint64_t bytes;
    if (!bh_usb_msc_scsi_block_size_valid(block_size) || blocks == 0u ||
        buf == NULL || len == 0u) {
        return false;
    }
    bytes = (uint64_t)blocks * (uint64_t)block_size;
    if (bytes > (uint64_t)BH_USB_MSC_MAX_TRANSFER_BYTES || bytes != (uint64_t)len) {
        return false;
    }
    if (lba > UINT64_MAX - (uint64_t)blocks) {
        return false;
    }
    *out_bytes = (size_t)bytes;
    return true;
}

bh_usb_msc_status_t bh_usb_msc_scsi_read_blocks(bh_usb_msc_bot_t *bot, uint8_t lun,
                                                uint64_t lba, uint32_t blocks,
                                                uint32_t block_size, uint8_t *buf,
                                                size_t len)
{
    uint8_t cdb[16];
    bh_usb_msc_command_t cmd;
    bh_usb_msc_status_t st;
    size_t bytes = 0u;
    uint8_t cdb_len;
    if (bot == NULL || !validate_block_transfer(lba, blocks, block_size, buf, len, &bytes)) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    if (lba <= UINT32_MAX && blocks <= UINT16_MAX) {
        st = bh_usb_msc_scsi_build_read10((uint32_t)lba, (uint16_t)blocks, cdb);
        cdb_len = 10u;
    } else {
        st = bh_usb_msc_scsi_build_read16(lba, blocks, cdb);
        cdb_len = 16u;
    }
    if (st != BH_USB_MSC_STATUS_OK) {
        return st;
    }
    zero_bytes(&cmd, sizeof(cmd));
    cmd.lun = lun;
    cmd.cdb = cdb;
    cmd.cdb_length = cdb_len;
    cmd.data_direction = BH_USB_MSC_DIR_IN;
    cmd.data = buf;
    cmd.data_length = bytes;
    st = bh_usb_msc_bot_start(bot, &cmd);
    return map_command_failure(bot, lun, st);
}

bh_usb_msc_status_t bh_usb_msc_scsi_write_blocks(bh_usb_msc_bot_t *bot, uint8_t lun,
                                                 uint64_t lba, uint32_t blocks,
                                                 uint32_t block_size, const uint8_t *buf,
                                                 size_t len)
{
    uint8_t cdb[16];
    bh_usb_msc_command_t cmd;
    bh_usb_msc_status_t st;
    size_t bytes = 0u;
    uint8_t cdb_len;
    if (bot == NULL || !validate_block_transfer(lba, blocks, block_size,
                                                (uint8_t *)(uintptr_t)buf, len, &bytes)) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    if (lba <= UINT32_MAX && blocks <= UINT16_MAX) {
        st = bh_usb_msc_scsi_build_write10((uint32_t)lba, (uint16_t)blocks, cdb);
        cdb_len = 10u;
    } else {
        st = bh_usb_msc_scsi_build_write16(lba, blocks, cdb);
        cdb_len = 16u;
    }
    if (st != BH_USB_MSC_STATUS_OK) {
        return st;
    }
    zero_bytes(&cmd, sizeof(cmd));
    cmd.lun = lun;
    cmd.cdb = cdb;
    cmd.cdb_length = cdb_len;
    cmd.data_direction = BH_USB_MSC_DIR_OUT;
    cmd.data = (uint8_t *)(uintptr_t)buf;
    cmd.data_length = bytes;
    st = bh_usb_msc_bot_start(bot, &cmd);
    return map_command_failure(bot, lun, st);
}

bh_usb_msc_status_t bh_usb_msc_scsi_mode_sense(bh_usb_msc_bot_t *bot, uint8_t lun,
                                               bh_usb_msc_scsi_media_info_t *out)
{
    uint8_t cdb[16];
    uint8_t buf[BH_USB_MSC_SCSI_MODE_SENSE6_SIZE];
    bh_usb_msc_command_t cmd;
    bh_usb_msc_status_t st;
    if (bot == NULL || out == NULL) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    st = bh_usb_msc_scsi_build_mode_sense6(0x3Fu, (uint8_t)sizeof(buf), cdb);
    if (st != BH_USB_MSC_STATUS_OK) {
        return st;
    }
    zero_bytes(buf, sizeof(buf));
    zero_bytes(&cmd, sizeof(cmd));
    cmd.lun = lun;
    cmd.cdb = cdb;
    cmd.cdb_length = 6u;
    cmd.data_direction = BH_USB_MSC_DIR_IN;
    cmd.data = buf;
    cmd.data_length = sizeof(buf);
    st = bh_usb_msc_bot_start(bot, &cmd);
    if (st == BH_USB_MSC_STATUS_IN_PROGRESS) {
        return st;
    }
    if (st != BH_USB_MSC_STATUS_OK) {
        return map_command_failure(bot, lun, st);
    }
    return bh_usb_msc_scsi_parse_mode_sense6(buf, sizeof(buf), out);
}

bh_usb_msc_status_t bh_usb_msc_scsi_synchronize_cache(bh_usb_msc_bot_t *bot, uint8_t lun,
                                                      uint64_t lba, uint32_t blocks)
{
    uint8_t cdb[16];
    bh_usb_msc_command_t cmd;
    bh_usb_msc_status_t st;
    uint32_t lba10;
    uint16_t blocks10;
    if (bot == NULL || blocks > UINT16_MAX) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    lba10 = (lba > UINT32_MAX) ? UINT32_MAX : (uint32_t)lba;
    blocks10 = (uint16_t)blocks;
    st = bh_usb_msc_scsi_build_synchronize_cache10(lba10, blocks10, cdb);
    if (st != BH_USB_MSC_STATUS_OK) {
        return st;
    }
    zero_bytes(&cmd, sizeof(cmd));
    cmd.lun = lun;
    cmd.cdb = cdb;
    cmd.cdb_length = 10u;
    cmd.data_direction = BH_USB_MSC_DIR_NONE;
    st = bh_usb_msc_bot_start(bot, &cmd);
    return map_command_failure(bot, lun, st);
}

/* ------------------------------------------------------------------------- */
/* Device-side target reference                                              */
/* ------------------------------------------------------------------------- */

static size_t cdb_expected_length(uint8_t opcode)
{
    switch (opcode) {
    case BH_USB_MSC_SCSI_OP_TEST_UNIT_READY:
    case BH_USB_MSC_SCSI_OP_REQUEST_SENSE:
    case BH_USB_MSC_SCSI_OP_INQUIRY:
    case BH_USB_MSC_SCSI_OP_MODE_SENSE6:
        return 6u;
    case BH_USB_MSC_SCSI_OP_READ_CAPACITY10:
    case BH_USB_MSC_SCSI_OP_READ10:
    case BH_USB_MSC_SCSI_OP_WRITE10:
    case BH_USB_MSC_SCSI_OP_SYNCHRONIZE_CACHE10:
    case BH_USB_MSC_SCSI_OP_MODE_SENSE10:
        return 10u;
    case BH_USB_MSC_SCSI_OP_READ16:
    case BH_USB_MSC_SCSI_OP_WRITE16:
    case BH_USB_MSC_SCSI_OP_READ_CAPACITY16:
        return 16u;
    default:
        return 0u;
    }
}

static uint32_t cdb_u32_be(const uint8_t *p)
{
    return bh_usb_msc_read_be32(p);
}

static uint64_t cdb_u64_be(const uint8_t *p)
{
    return bh_usb_msc_read_be64(p);
}

static bool target_lun_valid(const bh_usb_msc_scsi_target_t *target, uint8_t lun)
{
    return lun <= target->max_lun && lun <= BH_USB_MSC_MAX_LUN;
}

bh_usb_msc_status_t bh_usb_msc_scsi_target_prepare(const bh_usb_msc_scsi_target_t *target,
                                                   uint8_t lun, const uint8_t *cdb,
                                                   size_t cdb_len,
                                                   bh_usb_msc_dir_t *out_direction,
                                                   size_t *out_transfer_bytes)
{
    uint8_t opcode;
    size_t need;
    if (target == NULL || cdb == NULL || out_direction == NULL || out_transfer_bytes == NULL) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    *out_direction = BH_USB_MSC_DIR_NONE;
    *out_transfer_bytes = 0u;
    if (!target_lun_valid(target, lun) || cdb_len == 0u) {
        return BH_USB_MSC_ERR_UNSUPPORTED;
    }
    opcode = cdb[0];
    need = cdb_expected_length(opcode);
    if (need == 0u || cdb_len < need) {
        return BH_USB_MSC_ERR_UNSUPPORTED;
    }
    switch (opcode) {
    case BH_USB_MSC_SCSI_OP_TEST_UNIT_READY:
    case BH_USB_MSC_SCSI_OP_SYNCHRONIZE_CACHE10:
        return BH_USB_MSC_STATUS_OK;
    case BH_USB_MSC_SCSI_OP_REQUEST_SENSE:
        if (cdb[1] != 0u && cdb[1] != 0x01u) {
            return BH_USB_MSC_ERR_UNSUPPORTED;
        }
        *out_direction = BH_USB_MSC_DIR_IN;
        *out_transfer_bytes = cdb[4];
        return BH_USB_MSC_STATUS_OK;
    case BH_USB_MSC_SCSI_OP_INQUIRY:
        *out_direction = BH_USB_MSC_DIR_IN;
        *out_transfer_bytes = bh_usb_msc_read_be16(cdb + 3u);
        return BH_USB_MSC_STATUS_OK;
    case BH_USB_MSC_SCSI_OP_MODE_SENSE6:
        *out_direction = BH_USB_MSC_DIR_IN;
        *out_transfer_bytes = cdb[4];
        return BH_USB_MSC_STATUS_OK;
    case BH_USB_MSC_SCSI_OP_MODE_SENSE10:
        *out_direction = BH_USB_MSC_DIR_IN;
        *out_transfer_bytes = bh_usb_msc_read_be16(cdb + 7u);
        return BH_USB_MSC_STATUS_OK;
    case BH_USB_MSC_SCSI_OP_READ_CAPACITY10:
        *out_direction = BH_USB_MSC_DIR_IN;
        *out_transfer_bytes = BH_USB_MSC_SCSI_READ_CAPACITY10_SIZE;
        return BH_USB_MSC_STATUS_OK;
    case BH_USB_MSC_SCSI_OP_READ_CAPACITY16:
        if ((cdb[1] & 0x1Fu) != BH_USB_MSC_SCSI_SERVICE_ACTION_READ_CAPACITY16) {
            return BH_USB_MSC_ERR_UNSUPPORTED;
        }
        *out_direction = BH_USB_MSC_DIR_IN;
        {
            uint32_t alloc = cdb_u32_be(cdb + 10u);
            *out_transfer_bytes = (alloc > BH_USB_MSC_SCSI_READ_CAPACITY16_SIZE) ?
                                      BH_USB_MSC_SCSI_READ_CAPACITY16_SIZE : (size_t)alloc;
        }
        return BH_USB_MSC_STATUS_OK;
    case BH_USB_MSC_SCSI_OP_READ10:
    case BH_USB_MSC_SCSI_OP_WRITE10: {
        uint16_t blocks = bh_usb_msc_read_be16(cdb + 7u);
        uint64_t bytes = (uint64_t)blocks * (uint64_t)target->block_size;
        *out_direction = (opcode == BH_USB_MSC_SCSI_OP_READ10) ?
                             BH_USB_MSC_DIR_IN : BH_USB_MSC_DIR_OUT;
        *out_transfer_bytes = (bytes <= ((size_t)-1)) ? (size_t)bytes : 0u;
        return BH_USB_MSC_STATUS_OK;
    }
    case BH_USB_MSC_SCSI_OP_READ16:
    case BH_USB_MSC_SCSI_OP_WRITE16: {
        uint32_t blocks = cdb_u32_be(cdb + 10u);
        uint64_t bytes = (uint64_t)blocks * (uint64_t)target->block_size;
        *out_direction = (opcode == BH_USB_MSC_SCSI_OP_READ16) ?
                             BH_USB_MSC_DIR_IN : BH_USB_MSC_DIR_OUT;
        *out_transfer_bytes = (bytes <= ((size_t)-1)) ? (size_t)bytes : 0u;
        return BH_USB_MSC_STATUS_OK;
    }
    default:
        return BH_USB_MSC_ERR_UNSUPPORTED;
    }
}

static void target_set_sense(bh_usb_msc_scsi_target_t *target, uint8_t key,
                             uint8_t asc, uint8_t ascq,
                             uint8_t *out_csw_status)
{
    target->sense_key = key;
    target->asc = asc;
    target->ascq = ascq;
    *out_csw_status = BH_USB_MSC_CSW_STATUS_FAILED;
}

static bool target_check_ready(bh_usb_msc_scsi_target_t *target, bool allow_unit_attention,
                               uint8_t *out_csw_status)
{
    if (target->unit_attention) {
        if (!allow_unit_attention) {
            target->unit_attention = false;
            target_set_sense(target, BH_USB_MSC_SCSI_SENSE_UNIT_ATTENTION,
                             0x28u, 0x00u, out_csw_status);
            return false;
        }
    }
    if (!target->medium_present) {
        target_set_sense(target, BH_USB_MSC_SCSI_SENSE_NOT_READY,
                         0x3Au, 0x00u, out_csw_status);
        return false;
    }
    if (target->not_ready) {
        target_set_sense(target, BH_USB_MSC_SCSI_SENSE_NOT_READY,
                         0x04u, 0x02u, out_csw_status);
        return false;
    }
    return true;
}

static void build_inquiry_response(const bh_usb_msc_scsi_target_t *target, uint8_t out[36])
{
    zero_bytes(out, 36u);
    out[0] = (uint8_t)(target->device_type & 0x1Fu);
    out[1] = target->removable ? 0x80u : 0x00u;
    out[2] = 0x05u; /* SPC-3 */
    out[3] = 0x02u;
    out[4] = 31u; /* additional length */
    for (size_t i = 0u; i < 8u; i++) {
        out[8u + i] = (uint8_t)target->vendor[i];
    }
    for (size_t i = 0u; i < 16u; i++) {
        out[16u + i] = (uint8_t)target->product[i];
    }
    for (size_t i = 0u; i < 4u; i++) {
        out[32u + i] = (uint8_t)target->revision[i];
    }
}

static void build_mode_sense6_response(const bh_usb_msc_scsi_target_t *target, uint8_t out[12])
{
    uint32_t blocks = (target->block_count > 0xFFFFFFu) ? 0xFFFFFFu :
                      (uint32_t)target->block_count;
    zero_bytes(out, 12u);
    out[0] = 11u; /* mode data length = total - 1 */
    out[1] = 0u;
    out[2] = target->write_protected ? 0x80u : 0x00u;
    out[3] = 8u; /* block descriptor length */
    bh_usb_msc_write_be24(out + 4u + 1u, blocks);
    bh_usb_msc_write_be24(out + 4u + 5u, target->block_size);
}

static void build_mode_sense10_response(const bh_usb_msc_scsi_target_t *target, uint8_t out[16])
{
    uint32_t blocks = (target->block_count > 0xFFFFFFu) ? 0xFFFFFFu :
                      (uint32_t)target->block_count;
    zero_bytes(out, 16u);
    bh_usb_msc_write_be16(out + 0u, 14u); /* mode data length = total - 2 */
    out[2] = 0u;
    out[3] = target->write_protected ? 0x80u : 0x00u;
    bh_usb_msc_write_be16(out + 6u, 8u);
    bh_usb_msc_write_be24(out + 8u + 1u, blocks);
    bh_usb_msc_write_be24(out + 8u + 5u, target->block_size);
}

static void build_request_sense_response(const bh_usb_msc_scsi_target_t *target, uint8_t out[18])
{
    zero_bytes(out, 18u);
    out[0] = 0x70u; /* current error, fixed format */
    out[2] = (uint8_t)(target->sense_key & 0x0Fu);
    out[7] = 10u; /* additional length */
    out[12] = target->asc;
    out[13] = target->ascq;
}

static bool target_block_range(const bh_usb_msc_scsi_target_t *target, uint64_t lba,
                               uint32_t blocks, size_t *out_bytes)
{
    uint64_t bytes;
    if (!bh_usb_msc_scsi_block_size_valid(target->block_size) || blocks == 0u) {
        return false;
    }
    if (lba >= target->block_count || (uint64_t)blocks > target->block_count - lba) {
        return false;
    }
    bytes = (uint64_t)blocks * (uint64_t)target->block_size;
    if (bytes > (uint64_t)((size_t)-1) || bytes > (uint64_t)BH_USB_MSC_MAX_TRANSFER_BYTES) {
        return false;
    }
    *out_bytes = (size_t)bytes;
    return true;
}

bh_usb_msc_status_t bh_usb_msc_scsi_target_execute(bh_usb_msc_scsi_target_t *target,
                                                   uint8_t lun, const uint8_t *cdb,
                                                   size_t cdb_len, uint8_t *data,
                                                   size_t data_length,
                                                   size_t *out_data_length,
                                                   bh_usb_msc_dir_t *out_direction,
                                                   uint8_t *out_csw_status)
{
    uint8_t opcode;
    size_t need;
    if (target == NULL || cdb == NULL || out_data_length == NULL ||
        out_direction == NULL || out_csw_status == NULL) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    *out_data_length = 0u;
    *out_direction = BH_USB_MSC_DIR_NONE;
    *out_csw_status = BH_USB_MSC_CSW_STATUS_PASSED;
    if (cdb_len == 0u || !target_lun_valid(target, lun)) {
        target_set_sense(target, BH_USB_MSC_SCSI_SENSE_ILLEGAL_REQUEST,
                         0x25u, 0x00u, out_csw_status);
        return BH_USB_MSC_STATUS_OK;
    }
    opcode = cdb[0];
    need = cdb_expected_length(opcode);
    if (need == 0u) {
        target_set_sense(target, BH_USB_MSC_SCSI_SENSE_ILLEGAL_REQUEST,
                         0x20u, 0x00u, out_csw_status);
        return BH_USB_MSC_STATUS_OK;
    }
    if (cdb_len < need) {
        target_set_sense(target, BH_USB_MSC_SCSI_SENSE_ILLEGAL_REQUEST,
                         0x24u, 0x00u, out_csw_status);
        return BH_USB_MSC_STATUS_OK;
    }

    switch (opcode) {
    case BH_USB_MSC_SCSI_OP_TEST_UNIT_READY:
        (void)target_check_ready(target, false, out_csw_status);
        return BH_USB_MSC_STATUS_OK;

    case BH_USB_MSC_SCSI_OP_REQUEST_SENSE: {
        uint8_t resp[18];
        size_t n;
        if (cdb[1] != 0u && cdb[1] != 0x01u) {
            target_set_sense(target, BH_USB_MSC_SCSI_SENSE_ILLEGAL_REQUEST,
                             0x24u, 0x00u, out_csw_status);
            return BH_USB_MSC_STATUS_OK;
        }
        build_request_sense_response(target, resp);
        target->sense_key = 0u;
        target->asc = 0u;
        target->ascq = 0u;
        n = (data_length < sizeof(resp)) ? data_length : sizeof(resp);
        if (n > 0u) {
            if (data == NULL) {
                target_set_sense(target, BH_USB_MSC_SCSI_SENSE_ILLEGAL_REQUEST,
                                 0x24u, 0x00u, out_csw_status);
                return BH_USB_MSC_STATUS_OK;
            }
            copy_bytes(data, resp, n);
        }
        *out_direction = BH_USB_MSC_DIR_IN;
        *out_data_length = n;
        return BH_USB_MSC_STATUS_OK;
    }

    case BH_USB_MSC_SCSI_OP_INQUIRY: {
        uint8_t resp[36];
        size_t n;
        if ((cdb[1] & 0xFEu) != 0u || cdb[2] != 0u) {
            target_set_sense(target, BH_USB_MSC_SCSI_SENSE_ILLEGAL_REQUEST,
                             0x24u, 0x00u, out_csw_status);
            return BH_USB_MSC_STATUS_OK;
        }
        build_inquiry_response(target, resp);
        n = (data_length < sizeof(resp)) ? data_length : sizeof(resp);
        if (n > 0u) {
            if (data == NULL) {
                target_set_sense(target, BH_USB_MSC_SCSI_SENSE_ILLEGAL_REQUEST,
                                 0x24u, 0x00u, out_csw_status);
                return BH_USB_MSC_STATUS_OK;
            }
            copy_bytes(data, resp, n);
        }
        *out_direction = BH_USB_MSC_DIR_IN;
        *out_data_length = n;
        return BH_USB_MSC_STATUS_OK;
    }

    case BH_USB_MSC_SCSI_OP_READ_CAPACITY10: {
        uint8_t resp[8];
        uint32_t last;
        if (!target_check_ready(target, false, out_csw_status)) {
            return BH_USB_MSC_STATUS_OK;
        }
        if (data == NULL || data_length < sizeof(resp)) {
            target_set_sense(target, BH_USB_MSC_SCSI_SENSE_ILLEGAL_REQUEST,
                             0x24u, 0x00u, out_csw_status);
            return BH_USB_MSC_STATUS_OK;
        }
        if (target->block_count == 0u) {
            last = 0u;
        } else if (target->block_count - 1u > UINT32_MAX) {
            last = UINT32_MAX;
        } else {
            last = (uint32_t)(target->block_count - 1u);
        }
        bh_usb_msc_write_be32(resp + 0u, last);
        bh_usb_msc_write_be32(resp + 4u, target->block_size);
        copy_bytes(data, resp, sizeof(resp));
        *out_direction = BH_USB_MSC_DIR_IN;
        *out_data_length = sizeof(resp);
        return BH_USB_MSC_STATUS_OK;
    }

    case BH_USB_MSC_SCSI_OP_READ_CAPACITY16: {
        uint8_t resp[32];
        uint64_t last;
        if ((cdb[1] & 0x1Fu) != BH_USB_MSC_SCSI_SERVICE_ACTION_READ_CAPACITY16) {
            target_set_sense(target, BH_USB_MSC_SCSI_SENSE_ILLEGAL_REQUEST,
                             0x24u, 0x00u, out_csw_status);
            return BH_USB_MSC_STATUS_OK;
        }
        if (!target_check_ready(target, false, out_csw_status)) {
            return BH_USB_MSC_STATUS_OK;
        }
        if (data == NULL || data_length < sizeof(resp)) {
            target_set_sense(target, BH_USB_MSC_SCSI_SENSE_ILLEGAL_REQUEST,
                             0x24u, 0x00u, out_csw_status);
            return BH_USB_MSC_STATUS_OK;
        }
        last = (target->block_count == 0u) ? 0u : target->block_count - 1u;
        zero_bytes(resp, sizeof(resp));
        bh_usb_msc_write_be64(resp + 0u, last);
        bh_usb_msc_write_be32(resp + 8u, target->block_size);
        copy_bytes(data, resp, sizeof(resp));
        *out_direction = BH_USB_MSC_DIR_IN;
        *out_data_length = sizeof(resp);
        return BH_USB_MSC_STATUS_OK;
    }

    case BH_USB_MSC_SCSI_OP_MODE_SENSE6:
    case BH_USB_MSC_SCSI_OP_MODE_SENSE10: {
        uint8_t resp[16];
        size_t resp_len;
        size_t n;
        uint8_t page = cdb[2];
        if (page != 0x3Fu && page != 0x00u) {
            target_set_sense(target, BH_USB_MSC_SCSI_SENSE_ILLEGAL_REQUEST,
                             0x24u, 0x00u, out_csw_status);
            return BH_USB_MSC_STATUS_OK;
        }
        if (!target_check_ready(target, false, out_csw_status)) {
            return BH_USB_MSC_STATUS_OK;
        }
        if (opcode == BH_USB_MSC_SCSI_OP_MODE_SENSE6) {
            build_mode_sense6_response(target, resp);
            resp_len = sizeof(resp);
        } else {
            build_mode_sense10_response(target, resp);
            resp_len = sizeof(resp);
        }
        n = (data_length < resp_len) ? data_length : resp_len;
        if (n > 0u) {
            if (data == NULL) {
                target_set_sense(target, BH_USB_MSC_SCSI_SENSE_ILLEGAL_REQUEST,
                                 0x24u, 0x00u, out_csw_status);
                return BH_USB_MSC_STATUS_OK;
            }
            copy_bytes(data, resp, n);
        }
        *out_direction = BH_USB_MSC_DIR_IN;
        *out_data_length = n;
        return BH_USB_MSC_STATUS_OK;
    }

    case BH_USB_MSC_SCSI_OP_READ10:
    case BH_USB_MSC_SCSI_OP_READ16: {
        uint64_t lba;
        uint32_t blocks;
        size_t bytes = 0u;
        if (!target_check_ready(target, false, out_csw_status)) {
            return BH_USB_MSC_STATUS_OK;
        }
        if (opcode == BH_USB_MSC_SCSI_OP_READ10) {
            lba = cdb_u32_be(cdb + 2u);
            blocks = bh_usb_msc_read_be16(cdb + 7u);
        } else {
            lba = cdb_u64_be(cdb + 2u);
            blocks = cdb_u32_be(cdb + 10u);
        }
        if (!target_block_range(target, lba, blocks, &bytes)) {
            target_set_sense(target, BH_USB_MSC_SCSI_SENSE_ILLEGAL_REQUEST,
                             0x21u, 0x00u, out_csw_status);
            return BH_USB_MSC_STATUS_OK;
        }
        if (data == NULL || data_length < bytes) {
            target_set_sense(target, BH_USB_MSC_SCSI_SENSE_ILLEGAL_REQUEST,
                             0x24u, 0x00u, out_csw_status);
            return BH_USB_MSC_STATUS_OK;
        }
        if (target->ops.read_blocks == NULL ||
            target->ops.read_blocks(target->ops.ctx, lba, blocks, data, bytes) !=
                BH_USB_MSC_STATUS_OK) {
            target_set_sense(target, BH_USB_MSC_SCSI_SENSE_MEDIUM_ERROR,
                             0x11u, 0x00u, out_csw_status);
            return BH_USB_MSC_STATUS_OK;
        }
        *out_direction = BH_USB_MSC_DIR_IN;
        *out_data_length = bytes;
        return BH_USB_MSC_STATUS_OK;
    }

    case BH_USB_MSC_SCSI_OP_WRITE10:
    case BH_USB_MSC_SCSI_OP_WRITE16: {
        uint64_t lba;
        uint32_t blocks;
        size_t bytes = 0u;
        if (!target_check_ready(target, false, out_csw_status)) {
            return BH_USB_MSC_STATUS_OK;
        }
        if (target->write_protected) {
            target_set_sense(target, BH_USB_MSC_SCSI_SENSE_DATA_PROTECT,
                             0x27u, 0x00u, out_csw_status);
            return BH_USB_MSC_STATUS_OK;
        }
        if (opcode == BH_USB_MSC_SCSI_OP_WRITE10) {
            lba = cdb_u32_be(cdb + 2u);
            blocks = bh_usb_msc_read_be16(cdb + 7u);
        } else {
            lba = cdb_u64_be(cdb + 2u);
            blocks = cdb_u32_be(cdb + 10u);
        }
        if (!target_block_range(target, lba, blocks, &bytes)) {
            target_set_sense(target, BH_USB_MSC_SCSI_SENSE_ILLEGAL_REQUEST,
                             0x21u, 0x00u, out_csw_status);
            return BH_USB_MSC_STATUS_OK;
        }
        if (data == NULL || data_length < bytes) {
            target_set_sense(target, BH_USB_MSC_SCSI_SENSE_ILLEGAL_REQUEST,
                             0x1Au, 0x00u, out_csw_status);
            return BH_USB_MSC_STATUS_OK;
        }
        if (target->ops.write_blocks == NULL ||
            target->ops.write_blocks(target->ops.ctx, lba, blocks, data, bytes) !=
                BH_USB_MSC_STATUS_OK) {
            target_set_sense(target, BH_USB_MSC_SCSI_SENSE_MEDIUM_ERROR,
                             0x0Cu, 0x00u, out_csw_status);
            return BH_USB_MSC_STATUS_OK;
        }
        *out_direction = BH_USB_MSC_DIR_OUT;
        *out_data_length = bytes;
        return BH_USB_MSC_STATUS_OK;
    }

    case BH_USB_MSC_SCSI_OP_SYNCHRONIZE_CACHE10:
        if (!target_check_ready(target, false, out_csw_status)) {
            return BH_USB_MSC_STATUS_OK;
        }
        if (target->ops.synchronize_cache != NULL &&
            target->ops.synchronize_cache(target->ops.ctx) != BH_USB_MSC_STATUS_OK) {
            target_set_sense(target, BH_USB_MSC_SCSI_SENSE_MEDIUM_ERROR,
                             0x11u, 0x00u, out_csw_status);
            return BH_USB_MSC_STATUS_OK;
        }
        return BH_USB_MSC_STATUS_OK;

    default:
        target_set_sense(target, BH_USB_MSC_SCSI_SENSE_ILLEGAL_REQUEST,
                         0x20u, 0x00u, out_csw_status);
        return BH_USB_MSC_STATUS_OK;
    }
}
