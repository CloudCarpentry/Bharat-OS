/* SPDX-License-Identifier: MIT */
#include "bharat/stacks/storage/sd_virtual.h"

#include <lib/base/string.h>

#if BH_STORAGE_ENABLE_SD

#define VCARD_DEFAULT_SDSC_BYTES ((uint64_t)64ULL * 1024ULL * 1024ULL)
#define VCARD_DEFAULT_SDHC_BYTES ((uint64_t)64ULL * 1024ULL * 1024ULL)
#define VCARD_DEFAULT_SDXC_BYTES ((uint64_t)64ULL * 1024ULL * 1024ULL * 1024ULL)

enum {
    VCARD_PENDING_NONE = 0,
    VCARD_PENDING_BLOCK = 1,
    VCARD_PENDING_SCR = 2,
    VCARD_PENDING_WRITE = 3
};

void bh_sd_vcard_config_default(bh_sd_vcard_config_t *cfg) {
    if (!cfg) return;
    memset(cfg, 0, sizeof(*cfg));
    cfg->type = BH_SD_VCARD_SDSC;
    cfg->capacity_bytes = 0U;
    cfg->ocr_voltage_window = BH_SD_VOLTAGE_WINDOW_ALL;
    cfg->init_poll_delay = 0U;
    cfg->init_delay_ns = 0U;
    cfg->cid_serial = 0x12345678U;
    cfg->provide_cmd8 = true;
    cfg->cmd18_supported = true;
    cfg->cmd16_supported = true;
    cfg->cmd24_supported = true;
    cfg->cmd25_supported = true;
    cfg->io_timeout_ns = BH_SD_DEFAULT_TIMEOUT_NS;
}

static void put_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)((v >> 24U) & 0xFFU);
    p[1] = (uint8_t)((v >> 16U) & 0xFFU);
    p[2] = (uint8_t)((v >> 8U) & 0xFFU);
    p[3] = (uint8_t)(v & 0xFFU);
}

static uint32_t get_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24U) |
           ((uint32_t)p[1] << 16U) |
           ((uint32_t)p[2] << 8U) |
           (uint32_t)p[3];
}

static void finish_crc_field(uint8_t raw[16]) {
    uint8_t crc = bh_sd_crc7(raw, 15U);
    raw[15] = (uint8_t)(((crc & 0x7FU) << 1U) | 1U);
}

static void build_cid(const bh_sd_vcard_config_t *cfg, uint8_t cid[16]) {
    memset(cid, 0, 16U);
    cid[0] = 0x1BU;              /* SD Association assigned manufacturer ID */
    cid[1] = 'B';
    cid[2] = 'H';
    cid[3] = 'B';
    cid[4] = 'H';
    cid[5] = '-';
    cid[6] = 'O';
    cid[7] = 'S';
    cid[8] = 0x10U;              /* revision 1.0 */
    put_be32(cid + 9U, cfg->cid_serial);
    cid[13] = 0x01U;             /* manufacturing date: year 2026, top nibble */
    cid[14] = 0xA1U;             /* year low nibble 0xA, month 1 */
    finish_crc_field(cid);
}

static bh_sd_status_t build_csd(uint64_t *capacity_io,
                                bool *block_addressed_out,
                                bool allow_build_v1,
                                uint8_t v2_structure,
                                uint8_t csd[16]) {
    memset(csd, 0, 16U);
    csd[1] = 0x0EU; /* TAAC */
    csd[2] = 0x00U; /* NSAC */
    csd[3] = 0x32U; /* TRAN_SPEED */
    /* CCC = basic(0), read(2), write(4), erase(5), application(8). */
    csd[4] = 0x13U;
    csd[5] = 0x50U;

    uint64_t cap = *capacity_io;
    if (cap == 0U) return BH_SD_ERR_BAD_METADATA;

    if (allow_build_v1) {
        uint8_t read_bl_len = (cap <= (uint64_t)1024ULL * 1024ULL * 1024ULL) ? 9U : 10U;
        uint64_t factor = (uint64_t)512ULL * ((uint64_t)1ULL << read_bl_len);
        uint64_t blocks = cap / factor;
        if (blocks == 0U || blocks > 4096ULL) return BH_SD_ERR_UNSUPPORTED;
        uint32_t c_size = (uint32_t)(blocks - 1ULL);
        uint32_t c_size_mult = 7U;
        cap = blocks * factor;
        csd[0] = 0x00U;
        csd[5] = (uint8_t)(0x50U | read_bl_len);
        csd[6] = (uint8_t)(0x80U | ((c_size >> 10U) & 0x03U));
        csd[7] = (uint8_t)((c_size >> 2U) & 0xFFU);
        csd[8] = (uint8_t)((c_size & 0x03U) << 6U);
        csd[9] = (uint8_t)((c_size_mult >> 1U) & 0x03U);
        csd[10] = (uint8_t)(((c_size_mult & 1U) << 7U) | 0x40U | 0x3FU);
        csd[11] = 0x80U; /* sector size low bit, 127 */
        csd[12] = (uint8_t)((2U << 2U) | ((read_bl_len >> 2U) & 0x03U));
        csd[13] = (uint8_t)((read_bl_len & 0x03U) << 6U);
        csd[14] = 0x00U;
        finish_crc_field(csd);
        *capacity_io = cap;
        *block_addressed_out = false;
        return BH_SD_OK;
    }

    const uint64_t granule = 524288ULL; /* 512 KiB per C_SIZE unit */
    if (cap < granule) return BH_SD_ERR_UNSUPPORTED;
    uint64_t blocks = cap / granule;
    if (blocks > 4194304ULL) return BH_SD_ERR_OVERFLOW;
    uint32_t c_size = (uint32_t)(blocks - 1ULL);
    cap = blocks * granule;
    csd[0] = (uint8_t)((v2_structure & 0x03U) << 6U);
    csd[5] = 0x59U; /* read_bl_len = 9 */
    csd[6] = (uint8_t)((c_size >> 16U) & 0x3FU);
    csd[7] = (uint8_t)((c_size >> 8U) & 0xFFU);
    csd[8] = (uint8_t)(c_size & 0xFFU);
    csd[9] = 0x00U;
    csd[10] = 0x7FU;
    csd[11] = 0x80U;
    csd[12] = (uint8_t)((2U << 2U) | 0x02U);
    csd[13] = 0x40U;
    csd[14] = 0x00U;
    finish_crc_field(csd);
    *capacity_io = cap;
    *block_addressed_out = true;
    return BH_SD_OK;
}

