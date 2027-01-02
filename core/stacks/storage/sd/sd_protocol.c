/* SPDX-License-Identifier: MIT */
#include "bharat/stacks/storage/sd_protocol.h"

#include <lib/base/string.h>

#if BH_STORAGE_ENABLE_SD

/* ------------------------------------------------------------------ */
/* CRC and command framing                                             */
/* ------------------------------------------------------------------ */

uint8_t bh_sd_crc7(const uint8_t *data, size_t len) {
    uint8_t crc = 0U;
    if (!data) return 0U;
    for (size_t i = 0U; i < len; ++i) {
        uint8_t byte = data[i];
        for (uint8_t bit = 0U; bit < 8U; ++bit) {
            uint8_t in = (uint8_t)((byte >> (7U - bit)) & 1U);
            uint8_t top = (uint8_t)((crc >> 6U) & 1U);
            crc = (uint8_t)((crc << 1U) & 0x7FU);
            if ((uint8_t)(top ^ in) != 0U) {
                crc ^= 0x09U; /* x^3 + 1, x^7 is implicit */
            }
        }
    }
    return (uint8_t)(crc & 0x7FU);
}

uint16_t bh_sd_crc16(const uint8_t *data, size_t len) {
    uint16_t crc = 0U;
    if (!data) return 0U;
    for (size_t i = 0U; i < len; ++i) {
        crc ^= (uint16_t)((uint16_t)data[i] << 8U);
        for (uint8_t bit = 0U; bit < 8U; ++bit) {
            if ((crc & 0x8000U) != 0U) {
                crc = (uint16_t)((uint16_t)(crc << 1U) ^ 0x1021U);
            } else {
                crc = (uint16_t)(crc << 1U);
            }
        }
    }
    return crc;
}

bool bh_sd_crc16_check(const uint8_t *data, size_t len, uint16_t received) {
    return bh_sd_crc16(data, len) == received;
}

void bh_sd_command_encode(uint8_t index, uint32_t arg, uint8_t frame[6]) {
    if (!frame) return;
    frame[0] = (uint8_t)(0x40U | (index & 0x3FU));
    frame[1] = (uint8_t)((arg >> 24U) & 0xFFU);
    frame[2] = (uint8_t)((arg >> 16U) & 0xFFU);
    frame[3] = (uint8_t)((arg >> 8U) & 0xFFU);
    frame[4] = (uint8_t)(arg & 0xFFU);
    uint8_t crc = bh_sd_crc7(frame, 5U);
    frame[5] = (uint8_t)(((crc & 0x7FU) << 1U) | 1U);
}

/* ------------------------------------------------------------------ */
/* Response parsing                                                    */
/* ------------------------------------------------------------------ */

bh_sd_status_t bh_sd_parse_spi_r1(uint8_t raw, bh_sd_r1_t *out) {
    if (!out) return BH_SD_ERR_INVALID_ARGUMENT;
    memset(out, 0, sizeof(*out));
    if ((raw & 0x80U) != 0U) return BH_SD_ERR_UNEXPECTED_RESPONSE;
    out->raw = raw;
    out->idle = (raw & 0x01U) != 0U;
    out->erase_reset = (raw & 0x02U) != 0U;
    out->illegal_command = (raw & 0x04U) != 0U;
    out->com_crc_error = (raw & 0x08U) != 0U;
    out->erase_seq_error = (raw & 0x10U) != 0U;
    out->address_error = (raw & 0x20U) != 0U;
    out->parameter_error = (raw & 0x40U) != 0U;
    out->error = (raw & 0x7EU) != 0U;
    return BH_SD_OK;
}

bh_sd_status_t bh_sd_parse_native_r1(uint32_t raw, bh_sd_r1_t *out) {
    if (!out) return BH_SD_ERR_INVALID_ARGUMENT;
    memset(out, 0, sizeof(*out));
    out->raw = raw;
    out->idle = (raw & 0x00000001U) != 0U;
    out->ready_for_data = (raw & 0x00000100U) != 0U;
    out->app_cmd = (raw & 0x00000020U) != 0U;
    out->state = (uint8_t)((raw >> 9U) & 0x0FU);
    out->erase_reset = (raw & 0x00002000U) != 0U;
    out->write_protect = (raw & 0x04000000U) != 0U;
    out->card_locked = (raw & 0x02000000U) != 0U;
    out->com_crc_error = (raw & 0x00800000U) != 0U;
    out->illegal_command = (raw & 0x00400000U) != 0U;
    out->erase_seq_error = (raw & 0x10000000U) != 0U;
    out->parameter_error = ((raw & 0x20000000U) != 0U) || ((raw & 0x08000000U) != 0U);
    out->address_error = (raw & 0x40000000U) != 0U;
    out->out_of_range = (raw & 0x80000000U) != 0U;
    out->error = (raw & 0xFFF80000U) != 0U;
    return BH_SD_OK;
}

static bool payload_bytes(const uint8_t *p, uint32_t *out) {
    if (!p || !out) return false;
    *out = ((uint32_t)p[0] << 24U) |
           ((uint32_t)p[1] << 16U) |
           ((uint32_t)p[2] << 8U) |
           (uint32_t)p[3];
    return true;
}

bh_sd_status_t bh_sd_parse_spi_response(uint8_t cmd_index,
                                        bh_sd_rtype_t rtype,
                                        const uint8_t *raw,
                                        size_t len,
                                        bh_sd_response_t *out) {
    (void)cmd_index;
    if (!out) return BH_SD_ERR_INVALID_ARGUMENT;
    if (!raw && len > 0U) return BH_SD_ERR_INVALID_ARGUMENT;
    memset(out, 0, sizeof(*out));
    out->mode = BH_SD_MODE_SPI;
    out->rtype = rtype;

    if (rtype == BH_SD_RTYPE_NONE) return BH_SD_OK;
    if (len == 0U) return BH_SD_ERR_TIMEOUT;

    if (rtype == BH_SD_RTYPE_R2) {
        if (len < 17U) return BH_SD_ERR_UNEXPECTED_RESPONSE;
        if (raw[0] != 0x3FU) return BH_SD_ERR_UNEXPECTED_RESPONSE;
        if ((raw[16] & 0x01U) == 0U) return BH_SD_ERR_CRC;
        memcpy(out->payload, raw + 1U, 16U);
        out->has_payload = true;
        return BH_SD_OK;
    }

    bh_sd_status_t st = bh_sd_parse_spi_r1(raw[0], &out->r1);
    if (st != BH_SD_OK) return st;

    if (rtype == BH_SD_RTYPE_R1 || rtype == BH_SD_RTYPE_R1B) {
        return BH_SD_OK;
    }

    /* R3, R6 and R7 carry one R1 byte and four payload bytes. A card that
     * rejects CMD8 before initialization answers with only the R1 byte. */
    if (len == 1U) {
        if (out->r1.illegal_command) return BH_SD_OK;
        return BH_SD_ERR_UNEXPECTED_RESPONSE;
    }
    if (len < 5U) return BH_SD_ERR_UNEXPECTED_RESPONSE;
    memcpy(out->payload, raw + 1U, 4U);
    out->has_payload = true;
    return BH_SD_OK;
}