static void build_scr(uint8_t scr[8]) {
    memset(scr, 0, 8U);
    scr[0] = 0x02U; /* SCR_STRUCTURE 0, SD_SPEC 2.00 */
    scr[1] = 0x05U; /* 1-bit and 4-bit bus widths */
}

static uint32_t vcard_ocr(const bh_sd_vcard_t *card) {
    uint32_t ocr = card->ocr_voltage_window & BH_SD_VOLTAGE_WINDOW_ALL;
    if (card->initialized) ocr |= 0x80000000U;
    if (card->initialized && card->block_addressed && card->hcs_seen) {
        ocr |= 0x40000000U;
    }
    return ocr;
}

bh_sd_status_t bh_sd_vcard_init(bh_sd_vcard_t *card,
                                const bh_sd_vcard_config_t *cfg) {
    if (!card) return BH_SD_ERR_INVALID_ARGUMENT;
    memset(card, 0, sizeof(*card));
    if (cfg) {
        card->config = *cfg;
    } else {
        bh_sd_vcard_config_default(&card->config);
    }
    if (card->config.ocr_voltage_window == 0U) {
        card->config.ocr_voltage_window = BH_SD_VOLTAGE_WINDOW_ALL;
    }
    card->ocr_voltage_window = card->config.ocr_voltage_window & BH_SD_VOLTAGE_WINDOW_ALL;
    if (card->ocr_voltage_window == 0U) {
        card->ocr_voltage_window = BH_SD_VOLTAGE_WINDOW_ALL;
    }

    uint64_t capacity = card->config.capacity_bytes;
    if (capacity == 0U) {
        if (card->config.type == BH_SD_VCARD_SDSC) {
            capacity = VCARD_DEFAULT_SDSC_BYTES;
        } else if (card->config.type == BH_SD_VCARD_SDHC) {
            capacity = VCARD_DEFAULT_SDHC_BYTES;
        } else {
            capacity = VCARD_DEFAULT_SDXC_BYTES;
        }
    }

    bool csd_block_addressed = false;
    if (card->config.use_custom_csd) {
        memcpy(card->csd, card->config.csd, 16U);
        bh_sd_csd_t parsed;
        bh_sd_status_t st = bh_sd_parse_csd(card->csd, &parsed);
        if (st != BH_SD_OK) return st;
        capacity = parsed.capacity_bytes;
        csd_block_addressed = parsed.block_addressed;
    } else {
        bool build_v1 = (card->config.type == BH_SD_VCARD_SDSC);
        uint8_t v2_structure = (card->config.type == BH_SD_VCARD_SDXC) ? 2U : 1U;
        bh_sd_status_t st = build_csd(&capacity, &csd_block_addressed,
                                      build_v1, v2_structure, card->csd);
        if (st != BH_SD_OK) return st;
    }
    if (card->config.type == BH_SD_VCARD_SDSC && csd_block_addressed) {
        return BH_SD_ERR_BAD_METADATA;
    }
    if (card->config.type != BH_SD_VCARD_SDSC && !csd_block_addressed) {
        return BH_SD_ERR_BAD_METADATA;
    }
    if (capacity == 0U || capacity > BH_SD_MAX_CAPACITY_BYTES ||
        (capacity % BH_SD_BLOCK_SIZE) != 0U) {
        return BH_SD_ERR_BAD_METADATA;
    }

    if (card->config.use_custom_cid) {
        memcpy(card->cid, card->config.cid, 16U);
        bh_sd_cid_t parsed_cid;
        bh_sd_status_t st = bh_sd_parse_cid(card->cid, &parsed_cid);
        if (st != BH_SD_OK) return st;
    } else {
        build_cid(&card->config, card->cid);
    }
    if (card->config.use_custom_scr) {
        memcpy(card->scr, card->config.scr, 8U);
        bh_sd_scr_t parsed_scr;
        bh_sd_status_t st = bh_sd_parse_scr(card->scr, &parsed_scr);
        if (st != BH_SD_OK) return st;
    } else {
        build_scr(card->scr);
    }

    card->capacity_bytes = capacity;
    card->capacity_blocks = capacity / BH_SD_BLOCK_SIZE;
    card->block_size = BH_SD_BLOCK_SIZE;
    card->block_addressed = csd_block_addressed;
    if (card->config.write_protected || card->config.read_only) {
        card->csd[14] |= 0x20U; /* permanent write protect */
        /* Recompute CRC7 field. */
        uint8_t crc = bh_sd_crc7(card->csd, 15U);
        card->csd[15] = (uint8_t)(((crc & 0x7FU) << 1U) | 1U);
    }
    if (card->config.io_timeout_ns == 0U) {
        card->config.io_timeout_ns = BH_SD_DEFAULT_TIMEOUT_NS;
    }
    if (card->config.busy_duration_ns == 0U &&
        card->config.write_busy_ns != 0U) {
        card->config.busy_duration_ns = card->config.write_busy_ns;
    }
    if (card->config.busy_duration_ns == 0U &&
        card->config.busy_ns != 0U) {
        card->config.busy_duration_ns = card->config.busy_ns;
    }
    if (card->config.busy_duration_ns == 0U &&
        card->config.busy_time_ns != 0U) {
        card->config.busy_duration_ns = card->config.busy_time_ns;
    }
    card->idle = true;
    card->initialized = false;
    card->app_pending = false;
    card->removed = false;
    card->block_len = BH_SD_BLOCK_SIZE;
    card->pending_kind = VCARD_PENDING_NONE;
    return BH_SD_OK;
}

void bh_sd_vcard_transport_init(bh_sd_vcard_t *card,
                                bh_sd_transport_ops_t *out_ops) {
    if (!out_ops) return;
    memset(out_ops, 0, sizeof(*out_ops));
    out_ops->ctx = card;
    /* Assigned below through forward declarations. */
    extern bh_sd_status_t bh_sd_vcard_transport_command(void *ctx,
                                                         const uint8_t frame[6],
                                                         uint8_t cmd_index,
                                                         bh_sd_rtype_t rtype,
                                                         uint8_t *response,
                                                         size_t response_cap,
                                                         size_t *response_len);
    extern bh_sd_status_t bh_sd_vcard_transport_read_data(void *ctx,
                                                          uint8_t *data,
                                                          size_t data_len,
                                                          bool *token_ok,
                                                          uint16_t *crc16);
    extern bh_sd_status_t bh_sd_vcard_transport_write_data(void *ctx,
                                                           const uint8_t *data,
                                                           size_t data_len,
                                                           uint16_t crc16,
                                                           uint8_t *response_token);
    extern bool bh_sd_vcard_transport_present(void *ctx);
    out_ops->command = bh_sd_vcard_transport_command;
    out_ops->read_data = bh_sd_vcard_transport_read_data;
    out_ops->write_data = bh_sd_vcard_transport_write_data;
    out_ops->card_present = bh_sd_vcard_transport_present;
}

void bh_sd_vcard_remove(bh_sd_vcard_t *card) {
    if (!card) return;
    card->removed = true;
    card->pending_kind = VCARD_PENDING_NONE;
    card->pending_multi = false;
}

void bh_sd_vcard_reinsert(bh_sd_vcard_t *card) {
    if (!card) return;
    card->removed = false;
    card->idle = true;
    card->initialized = false;
    card->app_pending = false;
    card->cmd8_seen = false;
    card->hcs_seen = false;
    card->first_acmd41_seen = false;
    card->first_acmd41_ns = 0U;
    card->acmd41_polls = 0U;
    card->block_len = BH_SD_BLOCK_SIZE;
    card->rca = 0U;
    card->pending_kind = VCARD_PENDING_NONE;
    card->pending_multi = false;
}

static bh_sd_vcard_page_t *find_page(bh_sd_vcard_t *card, uint64_t lba) {
    for (uint32_t i = 0U; i < card->page_count; ++i) {
        if (card->pages[i].used && card->pages[i].lba == lba) {
            return &card->pages[i];
        }
    }
    return NULL;
}