bh_sd_status_t bh_sd_parse_native_response(uint8_t cmd_index,
                                           bh_sd_rtype_t rtype,
                                           const uint8_t *raw,
                                           size_t len,
                                           bh_sd_response_t *out) {
    if (!out) return BH_SD_ERR_INVALID_ARGUMENT;
    if (!raw && len > 0U) return BH_SD_ERR_INVALID_ARGUMENT;
    memset(out, 0, sizeof(*out));
    out->mode = BH_SD_MODE_NATIVE;
    out->rtype = rtype;

    if (rtype == BH_SD_RTYPE_NONE) return BH_SD_OK;
    if (len == 0U) return BH_SD_ERR_TIMEOUT;

    if (rtype == BH_SD_RTYPE_R2) {
        if (len < 17U) return BH_SD_ERR_UNEXPECTED_RESPONSE;
        if (raw[0] != 0x3FU) return BH_SD_ERR_UNEXPECTED_RESPONSE;
        if ((raw[16] & 0x01U) == 0U) return BH_SD_ERR_CRC;
        memcpy(out->payload, raw + 1U, 16U);
        out->has_payload = true;
        return BH_SD_OK;
    }

    if (len < 6U) return BH_SD_ERR_UNEXPECTED_RESPONSE;
    /* Start bit 0, transmission bit 0, then the 6-bit command index echo. */
    if ((raw[0] & 0xC0U) != 0U) return BH_SD_ERR_UNEXPECTED_RESPONSE;
    if ((raw[0] & 0x3FU) != (cmd_index & 0x3FU)) {
        return BH_SD_ERR_UNEXPECTED_RESPONSE;
    }
    if ((raw[5] & 0x01U) == 0U) return BH_SD_ERR_CRC;

    uint32_t word = 0U;
    (void)payload_bytes(raw + 1U, &word);

    if (rtype == BH_SD_RTYPE_R1 || rtype == BH_SD_RTYPE_R1B) {
        if (bh_sd_crc7(raw, 5U) != ((raw[5] >> 1U) & 0x7FU)) {
            return BH_SD_ERR_CRC;
        }
        return bh_sd_parse_native_r1(word, &out->r1);
    }
    if (rtype == BH_SD_RTYPE_R6) {
        if (bh_sd_crc7(raw, 5U) != ((raw[5] >> 1U) & 0x7FU)) {
            return BH_SD_ERR_CRC;
        }
        memcpy(out->payload, raw + 1U, 4U);
        out->has_payload = true;
        return bh_sd_parse_native_r1(word, &out->r1);
    }
    if (rtype == BH_SD_RTYPE_R3) {
        /* R3 has no CRC in native mode. */
        memcpy(out->payload, raw + 1U, 4U);
        out->has_payload = true;
        return BH_SD_OK;
    }
    if (rtype == BH_SD_RTYPE_R7) {
        if (bh_sd_crc7(raw, 5U) != ((raw[5] >> 1U) & 0x7FU)) {
            return BH_SD_ERR_CRC;
        }
        /* A card that rejects CMD8 responds with an R1 error instead of an
         * R7 payload. Reserved R7 bits are zero in a valid payload. */
        if ((word & 0xFFFFF000U) != 0U) {
            return bh_sd_parse_native_r1(word, &out->r1);
        }
        memcpy(out->payload, raw + 1U, 4U);
        out->has_payload = true;
        return BH_SD_OK;
    }
    return BH_SD_ERR_UNEXPECTED_RESPONSE;
}

bh_sd_status_t bh_sd_parse_response(bh_sd_mode_t mode,
                                    uint8_t cmd_index,
                                    bh_sd_rtype_t rtype,
                                    const uint8_t *raw,
                                    size_t len,
                                    bh_sd_response_t *out) {
    if (mode == BH_SD_MODE_SPI) {
        return bh_sd_parse_spi_response(cmd_index, rtype, raw, len, out);
    }
    if (mode == BH_SD_MODE_NATIVE) {
        return bh_sd_parse_native_response(cmd_index, rtype, raw, len, out);
    }
    return BH_SD_ERR_INVALID_ARGUMENT;
}

/* ------------------------------------------------------------------ */
/* Metadata parsing                                                    */
/* ------------------------------------------------------------------ */

bh_sd_status_t bh_sd_parse_ocr(uint32_t raw, bh_sd_ocr_t *out) {
    if (!out) return BH_SD_ERR_INVALID_ARGUMENT;
    memset(out, 0, sizeof(*out));
    out->raw = raw;
    out->power_up_status = (raw & 0x80000000U) != 0U;
    out->busy = !out->power_up_status;
    out->ccs = (raw & 0x40000000U) != 0U;
    out->s18a = (raw & 0x01000000U) != 0U;
    out->voltage_window = raw & BH_SD_VOLTAGE_WINDOW_ALL;
    return BH_SD_OK;
}

bool bh_sd_ocr_voltage_supported(uint32_t raw, uint32_t host_window) {
    uint32_t window = raw & BH_SD_VOLTAGE_WINDOW_ALL;
    uint32_t host = host_window & BH_SD_VOLTAGE_WINDOW_ALL;
    return (window & host) != 0U;
}

static bool raw_crc_field_ok(const uint8_t raw[16]) {
    if ((raw[15] & 0x01U) == 0U) return false;
    uint8_t expected = (uint8_t)((bh_sd_crc7(raw, 15U) & 0x7FU) << 1U | 0x01U);
    return raw[15] == expected;
}

bh_sd_status_t bh_sd_parse_cid(const uint8_t raw[16], bh_sd_cid_t *out) {
    if (!raw || !out) return BH_SD_ERR_INVALID_ARGUMENT;
    memset(out, 0, sizeof(*out));
    memcpy(out->raw, raw, 16U);
    if (!raw_crc_field_ok(raw)) return BH_SD_ERR_BAD_METADATA;

    out->manufacturer_id = raw[0];
    out->oem_id = (uint16_t)(((uint16_t)raw[1] << 8U) | raw[2]);
    memcpy(out->product_name, raw + 3U, 5U);
    out->product_name[5] = '\0';
    out->product_revision = raw[8];
    out->serial_number = ((uint32_t)raw[9] << 24U) |
                         ((uint32_t)raw[10] << 16U) |
                         ((uint32_t)raw[11] << 8U) |
                         (uint32_t)raw[12];
    if ((raw[13] & 0xF0U) != 0U) return BH_SD_ERR_BAD_METADATA;
    uint16_t mdt = (uint16_t)(((uint16_t)(raw[13] & 0x0FU) << 8U) | raw[14]);
    uint8_t year_low = (uint8_t)((mdt >> 4U) & 0xFFU);
    uint8_t month = (uint8_t)(mdt & 0x0FU);
    if (month < 1U || month > 12U) return BH_SD_ERR_BAD_METADATA;
    out->manufacturing_year = (uint16_t)(2000U + year_low);
    out->manufacturing_month = month;
    out->crc7 = (uint8_t)((raw[15] >> 1U) & 0x7FU);
    return BH_SD_OK;
}