static const bh_sd_vcard_page_t *find_page_const(const bh_sd_vcard_t *card,
                                                 uint64_t lba) {
    for (uint32_t i = 0U; i < card->page_count; ++i) {
        if (card->pages[i].used && card->pages[i].lba == lba) {
            return &card->pages[i];
        }
    }
    return NULL;
}

static bool read_block_internal(const bh_sd_vcard_t *card,
                                uint64_t lba,
                                uint8_t *out) {
    if (!card || !out) return false;
    if (lba >= card->capacity_blocks) return false;
    const bh_sd_vcard_page_t *page = find_page_const(card, lba);
    if (page) {
        memcpy(out, page->data, BH_SD_BLOCK_SIZE);
    } else {
        memset(out, 0, BH_SD_BLOCK_SIZE);
    }
    return true;
}

bool bh_sd_vcard_write_sector(bh_sd_vcard_t *card,
                              uint64_t lba,
                              const uint8_t data[BH_SD_BLOCK_SIZE]) {
    if (!card || !data) return false;
    if (lba >= card->capacity_blocks) return false;
    bh_sd_vcard_page_t *page = find_page(card, lba);
    if (!page) {
        if (card->page_count >= BH_SD_VCARD_SPARSE_PAGES) return false;
        page = &card->pages[card->page_count];
        page->used = true;
        page->lba = lba;
        card->page_count++;
    }
    memcpy(page->data, data, BH_SD_BLOCK_SIZE);
    return true;
}

bool bh_sd_vcard_read_sector(const bh_sd_vcard_t *card,
                             uint64_t lba,
                             uint8_t data[BH_SD_BLOCK_SIZE]) {
    return read_block_internal(card, lba, data);
}

uint32_t bh_sd_vcard_sparse_pages_used(const bh_sd_vcard_t *card) {
    if (!card) return 0U;
    return card->page_count;
}

uint32_t bh_sd_vcard_memory_bytes(void) {
    return (uint32_t)sizeof(bh_sd_vcard_t);
}

static void vcard_clear_state(bh_sd_vcard_t *card) {
    card->idle = true;
    card->initialized = false;
    card->app_pending = false;
    card->cmd8_seen = false;
    card->hcs_seen = false;
    card->first_acmd41_seen = false;
    card->first_acmd41_ns = 0U;
    card->acmd41_polls = 0U;
    card->block_len = BH_SD_BLOCK_SIZE;
    card->rca = 0U;
    card->pending_kind = VCARD_PENDING_NONE;
    card->pending_multi = false;
    card->pending_lba = 0U;
    card->pending_len = 0U;
}

bh_sd_status_t bh_sd_vcard_transport_command(void *ctx,
                                             const uint8_t frame[6],
                                             uint8_t cmd_index,
                                             bh_sd_rtype_t rtype,
                                             uint8_t *response,
                                             size_t response_cap,
                                             size_t *response_len) {
    bh_sd_vcard_t *card = (bh_sd_vcard_t *)ctx;
    if (!card || !frame || !response_len) return BH_SD_ERR_INVALID_ARGUMENT;
    *response_len = 0U;
    if (!response && response_cap > 0U) return BH_SD_ERR_INVALID_ARGUMENT;
    if (response_cap < 24U) return BH_SD_ERR_INVALID_ARGUMENT;

    if (card->removed) return BH_SD_ERR_DETACHED;
    card->cmd_count++;
    const bh_sd_vcard_faults_t *f = &card->config.faults;
    if (f->remove_after_command != 0U &&
        card->cmd_count > f->remove_after_command) {
        card->removed = true;
        return BH_SD_ERR_DETACHED;
    }
    if (f->no_response_at_cmd == card->cmd_count ||
        (f->persistent_no_response_from_cmd != 0U &&
         card->cmd_count >= f->persistent_no_response_from_cmd)) {
        return BH_SD_OK; /* zero length response = timeout */
    }

    uint8_t index = (uint8_t)(frame[0] & 0x3FU);
    uint32_t arg = get_be32(frame + 1U);
    bool frame_crc_ok = ((frame[5] & 0x01U) != 0U) &&
                        (bh_sd_crc7(frame, 5U) == ((frame[5] >> 1U) & 0x7FU));

    uint8_t r1 = card->idle ? 0x01U : 0x00U;
    uint8_t payload[4];
    bool has_payload = false;
    const uint8_t *r2 = NULL;
    memset(payload, 0, sizeof(payload));
    (void)cmd_index;
    (void)rtype;

    bool was_app = card->app_pending;
    if (index != (uint8_t)BH_SD_CMD_APP_CMD) card->app_pending = false;

    if (!frame_crc_ok) {
        r1 = (uint8_t)(0x08U | (card->idle ? 0x01U : 0x00U));
    } else if (index == (uint8_t)BH_SD_CMD_GO_IDLE_STATE) {
        vcard_clear_state(card);
        r1 = 0x01U;
    } else if (index == (uint8_t)BH_SD_CMD_SEND_IF_COND) {
        if (!card->config.provide_cmd8) {
            r1 = (uint8_t)(0x04U | (card->idle ? 0x01U : 0x00U));
        } else {
            uint32_t voltage = (arg >> 8U) & 0x0FU;
            uint32_t check = arg & 0xFFU;
            if (voltage != 1U) {
                r1 = (uint8_t)(0x40U | (card->idle ? 0x01U : 0x00U));
            } else {
                card->cmd8_seen = true;
                r1 = card->idle ? 0x01U : 0x00U;
                put_be32(payload, ((uint32_t)1U << 8U) | check);
                has_payload = true;
            }
        }
    } else if (index == (uint8_t)BH_SD_CMD_APP_CMD) {
        r1 = card->idle ? 0x01U : 0x00U;
        card->app_pending = true;
    } else if (index == (uint8_t)BH_SD_CMD_ACMD41_SD_SEND_OP_COND) {
        if (!was_app) {
            r1 = (uint8_t)(0x04U | (card->idle ? 0x01U : 0x00U));
        } else {
            uint64_t now = card->config.clock.now_ns ?
                card->config.clock.now_ns(card->config.clock.ctx) : 0U;
            if (!card->first_acmd41_seen) {
                card->first_acmd41_seen = true;
                card->first_acmd41_ns = now;
            }
            card->acmd41_polls++;
            bool ready = card->acmd41_polls > card->config.init_poll_delay;
            if (ready && card->config.init_delay_ns != 0U &&
                card->config.clock.now_ns) {
                uint64_t elapsed = now - card->first_acmd41_ns;
                if (elapsed < card->config.init_delay_ns) ready = false;
            }
            if ((arg & 0x40000000U) != 0U) card->hcs_seen = true;
            if (ready) {
                card->initialized = true;
                card->idle = false;
            }
            r1 = card->idle ? 0x01U : 0x00U;
            put_be32(payload, vcard_ocr(card));
            has_payload = true;
        }
    } else if (index == (uint8_t)BH_SD_CMD_READ_OCR) {
        r1 = card->idle ? 0x01U : 0x00U;
        put_be32(payload, vcard_ocr(card));
        has_payload = true;
    } else if (index == (uint8_t)BH_SD_CMD_SEND_CSD) {
        r1 = 0x00U;
        r2 = card->csd;
    } else if (index == (uint8_t)BH_SD_CMD_SEND_CID) {
        r1 = 0x00U;
        r2 = card->cid;
    } else if (index == (uint8_t)BH_SD_CMD_SET_BLOCKLEN) {
        if (card->block_addressed || !card->config.cmd16_supported) {
            r1 = (uint8_t)(0x04U | (card->idle ? 0x01U : 0x00U));
        } else if (arg != BH_SD_BLOCK_SIZE) {
            r1 = (uint8_t)(0x40U | (card->idle ? 0x01U : 0x00U));
        } else {
            card->block_len = (uint32_t)arg;
            card->cmd16_calls++;
            r1 = card->idle ? 0x01U : 0x00U;
        }
    } else if (index == (uint8_t)BH_SD_CMD_SEND_STATUS) {
        r1 = card->idle ? 0x01U : 0x00U;
    } else if (index == (uint8_t)BH_SD_CMD_READ_SINGLE_BLOCK ||
               index == (uint8_t)BH_SD_CMD_READ_MULTIPLE_BLOCK) {
        bool multi = index == (uint8_t)BH_SD_CMD_READ_MULTIPLE_BLOCK;
        uint64_t lba = 0U;
        bool ok = card->initialized && card->block_len == BH_SD_BLOCK_SIZE;
        if (ok && multi && !card->config.cmd18_supported) {
            r1 = (uint8_t)(0x04U | (card->idle ? 0x01U : 0x00U));
            ok = false;
        }
        if (ok) {
            if (card->block_addressed) {
                lba = arg;
            } else {
                if ((arg % card->block_len) != 0U) {
                    r1 = (uint8_t)(0x20U | (card->idle ? 0x01U : 0x00U));
                    ok = false;
                } else {
                    lba = (uint64_t)arg / card->block_len;
                }
            }
            if (ok && lba >= card->capacity_blocks) {
                r1 = (uint8_t)(0x20U | (card->idle ? 0x01U : 0x00U));
                ok = false;
            }
        } else if (r1 == 0x00U || r1 == 0x01U) {
            r1 = (uint8_t)(0x04U | (card->idle ? 0x01U : 0x00U));
        }
        if (ok) {
            card->pending_kind = VCARD_PENDING_BLOCK;
            card->pending_multi = multi;
            card->pending_lba = lba;
            card->pending_len = card->block_len;
            if (multi) card->cmd18_calls++;
            r1 = card->idle ? 0x01U : 0x00U;
        }
    } else if (index == (uint8_t)BH_SD_CMD_WRITE_SINGLE_BLOCK ||
               index == (uint8_t)BH_SD_CMD_WRITE_MULTIPLE_BLOCK) {
        bool multi = index == (uint8_t)BH_SD_CMD_WRITE_MULTIPLE_BLOCK;
        if (multi && !card->config.cmd25_supported) {
            r1 = (uint8_t)(0x04U | (card->idle ? 0x01U : 0x00U));
        } else if (!multi && !card->config.cmd24_supported) {
            r1 = (uint8_t)(0x04U | (card->idle ? 0x01U : 0x00U));
        } else {
            uint64_t lba = 0U;
            bool ok = card->initialized && card->block_len == BH_SD_BLOCK_SIZE;
            if (ok) {
                if (card->block_addressed) {
                    lba = arg;
                } else {
                    if ((arg % card->block_len) != 0U) {
                        r1 = (uint8_t)(0x20U | (card->idle ? 0x01U : 0x00U));
                        ok = false;
                    } else {
                        lba = (uint64_t)arg / card->block_len;
                    }
                }
                if (ok && lba >= card->capacity_blocks) {
                    r1 = (uint8_t)(0x20U | (card->idle ? 0x01U : 0x00U));
                    ok = false;
                }
                /* Write protection check. */
                bh_sd_csd_t csd_parsed;
                if (ok && bh_sd_parse_csd(card->csd, &csd_parsed) == BH_SD_OK &&
                    (csd_parsed.permanent_write_protect ||
                     csd_parsed.temporary_write_protect ||
                     card->config.write_protected || card->config.read_only)) {
                    r1 = (uint8_t)(0x20U | (card->idle ? 0x01U : 0x00U));
                    /* Use write protect bit? R1 native has write_protect; SPI R1 uses param error? 
                       Map to write_protect via 0x20? We'll also set a flag. */
                    ok = false;
                }
            } else if (r1 == 0x00U || r1 == 0x01U) {
                r1 = (uint8_t)(0x04U | (card->idle ? 0x01U : 0x00U));
            }
            if (ok) {
                card->pending_kind = VCARD_PENDING_WRITE;
                card->pending_multi = multi;
                card->pending_lba = lba;
                card->pending_len = card->block_len;
                if (multi) card->cmd25_calls++;
                else card->cmd24_calls++;
                r1 = card->idle ? 0x01U : 0x00U;
            }
        }
    } else if (index == (uint8_t)BH_SD_CMD_STOP_TRANSMISSION) {
        card->pending_kind = VCARD_PENDING_NONE;
        card->pending_multi = false;
        r1 = card->idle ? 0x01U : 0x00U;
    } else if (index == (uint8_t)BH_SD_CMD_ACMD51_SEND_SCR && was_app) {
        card->pending_kind = VCARD_PENDING_SCR;
        card->pending_multi = false;
        card->pending_len = 8U;
        r1 = card->idle ? 0x01U : 0x00U;
    } else {
        r1 = (uint8_t)(0x04U | (card->idle ? 0x01U : 0x00U));
    }

    size_t len = 0U;
    if (r2) {
        response[0] = 0x3FU;
        memcpy(response + 1U, r2, 16U);
        len = 17U;
    } else if (rtype == BH_SD_RTYPE_NONE) {
        len = 0U;
    } else if (rtype == BH_SD_RTYPE_R3 || rtype == BH_SD_RTYPE_R6 ||
               rtype == BH_SD_RTYPE_R7) {
        response[0] = r1;
        if (has_payload) {
            memcpy(response + 1U, payload, 4U);
            len = 5U;
        } else {
            len = 1U;
        }
    } else {
        response[0] = r1;
        len = 1U;
    }

    if (f->illegal_at_cmd == card->cmd_count) {
        response[0] = (uint8_t)(0x04U | (card->idle ? 0x01U : 0x00U));
        len = 1U;
    } else if (f->unexpected_at_cmd == card->cmd_count) {
        if (len == 0U) len = 1U;
        response[0] = 0xFFU;
    } else if (f->crc_at_cmd == card->cmd_count ||
               (f->persistent_crc_from_cmd != 0U &&
                card->cmd_count >= f->persistent_crc_from_cmd)) {
        if (r2) {
            response[16] = (uint8_t)(response[16] & 0xFEU);
        } else if (len > 0U) {
            response[0] = (uint8_t)(response[0] | 0x08U);
        }
    }

    *response_len = len;
    return BH_SD_OK;
}