bh_sd_status_t bh_sd_parse_csd(const uint8_t raw[16], bh_sd_csd_t *out) {
    if (!raw || !out) return BH_SD_ERR_INVALID_ARGUMENT;
    memset(out, 0, sizeof(*out));
    memcpy(out->raw, raw, 16U);
    if (!raw_crc_field_ok(raw)) return BH_SD_ERR_BAD_METADATA;

    out->structure = (uint8_t)((raw[0] >> 6U) & 0x03U);
    if (out->structure > 2U) return BH_SD_ERR_UNSUPPORTED;

    out->taac = raw[1];
    out->nsac = raw[2];
    out->tran_speed = raw[3];
    out->ccc = (uint16_t)(((uint16_t)raw[4] << 4U) | (raw[5] >> 4U));
    out->read_bl_len = (uint8_t)(raw[5] & 0x0FU);
    out->read_bl_partial = (raw[6] >> 7U) != 0U;
    out->write_bl_misalign = (raw[6] >> 6U) != 0U;
    out->read_bl_misalign = (raw[6] >> 5U) != 0U;
    out->dsr_implemented = (raw[6] >> 4U) != 0U;
    out->erase_blk_en = (raw[10] >> 6U) != 0U;
    out->sector_size = (uint32_t)(((uint32_t)(raw[10] & 0x3FU) << 1U) | (raw[11] >> 7U));
    out->wp_grp_size = (uint8_t)(raw[11] & 0x7FU);
    out->wp_grp_enable = (raw[12] >> 7U) != 0U;
    out->r2w_factor = (uint8_t)((raw[12] >> 2U) & 0x07U);
    out->write_bl_len = (uint8_t)(((raw[12] & 0x03U) << 2U) | (raw[13] >> 6U));
    out->write_bl_partial = (raw[13] >> 5U) != 0U;
    out->permanent_write_protect = (raw[14] & 0x20U) != 0U;
    out->temporary_write_protect = (raw[14] & 0x10U) != 0U;
    out->file_format = (uint8_t)((raw[14] >> 2U) & 0x03U);
    out->crc7 = (uint8_t)((raw[15] >> 1U) & 0x7FU);

    out->supports_read = (out->ccc & (1U << 2U)) != 0U;
    out->supports_multi_block_read = out->supports_read;
    out->supports_write = (out->ccc & (1U << 4U)) != 0U;
    out->supports_erase = (out->ccc & (1U << 5U)) != 0U;
    out->supports_app_cmd = (out->ccc & (1U << 8U)) != 0U;
    out->supports_read_partial = out->read_bl_partial;

    if (out->structure == 0U) {
        if (out->read_bl_len < 9U || out->read_bl_len > 11U) {
            return BH_SD_ERR_UNSUPPORTED;
        }
        out->c_size = (uint32_t)(((uint32_t)(raw[6] & 0x03U) << 10U) |
                                 ((uint32_t)raw[7] << 2U) |
                                 ((uint32_t)raw[8] >> 6U));
        out->c_size_mult = (uint32_t)(((uint32_t)(raw[9] & 0x03U) << 1U) |
                                      ((uint32_t)raw[10] >> 7U));
        if (out->c_size_mult > 7U) return BH_SD_ERR_BAD_METADATA;
        uint64_t blocks = (uint64_t)out->c_size + 1ULL;
        uint64_t mult = (uint64_t)1ULL << (out->c_size_mult + 2U);
        uint64_t blen = (uint64_t)1ULL << out->read_bl_len;
        if (blocks > (UINT64_MAX / mult)) return BH_SD_ERR_OVERFLOW;
        uint64_t bytes = blocks * mult;
        if (bytes > (UINT64_MAX / blen)) return BH_SD_ERR_OVERFLOW;
        bytes *= blen;
        if (bytes == 0U || bytes > 2147483648ULL) {
            return BH_SD_ERR_BAD_METADATA;
        }
        out->block_size = (uint32_t)blen;
        out->capacity_bytes = bytes;
        out->capacity_blocks = bytes / BH_SD_BLOCK_SIZE;
        out->byte_addressed = true;
        out->block_addressed = false;
    } else {
        if (out->read_bl_len != 9U) return BH_SD_ERR_BAD_METADATA;
        out->c_size = (uint32_t)(((uint32_t)(raw[6] & 0x3FU) << 16U) |
                                 ((uint32_t)raw[7] << 8U) |
                                 (uint32_t)raw[8]);
        out->c_size_mult = 0U;
        uint64_t blocks512k = (uint64_t)out->c_size + 1ULL;
        if (blocks512k > (BH_SD_MAX_CAPACITY_BYTES / 524288ULL)) {
            return BH_SD_ERR_OVERFLOW;
        }
        uint64_t bytes = blocks512k * 524288ULL;
        if (bytes == 0U || bytes > BH_SD_MAX_CAPACITY_BYTES) {
            return BH_SD_ERR_BAD_METADATA;
        }
        out->block_size = BH_SD_BLOCK_SIZE;
        out->capacity_bytes = bytes;
        out->capacity_blocks = bytes / BH_SD_BLOCK_SIZE;
        out->byte_addressed = false;
        out->block_addressed = true;
    }
    return BH_SD_OK;
}

bh_sd_status_t bh_sd_parse_scr(const uint8_t raw[8], bh_sd_scr_t *out) {
    if (!raw || !out) return BH_SD_ERR_INVALID_ARGUMENT;
    memset(out, 0, sizeof(*out));
    memcpy(out->raw, raw, 8U);
    out->scr_structure = (uint8_t)((raw[0] >> 4U) & 0x0FU);
    out->sd_spec = (uint8_t)(raw[0] & 0x0FU);
    if (out->scr_structure != 0U || out->sd_spec > 3U) {
        return BH_SD_ERR_BAD_METADATA;
    }
    out->data_stat_after_erase = (raw[1] & 0x80U) != 0U;
    out->sd_security = (uint8_t)((raw[1] >> 4U) & 0x07U);
    out->bus_width = (uint8_t)(raw[1] & 0x0FU);
    if ((out->bus_width & 0x01U) == 0U) return BH_SD_ERR_BAD_METADATA;
    out->wide_bus = (out->bus_width & 0x04U) != 0U;
    out->spec3 = (raw[2] & 0x80U) != 0U;
    return BH_SD_OK;
}

/* ------------------------------------------------------------------ */
/* Initialization and command engine                                   */
/* ------------------------------------------------------------------ */

void bh_sd_config_default(bh_sd_config_t *cfg) {
    if (!cfg) return;
    memset(cfg, 0, sizeof(*cfg));
    cfg->mode = BH_SD_MODE_SPI;
    cfg->host_voltage_window = BH_SD_VOLTAGE_WINDOW_ALL;
    cfg->max_retries = BH_SD_MAX_RETRIES;
    cfg->max_acmd41_polls = BH_SD_MAX_ACMD41_POLLS;
    cfg->max_init_commands = BH_SD_MAX_INIT_COMMANDS;
    cfg->init_timeout_ns = BH_SD_DEFAULT_TIMEOUT_NS;
    cfg->io_timeout_ns = BH_SD_DEFAULT_TIMEOUT_NS;
    cfg->verify_crc = true;
    cfg->enable_cmd18 = true;
    cfg->enable_cmd25 = true;
}

static uint64_t sat_add_u64(uint64_t a, uint64_t b) {
    if (a > UINT64_MAX - b) return UINT64_MAX;
    return a + b;
}

static uint64_t card_now(const bh_sd_card_t *card) {
    if (!card || !card->clock.now_ns) return 0U;
    return card->clock.now_ns(card->clock.ctx);
}

static bool deadline_passed(const bh_sd_card_t *card, uint64_t deadline) {
    if (!card->clock.now_ns || deadline == 0U) return false;
    return card_now(card) >= deadline;
}

static void mark_detached(bh_sd_card_t *card) {
    if (!card) return;
    card->detached = true;
    card->ready = false;
    card->state = BH_SD_STATE_FAILED;
    if (card->last_error == BH_SD_OK) card->last_error = BH_SD_ERR_DETACHED;
}

void bh_sd_card_mark_detached(bh_sd_card_t *card) {
    mark_detached(card);
}

bool bh_sd_card_is_ready(const bh_sd_card_t *card) {
    return card && card->ready && !card->detached && card->state == BH_SD_STATE_READY;
}

static bh_sd_status_t card_fail(bh_sd_card_t *card, bh_sd_status_t status) {
    if (card) {
        if (status == BH_SD_ERR_DETACHED) {
            mark_detached(card);
        } else {
            card->state = BH_SD_STATE_FAILED;
            card->ready = false;
            card->last_error = status;
        }
    }
    return status;
}

static bool status_retryable(bh_sd_status_t st) {
    return st == BH_SD_ERR_TIMEOUT ||
           st == BH_SD_ERR_CRC ||
           st == BH_SD_ERR_UNEXPECTED_RESPONSE ||
           st == BH_SD_ERR_IO;
}

static bh_sd_status_t r1_to_status(const bh_sd_r1_t *r1) {
    if (!r1) return BH_SD_ERR_INVALID_ARGUMENT;
    if (r1->illegal_command) return BH_SD_ERR_ILLEGAL_COMMAND;
    if (r1->out_of_range || r1->address_error) return BH_SD_ERR_OUT_OF_RANGE;
    if (r1->write_protect) return BH_SD_ERR_READ_ONLY;
    if (r1->com_crc_error) return BH_SD_ERR_CRC;
    if (r1->card_locked) return BH_SD_ERR_CARD_ERROR;
    if (r1->parameter_error) return BH_SD_ERR_UNSUPPORTED;
    if (r1->error) return BH_SD_ERR_CARD_ERROR;
    return BH_SD_OK;
}

static uint32_t payload_u32(const bh_sd_response_t *resp) {
    return ((uint32_t)resp->payload[0] << 24U) |
           ((uint32_t)resp->payload[1] << 16U) |
           ((uint32_t)resp->payload[2] << 8U) |
           (uint32_t)resp->payload[3];
}