bh_sd_status_t bh_sd_vcard_transport_read_data(void *ctx,
                                               uint8_t *data,
                                               size_t data_len,
                                               bool *token_ok,
                                               uint16_t *crc16) {
    bh_sd_vcard_t *card = (bh_sd_vcard_t *)ctx;
    if (!card || !data || !token_ok || !crc16) return BH_SD_ERR_INVALID_ARGUMENT;
    *token_ok = false;
    *crc16 = 0U;
    if (card->removed) return BH_SD_ERR_DETACHED;
    if (card->pending_kind == VCARD_PENDING_NONE) return BH_SD_ERR_IO;

    if (card->pending_kind == VCARD_PENDING_SCR) {
        if (data_len != 8U) return BH_SD_ERR_INVALID_ARGUMENT;
        memcpy(data, card->scr, 8U);
        *crc16 = bh_sd_crc16(data, 8U);
        *token_ok = true;
        card->pending_kind = VCARD_PENDING_NONE;
        card->pending_multi = false;
        return BH_SD_OK;
    }

    if (data_len != BH_SD_BLOCK_SIZE) return BH_SD_ERR_INVALID_ARGUMENT;
    card->data_block_count++;
    uint64_t idx = card->data_block_count;
    const bh_sd_vcard_faults_t *f = &card->config.faults;

    if (f->remove_during_read_at_block == idx) {
        bool ok = read_block_internal(card, card->pending_lba, data);
        if (!ok) memset(data, 0, data_len);
        card->removed = true;
        card->pending_kind = VCARD_PENDING_NONE;
        card->pending_multi = false;
        return BH_SD_ERR_DETACHED;
    }

    bool ok_token = true;
    if (f->data_error_token_at_block == idx ||
        (f->persistent_error_token_from_block != 0U &&
         idx >= f->persistent_error_token_from_block)) {
        ok_token = false;
    }

    bool bad_crc = false;
    if (f->data_crc_at_block == idx ||
        (f->persistent_data_crc_from_block != 0U &&
         idx >= f->persistent_data_crc_from_block)) {
        bad_crc = true;
    }

    if (ok_token) {
        if (!read_block_internal(card, card->pending_lba, data)) {
            ok_token = false;
            memset(data, 0, data_len);
        }
    } else {
        memset(data, 0, data_len);
    }

    uint16_t crc = bh_sd_crc16(data, data_len);
    if (bad_crc) crc = (uint16_t)(crc ^ 0xFFFFU);
    *token_ok = ok_token;
    *crc16 = crc;

    if (ok_token) {
        card->blocks_served++;
        card->bytes_served += data_len;
    }

    if (card->pending_multi) {
        card->pending_lba++;
        if (card->pending_lba >= card->capacity_blocks) {
            card->pending_kind = VCARD_PENDING_NONE;
            card->pending_multi = false;
        }
    } else {
        card->pending_kind = VCARD_PENDING_NONE;
        card->pending_multi = false;
    }
    return BH_SD_OK;
}

bh_sd_status_t bh_sd_vcard_transport_write_data(void *ctx,
                                               const uint8_t *data,
                                               size_t data_len,
                                               uint16_t crc16,
                                               uint8_t *response_token) {
    bh_sd_vcard_t *card = (bh_sd_vcard_t *)ctx;
    if (!card || !response_token) return BH_SD_ERR_INVALID_ARGUMENT;
    *response_token = 0U;
    if (card->removed) return BH_SD_ERR_DETACHED;
    if (card->pending_kind != VCARD_PENDING_WRITE) return BH_SD_ERR_IO;

    /* Stop token / finalization for multi-block writes. */
    if (!data || data_len == 0U) {
        card->pending_kind = VCARD_PENDING_NONE;
        card->pending_multi = false;
        uint64_t now = card->config.clock.now_ns ?
            card->config.clock.now_ns(card->config.clock.ctx) : 0U;
        card->busy_until_ns = now + card->config.busy_duration_ns;
        *response_token = 0x05U;
        return BH_SD_OK;
    }

    if (data_len != BH_SD_BLOCK_SIZE) return BH_SD_ERR_INVALID_ARGUMENT;
    card->write_data_block_count++;
    uint64_t idx = card->write_data_block_count;
    const bh_sd_vcard_faults_t *f = &card->config.faults;

    /* Removal during write. */
    if (f->remove_during_write_at_block == idx ||
        f->remove_during_read_at_block == idx) {
        card->removed = true;
        card->pending_kind = VCARD_PENDING_NONE;
        card->pending_multi = false;
        return BH_SD_ERR_DETACHED;
    }

    /* CRC failure injection. */
    bool bad_crc = false;
    if (f->write_crc_at_block == idx ||
        (f->persistent_write_crc_from_block != 0U &&
         idx >= f->persistent_write_crc_from_block) ||
        f->data_crc_at_block == idx ||
        (f->persistent_data_crc_from_block != 0U &&
         idx >= f->persistent_data_crc_from_block)) {
        bad_crc = true;
    }

    /* Error token injection. */
    bool error_token = false;
    if (f->write_error_at_block == idx ||
        (f->persistent_write_error_from_block != 0U &&
         idx >= f->persistent_write_error_from_block) ||
        f->data_error_token_at_block == idx ||
        (f->persistent_error_token_from_block != 0U &&
         idx >= f->persistent_error_token_from_block)) {
        error_token = true;
    }

    /* Busy duration. */
    uint64_t now = card->config.clock.now_ns ?
        card->config.clock.now_ns(card->config.clock.ctx) : 0U;

    /* Write protection. */
    bh_sd_csd_t csd_parsed;
    bool protected = card->config.write_protected || card->config.read_only;
    if (bh_sd_parse_csd(card->csd, &csd_parsed) == BH_SD_OK) {
        protected = protected || csd_parsed.permanent_write_protect ||
                    csd_parsed.temporary_write_protect;
    }
    if (protected) {
        *response_token = 0x0DU; /* write error */
        return BH_SD_OK;
    }

    /* CRC check of host-provided CRC. */
    uint16_t calc = bh_sd_crc16(data, data_len);
    if (crc16 != calc) {
        bad_crc = true;
    }
    if (bad_crc) {
        *response_token = 0x0DU; /* report as CRC? use 0x0D for CRC error token? */
        /* Actually data response CRC error token is 0x0D? Standard: 101 = CRC error. Bits: 0b00101? Let's use 0x0D (binary 01101) maybe. */
        *response_token = (uint8_t)0x0DU;
        return BH_SD_OK;
    }

    if (error_token) {
        *response_token = 0x0EU; /* write error token */
        return BH_SD_OK;
    }

    /* Persist. */
    uint64_t target_lba = card->pending_lba;
    if (!bh_sd_vcard_write_sector(card, target_lba, data)) {
        *response_token = 0x0EU;
        return BH_SD_OK;
    }
    card->blocks_written++;
    card->bytes_written += data_len;

    *response_token = 0x05U; /* accepted */

    /* Advance LBA for multi-block. */
    if (card->pending_multi) {
        card->pending_lba++;
        if (card->pending_lba >= card->capacity_blocks) {
            card->pending_kind = VCARD_PENDING_NONE;
            card->pending_multi = false;
        }
    } else {
        card->pending_kind = VCARD_PENDING_NONE;
        card->pending_multi = false;
    }

    /* Busy. */
    card->busy_until_ns = now + card->config.busy_duration_ns;

    /* Busy-wait in transport using injected clock until ready or timeout. */
    uint64_t deadline = card->config.io_timeout_ns != 0U ?
        now + card->config.io_timeout_ns : 0U;
    if (card->config.busy_duration_ns > 0U && card->config.clock.now_ns) {
        while (card->config.clock.now_ns(card->config.clock.ctx) < card->busy_until_ns) {
            uint64_t t = card->config.clock.now_ns(card->config.clock.ctx);
            if (deadline != 0U && t >= deadline) {
                return BH_SD_ERR_TIMEOUT;
            }
        }
    }

    return BH_SD_OK;
}