static bh_sd_status_t transact_once(bh_sd_card_t *card,
                                    uint8_t index,
                                    uint32_t arg,
                                    bh_sd_rtype_t rtype,
                                    uint64_t deadline,
                                    bh_sd_response_t *out_resp) {
    if (!card || !out_resp) return BH_SD_ERR_INVALID_ARGUMENT;
    if (card->detached) return BH_SD_ERR_DETACHED;
    if (!card->transport.command) return BH_SD_ERR_UNSUPPORTED;
    if (card->transport.card_present &&
        !card->transport.card_present(card->transport.ctx)) {
        mark_detached(card);
        return BH_SD_ERR_DETACHED;
    }
    if (!card->ready && card->init_commands >= card->config.max_init_commands) {
        return BH_SD_ERR_TIMEOUT;
    }
    if (deadline_passed(card, deadline)) return BH_SD_ERR_TIMEOUT;
    if (!card->ready) card->init_commands++;

    uint8_t frame[6];
    bh_sd_command_encode(index, arg, frame);

    uint8_t raw[24];
    size_t raw_len = 0U;
    memset(raw, 0, sizeof(raw));
    bh_sd_status_t st = card->transport.command(card->transport.ctx,
                                                frame,
                                                index,
                                                rtype,
                                                raw,
                                                sizeof(raw),
                                                &raw_len);
    memset(out_resp, 0, sizeof(*out_resp));
    if (st == BH_SD_ERR_DETACHED) {
        mark_detached(card);
        return st;
    }
    if (st != BH_SD_OK) return st;
    if (raw_len == 0U) return BH_SD_ERR_TIMEOUT;
    if (raw_len > sizeof(raw)) return BH_SD_ERR_UNEXPECTED_RESPONSE;
    st = bh_sd_parse_response(card->mode, index, rtype, raw, raw_len, out_resp);
    if (st == BH_SD_OK && out_resp->r1.com_crc_error) {
        return BH_SD_ERR_CRC;
    }
    return st;
}

static bh_sd_status_t exec_command(bh_sd_card_t *card,
                                   uint8_t index,
                                   uint32_t arg,
                                   bh_sd_rtype_t rtype,
                                   uint64_t deadline,
                                   bh_sd_response_t *out_resp,
                                   bool is_acmd) {
    if (!card || !out_resp) return BH_SD_ERR_INVALID_ARGUMENT;
    uint32_t attempts = card->config.max_retries + 1U;
    uint32_t retries_done = 0U;
    bh_sd_status_t last = BH_SD_ERR_TIMEOUT;
    bool had_retryable = false;

    for (uint32_t attempt = 0U; attempt < attempts; ++attempt) {
        if (card->detached) return BH_SD_ERR_DETACHED;
        if (deadline_passed(card, deadline)) return BH_SD_ERR_TIMEOUT;

        bh_sd_status_t st = BH_SD_OK;
        if (is_acmd) {
            bh_sd_response_t prefix;
            memset(&prefix, 0, sizeof(prefix));
            st = transact_once(card, (uint8_t)BH_SD_CMD_APP_CMD, 0U,
                               BH_SD_RTYPE_R1, deadline, &prefix);
            if (st == BH_SD_ERR_DETACHED) return st;
            if (st == BH_SD_OK) {
                bh_sd_status_t pref_st = r1_to_status(&prefix.r1);
                if (pref_st != BH_SD_OK) return pref_st;
            }
        }

        bh_sd_response_t resp;
        memset(&resp, 0, sizeof(resp));
        if (st == BH_SD_OK) {
            st = transact_once(card, index, arg, rtype, deadline, &resp);
        }
        if (st == BH_SD_OK) {
            *out_resp = resp;
            return BH_SD_OK;
        }
        if (st == BH_SD_ERR_DETACHED) return st;
        if (!status_retryable(st)) return st;

        last = st;
        had_retryable = true;
        if (attempt + 1U < attempts) {
            retries_done++;
            card->retry_events++;
            continue;
        }
        break;
    }

    if (had_retryable && retries_done > 0U) {
        return BH_SD_ERR_RETRY_EXHAUSTED;
    }
    return last;
}

bh_sd_status_t bh_sd_card_init(bh_sd_card_t *card,
                               const bh_sd_transport_ops_t *transport,
                               const bh_sd_clock_t *clock,
                               const bh_sd_config_t *config) {
    if (!card || !transport || !transport->command) {
        return BH_SD_ERR_INVALID_ARGUMENT;
    }
    memset(card, 0, sizeof(*card));
    card->transport = *transport;
    if (clock) card->clock = *clock;
    if (config) {
        card->config = *config;
    } else {
        bh_sd_config_default(&card->config);
    }
    if (card->config.host_voltage_window == 0U) {
        card->config.host_voltage_window = BH_SD_VOLTAGE_WINDOW_ALL;
    }
    if (card->config.max_retries > 16U) card->config.max_retries = 16U;
    if (card->config.max_acmd41_polls == 0U) {
        card->config.max_acmd41_polls = BH_SD_MAX_ACMD41_POLLS;
    }
    if (card->config.max_init_commands == 0U) {
        card->config.max_init_commands = BH_SD_MAX_INIT_COMMANDS;
    }
    if (card->config.init_timeout_ns == 0U) {
        card->config.init_timeout_ns = BH_SD_DEFAULT_TIMEOUT_NS;
    }
    if (card->config.io_timeout_ns == 0U) {
        card->config.io_timeout_ns = BH_SD_DEFAULT_TIMEOUT_NS;
    }
    card->mode = card->config.mode;
    card->state = BH_SD_STATE_RESET;
    card->block_size = BH_SD_BLOCK_SIZE;
    card->init_start_ns = card_now(card);
    return BH_SD_OK;
}

static bh_sd_status_t init_deadline(const bh_sd_card_t *card, uint64_t *out) {
    if (!out) return BH_SD_ERR_INVALID_ARGUMENT;
    if (!card->clock.now_ns) {
        *out = 0U;
        return BH_SD_OK;
    }
    *out = sat_add_u64(card->init_start_ns, card->config.init_timeout_ns);
    return BH_SD_OK;
}