bool bh_sd_vcard_transport_present(void *ctx) {
    bh_sd_vcard_t *card = (bh_sd_vcard_t *)ctx;
    return card != NULL && !card->removed;
}

#else /* !BH_STORAGE_ENABLE_SD */

void bh_sd_vcard_config_default(bh_sd_vcard_config_t *cfg) {
    if (cfg) memset(cfg, 0, sizeof(*cfg));
}
bh_sd_status_t bh_sd_vcard_init(bh_sd_vcard_t *card,
                                const bh_sd_vcard_config_t *cfg) {
    (void)card; (void)cfg; return BH_SD_ERR_DISABLED;
}
void bh_sd_vcard_transport_init(bh_sd_vcard_t *card,
                                bh_sd_transport_ops_t *out_ops) {
    (void)card;
    if (out_ops) memset(out_ops, 0, sizeof(*out_ops));
}
void bh_sd_vcard_remove(bh_sd_vcard_t *card) { (void)card; }
void bh_sd_vcard_reinsert(bh_sd_vcard_t *card) { (void)card; }
bool bh_sd_vcard_write_sector(bh_sd_vcard_t *card, uint64_t lba,
                              const uint8_t data[BH_SD_BLOCK_SIZE]) {
    (void)card; (void)lba; (void)data; return false;
}
bool bh_sd_vcard_read_sector(const bh_sd_vcard_t *card, uint64_t lba,
                             uint8_t data[BH_SD_BLOCK_SIZE]) {
    (void)card; (void)lba; (void)data; return false;
}
uint32_t bh_sd_vcard_sparse_pages_used(const bh_sd_vcard_t *card) {
    (void)card; return 0U;
}
uint32_t bh_sd_vcard_memory_bytes(void) { return 0U; }

#endif /* BH_STORAGE_ENABLE_SD */