bh_sd_status_t bh_sd_init_step(bh_sd_card_t *card) {
    if (!card) return BH_SD_ERR_INVALID_ARGUMENT;
    if (card->detached) return BH_SD_ERR_DETACHED;
    if (card->state == BH_SD_STATE_READY) return BH_SD_OK;
    if (card->state == BH_SD_STATE_FAILED) return card->last_error;
    if (!card->transport.command) return card_fail(card, BH_SD_ERR_UNSUPPORTED);

    if (card->transport.card_present &&
        !card->transport.card_present(card->transport.ctx)) {
        mark_detached(card);
        return BH_SD_ERR_DETACHED;
    }

    uint64_t deadline = 0U;
    (void)init_deadline(card, &deadline);
    if (deadline_passed(card, deadline)) {
        return card_fail(card, BH_SD_ERR_TIMEOUT);
    }

    bh_sd_response_t resp;
    memset(&resp, 0, sizeof(resp));
    bh_sd_status_t st = BH_SD_OK;

    switch (card->state) {
    case BH_SD_STATE_RESET: {
        st = exec_command(card, (uint8_t)BH_SD_CMD_GO_IDLE_STATE, 0U,
                          BH_SD_RTYPE_R1, deadline, &resp, false);
        if (st != BH_SD_OK) return card_fail(card, st);
        st = r1_to_status(&resp.r1);
        if (st != BH_SD_OK) return card_fail(card, st);
        card->state = BH_SD_STATE_IF_COND;
        return BH_SD_IN_PROGRESS;
    }
    case BH_SD_STATE_IF_COND: {
        st = exec_command(card, (uint8_t)BH_SD_CMD_SEND_IF_COND, 0x000001AAU,
                          BH_SD_RTYPE_R7, deadline, &resp, false);
        if (st != BH_SD_OK) return card_fail(card, st);
        if (resp.r1.illegal_command) {
            card->cmd8_ok = false;
            card->state = BH_SD_STATE_ACMD41;
            return BH_SD_IN_PROGRESS;
        }
        st = r1_to_status(&resp.r1);
        if (st != BH_SD_OK) return card_fail(card, st);
        if (!resp.has_payload) return card_fail(card, BH_SD_ERR_UNEXPECTED_RESPONSE);
        uint32_t r7 = payload_u32(&resp);
        if ((r7 & 0xFFU) != 0xAAU || ((r7 >> 8U) & 0x0FU) != 0x01U) {
            return card_fail(card, BH_SD_ERR_UNSUPPORTED);
        }
        card->cmd8_ok = true;
        card->state = BH_SD_STATE_ACMD41;
        return BH_SD_IN_PROGRESS;
    }
    case BH_SD_STATE_ACMD41: {
        uint32_t arg = card->config.host_voltage_window & BH_SD_VOLTAGE_WINDOW_ALL;
        if (card->cmd8_ok) arg |= 0x40000000U; /* HCS */
        st = exec_command(card, (uint8_t)BH_SD_CMD_ACMD41_SD_SEND_OP_COND, arg,
                          BH_SD_RTYPE_R3, deadline, &resp, true);
        if (st != BH_SD_OK) return card_fail(card, st);
        st = r1_to_status(&resp.r1);
        if (st != BH_SD_OK) return card_fail(card, st);
        if (!resp.has_payload) return card_fail(card, BH_SD_ERR_UNEXPECTED_RESPONSE);

        card->acmd41_polls++;
        uint32_t ocr_raw = payload_u32(&resp);
        st = bh_sd_parse_ocr(ocr_raw, &card->ocr);
        if (st != BH_SD_OK) return card_fail(card, st);
        if (card->ocr.busy) {
            if (card->acmd41_polls >= card->config.max_acmd41_polls) {
                return card_fail(card, BH_SD_ERR_TIMEOUT);
            }
            if (deadline_passed(card, deadline)) {
                return card_fail(card, BH_SD_ERR_TIMEOUT);
            }
            return BH_SD_IN_PROGRESS;
        }
        if (!bh_sd_ocr_voltage_supported(ocr_raw, card->config.host_voltage_window)) {
            return card_fail(card, BH_SD_ERR_VOLTAGE);
        }
        card->state = (card->mode == BH_SD_MODE_SPI) ?
                      BH_SD_STATE_READ_OCR : BH_SD_STATE_NATIVE_CID;
        return BH_SD_IN_PROGRESS;
    }
    case BH_SD_STATE_READ_OCR: {
        st = exec_command(card, (uint8_t)BH_SD_CMD_READ_OCR, 0U,
                          BH_SD_RTYPE_R3, deadline, &resp, false);
        if (st != BH_SD_OK) return card_fail(card, st);
        st = r1_to_status(&resp.r1);
        if (st != BH_SD_OK) return card_fail(card, st);
        if (!resp.has_payload) return card_fail(card, BH_SD_ERR_UNEXPECTED_RESPONSE);
        uint32_t ocr_raw = payload_u32(&resp);
        st = bh_sd_parse_ocr(ocr_raw, &card->ocr);
        if (st != BH_SD_OK) return card_fail(card, st);
        if (!card->ocr.power_up_status) {
            return card_fail(card, BH_SD_ERR_TIMEOUT);
        }
        if (!bh_sd_ocr_voltage_supported(ocr_raw, card->config.host_voltage_window)) {
            return card_fail(card, BH_SD_ERR_VOLTAGE);
        }
        card->state = BH_SD_STATE_READ_CSD;
        return BH_SD_IN_PROGRESS;
    }
    case BH_SD_STATE_NATIVE_CID: {
        st = exec_command(card, (uint8_t)BH_SD_CMD_ALL_SEND_CID, 0U,
                          BH_SD_RTYPE_R2, deadline, &resp, false);
        if (st != BH_SD_OK) return card_fail(card, st);
        if (!resp.has_payload) return card_fail(card, BH_SD_ERR_UNEXPECTED_RESPONSE);
        st = bh_sd_parse_cid(resp.payload, &card->cid);
        if (st != BH_SD_OK) return card_fail(card, st);
        card->state = BH_SD_STATE_NATIVE_RCA;
        return BH_SD_IN_PROGRESS;
    }
    case BH_SD_STATE_NATIVE_RCA: {
        st = exec_command(card, (uint8_t)BH_SD_CMD_SEND_RELATIVE_ADDR, 0U,
                          BH_SD_RTYPE_R6, deadline, &resp, false);
        if (st != BH_SD_OK) return card_fail(card, st);
        st = r1_to_status(&resp.r1);
        if (st != BH_SD_OK) return card_fail(card, st);
        if (!resp.has_payload) return card_fail(card, BH_SD_ERR_UNEXPECTED_RESPONSE);
        uint16_t rca = (uint16_t)(((uint16_t)resp.payload[0] << 8U) | resp.payload[1]);
        if (rca == 0U) return card_fail(card, BH_SD_ERR_UNEXPECTED_RESPONSE);
        card->rca = rca;
        card->state = BH_SD_STATE_NATIVE_SELECT;
        return BH_SD_IN_PROGRESS;
    }
    case BH_SD_STATE_NATIVE_SELECT: {
        st = exec_command(card, (uint8_t)BH_SD_CMD_SELECT_CARD,
                          (uint32_t)card->rca << 16U,
                          BH_SD_RTYPE_R1B, deadline, &resp, false);
        if (st != BH_SD_OK) return card_fail(card, st);
        st = r1_to_status(&resp.r1);
        if (st != BH_SD_OK) return card_fail(card, st);
        card->state = BH_SD_STATE_READ_CSD;
        return BH_SD_IN_PROGRESS;
    }
    case BH_SD_STATE_READ_CSD: {
        uint32_t arg = (card->mode == BH_SD_MODE_NATIVE) ?
                       ((uint32_t)card->rca << 16U) : 0U;
        st = exec_command(card, (uint8_t)BH_SD_CMD_SEND_CSD, arg,
                          BH_SD_RTYPE_R2, deadline, &resp, false);
        if (st != BH_SD_OK) return card_fail(card, st);
        if (!resp.has_payload) return card_fail(card, BH_SD_ERR_UNEXPECTED_RESPONSE);
        st = bh_sd_parse_csd(resp.payload, &card->csd);
        if (st != BH_SD_OK) return card_fail(card, st);

        card->block_addressed = card->cmd8_ok && card->ocr.ccs;
        if (card->block_addressed && !card->csd.block_addressed) {
            return card_fail(card, BH_SD_ERR_BAD_METADATA);
        }
        if (!card->block_addressed && !card->csd.byte_addressed) {
            return card_fail(card, BH_SD_ERR_BAD_METADATA);
        }
        card->capacity_bytes = card->csd.capacity_bytes;
        card->capacity_blocks = card->csd.capacity_blocks;
        card->write_protected = card->csd.permanent_write_protect ||
                               card->csd.temporary_write_protect;
        card->temporary_write_protect = card->csd.temporary_write_protect;
        card->is_sdxc = card->block_addressed &&
                        (card->csd.structure == 2U ||
                         card->capacity_bytes > BH_SD_SDHC_MAX_BYTES);
        card->is_sdhc = card->block_addressed && !card->is_sdxc;
        card->block_size = BH_SD_BLOCK_SIZE;
        card->state = BH_SD_STATE_READ_CID;
        return BH_SD_IN_PROGRESS;
    }
    case BH_SD_STATE_READ_CID: {
        uint32_t arg = (card->mode == BH_SD_MODE_NATIVE) ?
                       ((uint32_t)card->rca << 16U) : 0U;
        st = exec_command(card, (uint8_t)BH_SD_CMD_SEND_CID, arg,
                          BH_SD_RTYPE_R2, deadline, &resp, false);
        if (st != BH_SD_OK) return card_fail(card, st);
        if (!resp.has_payload) return card_fail(card, BH_SD_ERR_UNEXPECTED_RESPONSE);
        st = bh_sd_parse_cid(resp.payload, &card->cid);
        if (st != BH_SD_OK) return card_fail(card, st);
        card->state = BH_SD_STATE_SET_BLOCKLEN;
        return BH_SD_IN_PROGRESS;
    }
    case BH_SD_STATE_SET_BLOCKLEN: {
        if (card->block_addressed) {
            card->block_size = BH_SD_BLOCK_SIZE;
            card->state = BH_SD_STATE_CHECK_STATUS;
            return BH_SD_IN_PROGRESS;
        }
        st = exec_command(card, (uint8_t)BH_SD_CMD_SET_BLOCKLEN, BH_SD_BLOCK_SIZE,
                          BH_SD_RTYPE_R1, deadline, &resp, false);
        if (st != BH_SD_OK) return card_fail(card, st);
        if (resp.r1.illegal_command) {
            return card_fail(card, BH_SD_ERR_UNSUPPORTED);
        }
        st = r1_to_status(&resp.r1);
        if (st != BH_SD_OK) return card_fail(card, st);
        card->block_size = BH_SD_BLOCK_SIZE;
        card->state = BH_SD_STATE_CHECK_STATUS;
        return BH_SD_IN_PROGRESS;
    }
    case BH_SD_STATE_CHECK_STATUS: {
        uint32_t arg = (card->mode == BH_SD_MODE_NATIVE) ?
                       ((uint32_t)card->rca << 16U) : 0U;
        st = exec_command(card, (uint8_t)BH_SD_CMD_SEND_STATUS, arg,
                          BH_SD_RTYPE_R1, deadline, &resp, false);
        if (st != BH_SD_OK) return card_fail(card, st);
        st = r1_to_status(&resp.r1);
        if (st != BH_SD_OK) return card_fail(card, st);
        card->state = BH_SD_STATE_READY;
        card->ready = true;
        card->last_error = BH_SD_OK;
        return BH_SD_OK;
    }
    default:
        return card_fail(card, BH_SD_ERR_INVALID_ARGUMENT);
    }
}

bh_sd_status_t bh_sd_init(bh_sd_card_t *card) {
    if (!card) return BH_SD_ERR_INVALID_ARGUMENT;
    uint32_t guard = card->config.max_init_commands +
                     card->config.max_acmd41_polls + 32U;
    for (uint32_t i = 0U; i < guard; ++i) {
        bh_sd_status_t st = bh_sd_init_step(card);
        if (st != BH_SD_IN_PROGRESS) return st;
    }
    return card_fail(card, BH_SD_ERR_TIMEOUT);
}

/* ------------------------------------------------------------------ */
/* Block read path                                                     */
/* ------------------------------------------------------------------ */

bh_sd_status_t bh_sd_translate_block_address(const bh_sd_card_t *card,
                                             uint64_t lba,
                                             uint32_t *out_arg) {
    if (!card || !out_arg) return BH_SD_ERR_INVALID_ARGUMENT;
    if (card->block_size == 0U) return BH_SD_ERR_INVALID_ARGUMENT;
    if (card->block_addressed) {
        if (lba > 0xFFFFFFFFULL) return BH_SD_ERR_OVERFLOW;
        *out_arg = (uint32_t)lba;
        return BH_SD_OK;
    }
    if (lba > (uint64_t)(0xFFFFFFFFU / card->block_size)) {
        return BH_SD_ERR_OVERFLOW;
    }
    uint64_t byte_addr = lba * (uint64_t)card->block_size;
    if (byte_addr > 0xFFFFFFFFULL) return BH_SD_ERR_OVERFLOW;
    *out_arg = (uint32_t)byte_addr;
    return BH_SD_OK;
}

static bh_sd_status_t read_data_checked(bh_sd_card_t *card,
                                        uint64_t lba,
                                        uint32_t block_size,
                                        uint8_t *buf) {
    if (!card->transport.read_data) return BH_SD_ERR_UNSUPPORTED;
    if (card->transport.card_present &&
        !card->transport.card_present(card->transport.ctx)) {
        mark_detached(card);
        return BH_SD_ERR_DETACHED;
    }
    bool token_ok = false;
    uint16_t crc = 0U;
    bh_sd_status_t st = card->transport.read_data(card->transport.ctx,
                                                  buf,
                                                  block_size,
                                                  &token_ok,
                                                  &crc);
    if (st == BH_SD_ERR_DETACHED) {
        mark_detached(card);
        return st;
    }
    if (st != BH_SD_OK) return st;
    if (!token_ok) return BH_SD_ERR_IO;
    if (card->config.verify_crc &&
        !bh_sd_crc16_check(buf, block_size, crc)) {
        return BH_SD_ERR_CRC;
    }
    (void)lba;
    return BH_SD_OK;
}

static bh_sd_status_t read_single_block(bh_sd_card_t *card,
                                        uint64_t lba,
                                        uint8_t *buf,
                                        uint64_t deadline) {
    uint32_t arg = 0U;
    bh_sd_status_t st = bh_sd_translate_block_address(card, lba, &arg);
    if (st != BH_SD_OK) return st;

    uint32_t attempts = card->config.max_retries + 1U;
    uint32_t retries_done = 0U;
    bh_sd_status_t last = BH_SD_ERR_IO;
    bool had_retryable = false;

    for (uint32_t attempt = 0U; attempt < attempts; ++attempt) {
        if (card->detached) return BH_SD_ERR_DETACHED;
        if (deadline_passed(card, deadline)) return BH_SD_ERR_TIMEOUT;

        bh_sd_response_t resp;
        memset(&resp, 0, sizeof(resp));
        st = exec_command(card, (uint8_t)BH_SD_CMD_READ_SINGLE_BLOCK, arg,
                          BH_SD_RTYPE_R1, deadline, &resp, false);
        if (st == BH_SD_ERR_DETACHED) return st;
        if (st == BH_SD_ERR_RETRY_EXHAUSTED) {
            return st;
        } else if (st != BH_SD_OK) {
            return st;
        } else {
            st = r1_to_status(&resp.r1);
            if (st != BH_SD_OK) return st;
            st = read_data_checked(card, lba, card->block_size, buf);
            if (st == BH_SD_OK) return BH_SD_OK;
            if (st == BH_SD_ERR_DETACHED) return st;
            if (!status_retryable(st)) return st;
            last = st;
            had_retryable = true;
        }
        if (attempt + 1U < attempts) {
            retries_done++;
            card->retry_events++;
            continue;
        }
        break;
    }
    if (had_retryable && retries_done > 0U) return BH_SD_ERR_RETRY_EXHAUSTED;
    return last;
}

static bh_sd_status_t stop_transmission(bh_sd_card_t *card, uint64_t deadline) {
    if (card->detached) return BH_SD_ERR_DETACHED;
    bh_sd_response_t resp;
    memset(&resp, 0, sizeof(resp));
    uint32_t arg = (card->mode == BH_SD_MODE_NATIVE) ?
                   ((uint32_t)card->rca << 16U) : 0U;
    bh_sd_status_t st = exec_command(card, (uint8_t)BH_SD_CMD_STOP_TRANSMISSION,
                                     arg, BH_SD_RTYPE_R1B, deadline, &resp, false);
    if (st != BH_SD_OK) return st;
    return r1_to_status(&resp.r1);
}

static bh_sd_status_t read_single_loop(bh_sd_card_t *card,
                                       uint64_t lba,
                                       uint32_t count,
                                       uint8_t *buf,
                                       uint64_t deadline) {
    for (uint32_t i = 0U; i < count; ++i) {
        bh_sd_status_t st = read_single_block(card, lba + i,
                                              buf + (size_t)i * card->block_size,
                                              deadline);
        if (st != BH_SD_OK) return st;
    }
    return BH_SD_OK;
}

bh_sd_status_t bh_sd_read_blocks(bh_sd_card_t *card,
                                 uint64_t lba,
                                 uint32_t count,
                                 void *buf) {
    if (!card || (!buf && count > 0U)) return BH_SD_ERR_INVALID_ARGUMENT;
    if (count == 0U) return BH_SD_ERR_INVALID_ARGUMENT;
    if (card->detached) return BH_SD_ERR_DETACHED;
    if (card->transport.card_present &&
        !card->transport.card_present(card->transport.ctx)) {
        mark_detached(card);
        return BH_SD_ERR_DETACHED;
    }
    if (!bh_sd_card_is_ready(card)) return BH_SD_ERR_NOT_INITIALIZED;
    if (card->capacity_blocks == 0U || lba >= card->capacity_blocks ||
        (uint64_t)count > card->capacity_blocks - lba) {
        return BH_SD_ERR_OUT_OF_RANGE;
    }
    if (card->config.verify_crc == false) {
        /* CRC verification is allowed to be disabled by configuration. */
    }
    if (card->block_size != BH_SD_BLOCK_SIZE) return BH_SD_ERR_UNSUPPORTED;

    uint64_t deadline = card->clock.now_ns ?
        sat_add_u64(card_now(card), card->config.io_timeout_ns) : 0U;
    uint8_t *out = (uint8_t *)buf;

    if (count == 1U || !card->config.enable_cmd18) {
        return read_single_loop(card, lba, count, out, deadline);
    }

    uint32_t arg = 0U;
    bh_sd_status_t st = bh_sd_translate_block_address(card, lba, &arg);
    if (st != BH_SD_OK) return st;

    bh_sd_response_t resp;
    memset(&resp, 0, sizeof(resp));
    st = exec_command(card, (uint8_t)BH_SD_CMD_READ_MULTIPLE_BLOCK, arg,
                      BH_SD_RTYPE_R1, deadline, &resp, false);
    if (st == BH_SD_ERR_DETACHED) return st;
    if (st != BH_SD_OK) return st;
    if (resp.r1.illegal_command) {
        return read_single_loop(card, lba, count, out, deadline);
    }
    st = r1_to_status(&resp.r1);
    if (st != BH_SD_OK) return st;

    for (uint32_t i = 0U; i < count; ++i) {
        st = read_data_checked(card, lba + i, card->block_size,
                               out + (size_t)i * card->block_size);
        if (st != BH_SD_OK) {
            if (st != BH_SD_ERR_DETACHED) {
                bh_sd_status_t stop_st = stop_transmission(card, deadline);
                if (stop_st == BH_SD_ERR_DETACHED) return stop_st;
            }
            return st;
        }
    }

    st = stop_transmission(card, deadline);
    if (st != BH_SD_OK) return st;
    return BH_SD_OK;
}

bh_sd_status_t bh_sd_read_block(bh_sd_card_t *card, uint64_t lba, void *buf) {
    return bh_sd_read_blocks(card, lba, 1U, buf);
}

bh_sd_status_t bh_sd_card_status(bh_sd_card_t *card, bh_sd_r1_t *out_status) {
    if (!card || !out_status) return BH_SD_ERR_INVALID_ARGUMENT;
    if (card->detached) return BH_SD_ERR_DETACHED;
    if (card->transport.card_present &&
        !card->transport.card_present(card->transport.ctx)) {
        mark_detached(card);
        return BH_SD_ERR_DETACHED;
    }
    if (!bh_sd_card_is_ready(card)) return BH_SD_ERR_NOT_INITIALIZED;
    uint64_t deadline = card->clock.now_ns ?
        sat_add_u64(card_now(card), card->config.io_timeout_ns) : 0U;
    uint32_t arg = (card->mode == BH_SD_MODE_NATIVE) ?
                   ((uint32_t)card->rca << 16U) : 0U;
    bh_sd_response_t resp;
    memset(&resp, 0, sizeof(resp));
    bh_sd_status_t st = exec_command(card, (uint8_t)BH_SD_CMD_SEND_STATUS, arg,
                                     BH_SD_RTYPE_R1, deadline, &resp, false);
    if (st != BH_SD_OK) return st;
    *out_status = resp.r1;
    return r1_to_status(&resp.r1);
}

bh_sd_status_t bh_sd_card_read_scr(bh_sd_card_t *card, bh_sd_scr_t *out_scr) {
    if (!card || !out_scr) return BH_SD_ERR_INVALID_ARGUMENT;
    if (card->detached) return BH_SD_ERR_DETACHED;
    if (card->transport.card_present &&
        !card->transport.card_present(card->transport.ctx)) {
        mark_detached(card);
        return BH_SD_ERR_DETACHED;
    }
    if (!bh_sd_card_is_ready(card)) return BH_SD_ERR_NOT_INITIALIZED;
    if (!card->transport.read_data) return BH_SD_ERR_UNSUPPORTED;
    uint64_t deadline = card->clock.now_ns ?
        sat_add_u64(card_now(card), card->config.io_timeout_ns) : 0U;
    bh_sd_response_t resp;
    memset(&resp, 0, sizeof(resp));
    bh_sd_status_t st = exec_command(card, (uint8_t)BH_SD_CMD_ACMD51_SEND_SCR, 0U,
                                     BH_SD_RTYPE_R1, deadline, &resp, true);
    if (st != BH_SD_OK) return st;
    st = r1_to_status(&resp.r1);
    if (st != BH_SD_OK) return st;

    uint8_t raw[8];
    memset(raw, 0, sizeof(raw));
    bool token_ok = false;
    uint16_t crc = 0U;
    st = card->transport.read_data(card->transport.ctx, raw, sizeof(raw),
                                   &token_ok, &crc);
    if (st == BH_SD_ERR_DETACHED) {
        mark_detached(card);
        return st;
    }
    if (st != BH_SD_OK) return st;
    if (!token_ok) return BH_SD_ERR_IO;
    if (card->config.verify_crc && !bh_sd_crc16_check(raw, sizeof(raw), crc)) {
        return BH_SD_ERR_CRC;
    }
    return bh_sd_parse_scr(raw, out_scr);
}

/* ------------------------------------------------------------------ */
/* Block write path                                                    */
/* ------------------------------------------------------------------ */

static bh_sd_status_t write_data_checked(bh_sd_card_t *card,
                                         const uint8_t *buf,
                                         uint32_t block_size,
                                         uint8_t *response_token) {
    if (!card->transport.write_data) return BH_SD_ERR_UNSUPPORTED;
    if (card->transport.card_present &&
        !card->transport.card_present(card->transport.ctx)) {
        mark_detached(card);
        return BH_SD_ERR_DETACHED;
    }
    uint16_t crc = bh_sd_crc16(buf, block_size);
    uint8_t token = 0U;
    bh_sd_status_t st = card->transport.write_data(card->transport.ctx,
                                                   buf,
                                                   block_size,
                                                   crc,
                                                   &token);
    if (st == BH_SD_ERR_DETACHED) {
        mark_detached(card);
        return st;
    }
    if (st != BH_SD_OK) return st;
    if (response_token) *response_token = token;
    /* Data response token: accepted if (token & 0x1F) == 0x05. */
    if ((token & 0x1FU) != 0x05U) {
        if ((token & 0x1FU) == 0x0DU) return BH_SD_ERR_CRC; /* CRC error */
        if ((token & 0x1FU) == 0x0EU) return BH_SD_ERR_IO;  /* write error */
        return BH_SD_ERR_UNEXPECTED_RESPONSE;
    }
    return BH_SD_OK;
}

bh_sd_status_t bh_sd_write_blocks(bh_sd_card_t *card,
                                 uint64_t lba,
                                 uint32_t count,
                                 const void *buf) {
    if (!card || (!buf && count > 0U)) return BH_SD_ERR_INVALID_ARGUMENT;
    if (count == 0U) return BH_SD_ERR_INVALID_ARGUMENT;
    if (card->detached) return BH_SD_ERR_DETACHED;
    if (card->transport.card_present &&
        !card->transport.card_present(card->transport.ctx)) {
        mark_detached(card);
        return BH_SD_ERR_DETACHED;
    }
    if (!bh_sd_card_is_ready(card)) return BH_SD_ERR_NOT_INITIALIZED;
    if (card->write_protected) return BH_SD_ERR_READ_ONLY;
    if (card->capacity_blocks == 0U || lba >= card->capacity_blocks ||
        (uint64_t)count > card->capacity_blocks - lba) {
        return BH_SD_ERR_OUT_OF_RANGE;
    }
    if (card->block_size != BH_SD_BLOCK_SIZE) return BH_SD_ERR_UNSUPPORTED;

    uint64_t deadline = card->clock.now_ns ?
        sat_add_u64(card_now(card), card->config.io_timeout_ns) : 0U;
    const uint8_t *in = (const uint8_t *)buf;

    /* Single block or CMD25 disabled/unsupported: use CMD24 per block. */
    bool use_multi = (count > 1U) && card->config.enable_cmd25;

    if (!use_multi) {
        for (uint32_t i = 0U; i < count; ++i) {
            uint64_t cur_lba = lba + i;
            uint32_t arg = 0U;
            bh_sd_status_t st = bh_sd_translate_block_address(card, cur_lba, &arg);
            if (st != BH_SD_OK) return st;

            bh_sd_response_t resp;
            memset(&resp, 0, sizeof(resp));
            st = exec_command(card, (uint8_t)BH_SD_CMD_WRITE_SINGLE_BLOCK, arg,
                              BH_SD_RTYPE_R1, deadline, &resp, false);
            if (st == BH_SD_ERR_DETACHED) return st;
            if (st != BH_SD_OK) return st;
            if (resp.r1.illegal_command) return BH_SD_ERR_ILLEGAL_COMMAND;
            st = r1_to_status(&resp.r1);
            if (st != BH_SD_OK) return st;
            if (resp.r1.write_protect) return BH_SD_ERR_READ_ONLY;

            uint8_t token = 0U;
            st = write_data_checked(card,
                                    in + (size_t)i * card->block_size,
                                    card->block_size, &token);
            if (st == BH_SD_ERR_DETACHED) return st;
            if (st != BH_SD_OK) {
                /* Do not retry after data was accepted (ambiguous). */
                return st;
            }
            /* Busy handling is performed by the transport write_data path. */
        }
        return BH_SD_OK;
    }

    /* Multi-block write via CMD25. */
    uint32_t arg = 0U;
    bh_sd_status_t st = bh_sd_translate_block_address(card, lba, &arg);
    if (st != BH_SD_OK) return st;

    bh_sd_response_t resp;
    memset(&resp, 0, sizeof(resp));
    st = exec_command(card, (uint8_t)BH_SD_CMD_WRITE_MULTIPLE_BLOCK, arg,
                      BH_SD_RTYPE_R1, deadline, &resp, false);
    if (st == BH_SD_ERR_DETACHED) return st;
    if (st != BH_SD_OK) return st;
    if (resp.r1.illegal_command) {
        /* Fall back to single-block writes. */
        card->config.enable_cmd25 = false;
        bh_sd_status_t fb = bh_sd_write_blocks(card, lba, count, buf);
        card->config.enable_cmd25 = true;
        return fb;
    }
    st = r1_to_status(&resp.r1);
    if (st != BH_SD_OK) return st;
    if (resp.r1.write_protect) return BH_SD_ERR_READ_ONLY;

    for (uint32_t i = 0U; i < count; ++i) {
        uint8_t token = 0U;
        st = write_data_checked(card,
                                in + (size_t)i * card->block_size,
                                card->block_size, &token);
        if (st == BH_SD_ERR_DETACHED) {
            return st;
        }
        if (st != BH_SD_OK) {
            /* Stop the transfer. */
            (void)stop_transmission(card, deadline);
            return st;
        }
    }

    /* Send stop token via write_data with empty data. */
    if (card->transport.write_data) {
        uint8_t stop_token = 0U;
        (void)card->transport.write_data(card->transport.ctx, NULL, 0U, 0U,
                                         &stop_token);
    }

    /* Busy handling is performed by the transport write_data path. */
    return BH_SD_OK;
}

bh_sd_status_t bh_sd_write_block(bh_sd_card_t *card, uint64_t lba, const void *buf) {
    return bh_sd_write_blocks(card, lba, 1U, buf);
}

#else /* !BH_STORAGE_ENABLE_SD */

void bh_sd_config_default(bh_sd_config_t *cfg) {
    if (cfg) memset(cfg, 0, sizeof(*cfg));
}
uint8_t bh_sd_crc7(const uint8_t *data, size_t len) { (void)data; (void)len; return 0U; }
uint16_t bh_sd_crc16(const uint8_t *data, size_t len) { (void)data; (void)len; return 0U; }
bool bh_sd_crc16_check(const uint8_t *data, size_t len, uint16_t r) {
    (void)data; (void)len; (void)r; return false;
}
void bh_sd_command_encode(uint8_t index, uint32_t arg, uint8_t frame[6]) {
    (void)index; (void)arg;
    if (frame) memset(frame, 0, 6U);
}
bh_sd_status_t bh_sd_parse_spi_r1(uint8_t raw, bh_sd_r1_t *out) {
    (void)raw; (void)out; return BH_SD_ERR_DISABLED;
}
bh_sd_status_t bh_sd_parse_native_r1(uint32_t raw, bh_sd_r1_t *out) {
    (void)raw; (void)out; return BH_SD_ERR_DISABLED;
}
bh_sd_status_t bh_sd_parse_spi_response(uint8_t c, bh_sd_rtype_t t,
                                        const uint8_t *raw, size_t len,
                                        bh_sd_response_t *out) {
    (void)c; (void)t; (void)raw; (void)len; (void)out; return BH_SD_ERR_DISABLED;
}
bh_sd_status_t bh_sd_parse_native_response(uint8_t c, bh_sd_rtype_t t,
                                           const uint8_t *raw, size_t len,
                                           bh_sd_response_t *out) {
    (void)c; (void)t; (void)raw; (void)len; (void)out; return BH_SD_ERR_DISABLED;
}
bh_sd_status_t bh_sd_parse_response(bh_sd_mode_t m, uint8_t c, bh_sd_rtype_t t,
                                    const uint8_t *raw, size_t len,
                                    bh_sd_response_t *out) {
    (void)m; (void)c; (void)t; (void)raw; (void)len; (void)out;
    return BH_SD_ERR_DISABLED;
}
bh_sd_status_t bh_sd_parse_ocr(uint32_t raw, bh_sd_ocr_t *out) {
    (void)raw; (void)out; return BH_SD_ERR_DISABLED;
}
bool bh_sd_ocr_voltage_supported(uint32_t raw, uint32_t host_window) {
    (void)raw; (void)host_window; return false;
}
bh_sd_status_t bh_sd_parse_cid(const uint8_t raw[16], bh_sd_cid_t *out) {
    (void)raw; (void)out; return BH_SD_ERR_DISABLED;
}
bh_sd_status_t bh_sd_parse_csd(const uint8_t raw[16], bh_sd_csd_t *out) {
    (void)raw; (void)out; return BH_SD_ERR_DISABLED;
}
bh_sd_status_t bh_sd_parse_scr(const uint8_t raw[8], bh_sd_scr_t *out) {
    (void)raw; (void)out; return BH_SD_ERR_DISABLED;
}
bh_sd_status_t bh_sd_card_init(bh_sd_card_t *card,
                               const bh_sd_transport_ops_t *transport,
                               const bh_sd_clock_t *clock,
                               const bh_sd_config_t *config) {
    (void)card; (void)transport; (void)clock; (void)config;
    return BH_SD_ERR_DISABLED;
}
bh_sd_status_t bh_sd_init_step(bh_sd_card_t *card) {
    (void)card; return BH_SD_ERR_DISABLED;
}
bh_sd_status_t bh_sd_init(bh_sd_card_t *card) {
    (void)card; return BH_SD_ERR_DISABLED;
}
void bh_sd_card_mark_detached(bh_sd_card_t *card) { (void)card; }
bool bh_sd_card_is_ready(const bh_sd_card_t *card) { (void)card; return false; }
bh_sd_status_t bh_sd_card_status(bh_sd_card_t *card, bh_sd_r1_t *out) {
    (void)card; (void)out; return BH_SD_ERR_DISABLED;
}
bh_sd_status_t bh_sd_card_read_scr(bh_sd_card_t *card, bh_sd_scr_t *out) {
    (void)card; (void)out; return BH_SD_ERR_DISABLED;
}
bh_sd_status_t bh_sd_read_blocks(bh_sd_card_t *card, uint64_t lba,
                                 uint32_t count, void *buf) {
    (void)card; (void)lba; (void)count; (void)buf; return BH_SD_ERR_DISABLED;
}
bh_sd_status_t bh_sd_read_block(bh_sd_card_t *card, uint64_t lba, void *buf) {
    (void)card; (void)lba; (void)buf; return BH_SD_ERR_DISABLED;
}
bh_sd_status_t bh_sd_write_blocks(bh_sd_card_t *card, uint64_t lba,
                                 uint32_t count, const void *buf) {
    (void)card; (void)lba; (void)count; (void)buf; return BH_SD_ERR_DISABLED;
}
bh_sd_status_t bh_sd_write_block(bh_sd_card_t *card, uint64_t lba, const void *buf) {
    (void)card; (void)lba; (void)buf; return BH_SD_ERR_DISABLED;
}
bh_sd_status_t bh_sd_translate_block_address(const bh_sd_card_t *card,
                                             uint64_t lba,
                                             uint32_t *out_arg) {
    (void)card; (void)lba; (void)out_arg; return BH_SD_ERR_DISABLED;
}

#endif /* BH_STORAGE_ENABLE_SD */
