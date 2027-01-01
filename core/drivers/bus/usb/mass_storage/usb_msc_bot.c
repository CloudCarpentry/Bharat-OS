// SPDX-License-Identifier: MIT
#include "usb_msc_bot.h"

/* Internal BOT phase identifiers. */
enum {
    BOT_PHASE_CBW = 1,
    BOT_PHASE_DATA = 2,
    BOT_PHASE_CSW = 3
};

static void zero_bytes(void *ptr, size_t len)
{
    uint8_t *p = (uint8_t *)ptr;
    for (size_t i = 0u; i < len; i++) {
        p[i] = 0u;
    }
}

bh_usb_msc_status_t bh_usb_msc_cbw_build(const bh_usb_msc_cbw_t *cbw,
                                         uint8_t out[BH_USB_MSC_CBW_SIZE])
{
    if (cbw == NULL || out == NULL) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    if ((cbw->flags & (uint8_t)(~BH_USB_MSC_CBW_FLAG_MASK)) != 0u) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    if (cbw->lun > BH_USB_MSC_MAX_LUN) {
        return BH_USB_MSC_ERR_LUN_OUT_OF_RANGE;
    }
    if (cbw->cb_length == 0u || cbw->cb_length > BH_USB_MSC_MAX_CDB_LENGTH) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    if ((cbw->flags & BH_USB_MSC_CBW_FLAG_IN) != 0u && cbw->data_transfer_length == 0u) {
        /* Allowed by the wire format; no extra restriction. */
    }
    zero_bytes(out, BH_USB_MSC_CBW_SIZE);
    bh_usb_msc_write_le32(out + 0u, BH_USB_MSC_CBW_SIGNATURE);
    bh_usb_msc_write_le32(out + 4u, cbw->tag);
    bh_usb_msc_write_le32(out + 8u, cbw->data_transfer_length);
    out[12] = cbw->flags;
    out[13] = (uint8_t)(cbw->lun & BH_USB_MSC_CBW_LUN_MASK);
    out[14] = (uint8_t)(cbw->cb_length & BH_USB_MSC_CBW_CBLEN_MASK);
    for (uint8_t i = 0u; i < cbw->cb_length; i++) {
        out[15u + (size_t)i] = cbw->cdb[i];
    }
    return BH_USB_MSC_STATUS_OK;
}

bh_usb_msc_status_t bh_usb_msc_cbw_parse(const uint8_t *wire, size_t len,
                                         bh_usb_msc_cbw_t *out)
{
    uint32_t signature;
    uint8_t flags;
    uint8_t lun;
    uint8_t cb_length;
    bh_usb_msc_cbw_t cbw;

    if (wire == NULL || out == NULL) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    if (len != BH_USB_MSC_CBW_SIZE) {
        return BH_USB_MSC_ERR_PROTOCOL;
    }
    signature = bh_usb_msc_read_le32(wire + 0u);
    if (signature != BH_USB_MSC_CBW_SIGNATURE) {
        return BH_USB_MSC_ERR_BAD_SIGNATURE;
    }
    flags = wire[12];
    lun = wire[13];
    cb_length = wire[14];
    if ((flags & (uint8_t)(~BH_USB_MSC_CBW_FLAG_MASK)) != 0u) {
        return BH_USB_MSC_ERR_PROTOCOL;
    }
    if (lun > BH_USB_MSC_MAX_LUN || (lun & (uint8_t)(~BH_USB_MSC_CBW_LUN_MASK)) != 0u) {
        return BH_USB_MSC_ERR_LUN_OUT_OF_RANGE;
    }
    if (cb_length == 0u || cb_length > BH_USB_MSC_MAX_CDB_LENGTH ||
        (cb_length & (uint8_t)(~BH_USB_MSC_CBW_CBLEN_MASK)) != 0u) {
        return BH_USB_MSC_ERR_PROTOCOL;
    }
    cbw.tag = bh_usb_msc_read_le32(wire + 4u);
    cbw.data_transfer_length = bh_usb_msc_read_le32(wire + 8u);
    cbw.flags = flags;
    cbw.lun = lun;
    cbw.cb_length = cb_length;
    zero_bytes(cbw.cdb, sizeof(cbw.cdb));
    for (uint8_t i = 0u; i < cb_length; i++) {
        cbw.cdb[i] = wire[15u + (size_t)i];
    }
    for (size_t i = 15u + (size_t)cb_length; i < BH_USB_MSC_CBW_SIZE; i++) {
        if (wire[i] != 0u) {
            return BH_USB_MSC_ERR_PROTOCOL;
        }
    }
    *out = cbw;
    return BH_USB_MSC_STATUS_OK;
}

bh_usb_msc_status_t bh_usb_msc_csw_build(const bh_usb_msc_csw_t *csw,
                                         uint8_t out[BH_USB_MSC_CSW_SIZE])
{
    if (csw == NULL || out == NULL) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    if (csw->status > BH_USB_MSC_CSW_STATUS_PHASE_ERROR) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    bh_usb_msc_write_le32(out + 0u, BH_USB_MSC_CSW_SIGNATURE);
    bh_usb_msc_write_le32(out + 4u, csw->tag);
    bh_usb_msc_write_le32(out + 8u, csw->data_residue);
    out[12] = csw->status;
    return BH_USB_MSC_STATUS_OK;
}

bh_usb_msc_status_t bh_usb_msc_csw_parse(const uint8_t *wire, size_t len,
                                         bh_usb_msc_csw_t *out)
{
    bh_usb_msc_csw_t csw;
    if (wire == NULL || out == NULL) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    if (len != BH_USB_MSC_CSW_SIZE) {
        return BH_USB_MSC_ERR_PROTOCOL;
    }
    csw.signature = bh_usb_msc_read_le32(wire + 0u);
    if (csw.signature != BH_USB_MSC_CSW_SIGNATURE) {
        return BH_USB_MSC_ERR_BAD_SIGNATURE;
    }
    csw.tag = bh_usb_msc_read_le32(wire + 4u);
    csw.data_residue = bh_usb_msc_read_le32(wire + 8u);
    csw.status = wire[12];
    if (csw.status > BH_USB_MSC_CSW_STATUS_PHASE_ERROR) {
        return BH_USB_MSC_ERR_PROTOCOL;
    }
    *out = csw;
    return BH_USB_MSC_STATUS_OK;
}

static void bot_finalize(bh_usb_msc_bot_t *bot, bh_usb_msc_status_t status)
{
    bot->state = (status == BH_USB_MSC_ERR_DISCONNECTED) ?
                     BH_USB_MSC_BOT_DISCONNECTED : BH_USB_MSC_BOT_IDLE;
    bot->result.status = status;
    bot->tx_in_flight = false;
    bot->cancel_pending = false;
    bot->timed_out = false;
    bot->active_phase = 0u;
    bot->commands_completed++;
}

static bh_usb_msc_status_t bot_reset_recovery_internal(bh_usb_msc_bot_t *bot,
                                                       bh_usb_msc_status_t final_status)
{
    bh_usb_msc_status_t st;
    if (bot->transport == NULL || bot->transport->reset_recovery == NULL) {
        bot_finalize(bot, BH_USB_MSC_ERR_RESET);
        return BH_USB_MSC_ERR_RESET;
    }
    if (bot->reset_recoveries >= BH_USB_MSC_MAX_RESET_RECOVERIES) {
        bot_finalize(bot, final_status);
        return final_status;
    }
    bot->reset_recoveries++;
    bot->resets++;
    bot->state = BH_USB_MSC_BOT_RESET_RECOVERY;
    st = bot->transport->reset_recovery(bot->transport_ctx);
    if (st != BH_USB_MSC_STATUS_OK) {
        bot_finalize(bot, BH_USB_MSC_ERR_RESET);
        return BH_USB_MSC_ERR_RESET;
    }
    bot_finalize(bot, final_status);
    return final_status;
}

static bh_usb_msc_status_t bot_handle_transport_error(bh_usb_msc_bot_t *bot,
                                                      bh_usb_msc_status_t status)
{
    switch (status) {
    case BH_USB_MSC_ERR_STALLED:
        bot->stalls++;
        if (bot->active_phase == BOT_PHASE_DATA) {
            /* Data phase stall: reset recovery, no automatic replay. */
        }
        return bot_reset_recovery_internal(bot, BH_USB_MSC_ERR_STALLED);
    case BH_USB_MSC_ERR_RESET:
        return bot_reset_recovery_internal(bot, BH_USB_MSC_ERR_RESET);
    case BH_USB_MSC_ERR_DISCONNECTED:
    case BH_USB_MSC_ERR_NO_DEVICE:
        bot->disconnects++;
        bot_finalize(bot, BH_USB_MSC_ERR_DISCONNECTED);
        return BH_USB_MSC_ERR_DISCONNECTED;
    case BH_USB_MSC_ERR_TIMEOUT:
        bot->timeouts++;
        bot_finalize(bot, BH_USB_MSC_ERR_TIMEOUT);
        return BH_USB_MSC_ERR_TIMEOUT;
    case BH_USB_MSC_ERR_CANCELLED:
        bot_finalize(bot, BH_USB_MSC_ERR_CANCELLED);
        return BH_USB_MSC_ERR_CANCELLED;
    case BH_USB_MSC_ERR_INCOMPLETE:
        bot_finalize(bot, BH_USB_MSC_ERR_INCOMPLETE);
        return BH_USB_MSC_ERR_INCOMPLETE;
    default:
        if (status == BH_USB_MSC_STATUS_OK || status == BH_USB_MSC_STATUS_IN_PROGRESS) {
            bot_finalize(bot, BH_USB_MSC_ERR_IO);
            return BH_USB_MSC_ERR_IO;
        }
        bot_finalize(bot, status);
        return status;
    }
}

static bh_usb_msc_status_t bot_build_phase_request(bh_usb_msc_bot_t *bot,
                                                   bh_usb_msc_bulk_request_t *req)
{
    if (bot->active_phase == BOT_PHASE_CBW) {
        req->endpoint_address = bot->config.bulk_out_endpoint;
        req->direction = BH_USB_MSC_DIR_OUT;
        req->out_data = bot->cbw_wire;
        req->in_data = NULL;
        req->length = BH_USB_MSC_CBW_SIZE;
    } else if (bot->active_phase == BOT_PHASE_DATA) {
        req->endpoint_address = (bot->active_direction == BH_USB_MSC_DIR_IN) ?
                                    bot->config.bulk_in_endpoint :
                                    bot->config.bulk_out_endpoint;
        req->direction = bot->active_direction;
        req->out_data = (bot->active_direction == BH_USB_MSC_DIR_OUT) ? bot->active_data : NULL;
        req->in_data = (bot->active_direction == BH_USB_MSC_DIR_IN) ? bot->active_data : NULL;
        req->length = bot->active_length;
    } else {
        req->endpoint_address = bot->config.bulk_in_endpoint;
        req->direction = BH_USB_MSC_DIR_IN;
        req->out_data = NULL;
        req->in_data = bot->csw_wire;
        req->length = BH_USB_MSC_CSW_SIZE;
    }
    req->timeout_ns = (bot->deadline_ns > 0u) ? bot->deadline_ns : 0u;
    return BH_USB_MSC_STATUS_OK;
}

static bh_usb_msc_status_t bot_validate_csw(bh_usb_msc_bot_t *bot,
                                            const uint8_t *wire,
                                            size_t bytes)
{
    bh_usb_msc_csw_t csw;
    bh_usb_msc_status_t st;
    uint64_t expected;
    uint64_t actual;

    if (bytes != BH_USB_MSC_CSW_SIZE) {
        bot_finalize(bot, BH_USB_MSC_ERR_INCOMPLETE);
        return BH_USB_MSC_ERR_INCOMPLETE;
    }
    st = bh_usb_msc_csw_parse(wire, bytes, &csw);
    if (st != BH_USB_MSC_STATUS_OK) {
        bot_finalize(bot, st);
        return st;
    }
    bot->result.csw = csw;
    bot->result.csw_valid = true;
    if (csw.tag != bot->active_tag) {
        bot_finalize(bot, BH_USB_MSC_ERR_BAD_TAG);
        return BH_USB_MSC_ERR_BAD_TAG;
    }
    expected = (uint64_t)bot->active_length;
    actual = (uint64_t)bot->active_transferred;
    if (actual > expected) {
        bot_finalize(bot, BH_USB_MSC_ERR_PROTOCOL);
        return BH_USB_MSC_ERR_PROTOCOL;
    }
    if ((uint64_t)csw.data_residue != expected - actual) {
        bot_finalize(bot, BH_USB_MSC_ERR_BAD_RESIDUE);
        return BH_USB_MSC_ERR_BAD_RESIDUE;
    }
    bot->result.residue = csw.data_residue;
    bot->result.data_transferred = bot->active_transferred;
    if (csw.status == BH_USB_MSC_CSW_STATUS_FAILED) {
        bot_finalize(bot, BH_USB_MSC_ERR_FAILED);
        return BH_USB_MSC_ERR_FAILED;
    }
    if (csw.status == BH_USB_MSC_CSW_STATUS_PHASE_ERROR) {
        bot->phase_errors++;
        return bot_reset_recovery_internal(bot, BH_USB_MSC_ERR_PHASE_ERROR);
    }
    if (actual < expected) {
        /* A short transfer with a matching residue is explicitly incomplete. */
        bot_finalize(bot, BH_USB_MSC_ERR_INCOMPLETE);
        return BH_USB_MSC_ERR_INCOMPLETE;
    }
    bot_finalize(bot, BH_USB_MSC_STATUS_OK);
    return BH_USB_MSC_STATUS_OK;
}

static bh_usb_msc_status_t bot_process_phase_result(bh_usb_msc_bot_t *bot,
                                                    bh_usb_msc_status_t status,
                                                    size_t transferred)
{
    if (status != BH_USB_MSC_STATUS_OK) {
        return bot_handle_transport_error(bot, status);
    }
    if (bot->active_phase == BOT_PHASE_CBW) {
        if (transferred != BH_USB_MSC_CBW_SIZE) {
            bot_finalize(bot, BH_USB_MSC_ERR_INCOMPLETE);
            return BH_USB_MSC_ERR_INCOMPLETE;
        }
        if (bot->active_length > 0u && bot->active_direction != BH_USB_MSC_DIR_NONE) {
            bot->active_phase = BOT_PHASE_DATA;
            bot->active_transferred = 0u;
        } else {
            bot->active_phase = BOT_PHASE_CSW;
            bot->active_transferred = 0u;
        }
        return BH_USB_MSC_STATUS_IN_PROGRESS; /* advance to next phase */
    }
    if (bot->active_phase == BOT_PHASE_DATA) {
        if (transferred > bot->active_length) {
            bot_finalize(bot, BH_USB_MSC_ERR_PROTOCOL);
            return BH_USB_MSC_ERR_PROTOCOL;
        }
        bot->active_transferred = transferred;
        bot->result.data_transferred = transferred;
        bot->active_phase = BOT_PHASE_CSW;
        return BH_USB_MSC_STATUS_IN_PROGRESS;
    }
    if (bot->active_phase == BOT_PHASE_CSW) {
        return bot_validate_csw(bot, bot->csw_wire, transferred);
    }
    bot_finalize(bot, BH_USB_MSC_ERR_BAD_STATE);
    return BH_USB_MSC_ERR_BAD_STATE;
}

/* Submit the current phase and advance through any synchronous completions. */
static bh_usb_msc_status_t bot_run(bh_usb_msc_bot_t *bot)
{
    for (uint32_t guard = 0u; guard < 8u; guard++) {
        bh_usb_msc_bulk_request_t req;
        size_t transferred = 0u;
        bh_usb_msc_status_t st;

        if (bot->state != BH_USB_MSC_BOT_SEND_CBW &&
            bot->state != BH_USB_MSC_BOT_DATA &&
            bot->state != BH_USB_MSC_BOT_RECV_CSW) {
            return bot->result.status;
        }
        bot_build_phase_request(bot, &req);
        bot->active_tx_id = bot->next_tx_id;
        bot->next_tx_id++;
        if (bot->next_tx_id == 0u) {
            bot->next_tx_id = 1u;
        }
        st = bot->transport->submit_bulk(bot->transport_ctx, &req,
                                         bot->active_tx_id, &transferred);
        if (st == BH_USB_MSC_STATUS_IN_PROGRESS) {
            bot->tx_in_flight = true;
            return BH_USB_MSC_STATUS_IN_PROGRESS;
        }
        if (st != BH_USB_MSC_STATUS_OK) {
            return bot_handle_transport_error(bot, st);
        }
        st = bot_process_phase_result(bot, st, transferred);
        if (st != BH_USB_MSC_STATUS_IN_PROGRESS) {
            return st;
        }
        if (bot->state == BH_USB_MSC_BOT_SEND_CBW) {
            bot->state = (bot->active_phase == BOT_PHASE_DATA) ?
                             BH_USB_MSC_BOT_DATA : BH_USB_MSC_BOT_RECV_CSW;
        } else if (bot->state == BH_USB_MSC_BOT_DATA) {
            bot->state = BH_USB_MSC_BOT_RECV_CSW;
        }
    }
    bot_finalize(bot, BH_USB_MSC_ERR_PROTOCOL);
    return BH_USB_MSC_ERR_PROTOCOL;
}

bh_usb_msc_status_t bh_usb_msc_bot_init(bh_usb_msc_bot_t *bot,
                                        const bh_usb_msc_bot_config_t *config,
                                        const bh_usb_msc_transport_ops_t *transport,
                                        void *transport_ctx)
{
    if (bot == NULL || config == NULL || transport == NULL) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    if (transport->submit_bulk == NULL || transport->cancel == NULL ||
        transport->reset_recovery == NULL || transport->now_ns == NULL) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    if (config->bulk_in_endpoint == 0u || config->bulk_out_endpoint == 0u ||
        (config->bulk_in_endpoint & BH_USB_MSC_CBW_FLAG_IN) == 0u ||
        (config->bulk_out_endpoint & BH_USB_MSC_CBW_FLAG_IN) != 0u) {
        return BH_USB_MSC_ERR_INVALID_ENDPOINT;
    }
    if (config->max_lun > BH_USB_MSC_MAX_LUN) {
        return BH_USB_MSC_ERR_LUN_OUT_OF_RANGE;
    }
    if (config->default_timeout_ns == 0u) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    zero_bytes(bot, sizeof(*bot));
    bot->config = *config;
    bot->transport = transport;
    bot->transport_ctx = transport_ctx;
    bot->state = BH_USB_MSC_BOT_IDLE;
    bot->result.status = BH_USB_MSC_STATUS_OK;
    bot->next_tag = 1u;
    bot->next_tx_id = 1u;
    bot->initialized = true;
    return BH_USB_MSC_STATUS_OK;
}

bh_usb_msc_status_t bh_usb_msc_bot_start(bh_usb_msc_bot_t *bot,
                                         const bh_usb_msc_command_t *command)
{
    bh_usb_msc_cbw_t cbw;
    bh_usb_msc_status_t st;
    uint64_t now;
    uint64_t timeout;

    if (bot == NULL || command == NULL || !bot->initialized) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    if (bot->state != BH_USB_MSC_BOT_IDLE) {
        return BH_USB_MSC_ERR_BAD_STATE;
    }
    if (command->cdb == NULL || command->cdb_length == 0u ||
        command->cdb_length > BH_USB_MSC_MAX_CDB_LENGTH) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    if (command->lun > bot->config.max_lun || command->lun > BH_USB_MSC_MAX_LUN) {
        return BH_USB_MSC_ERR_LUN_OUT_OF_RANGE;
    }
    if (command->data_direction == BH_USB_MSC_DIR_NONE) {
        if (command->data_length != 0u) {
            return BH_USB_MSC_ERR_INVALID_ARG;
        }
    } else if (command->data_direction == BH_USB_MSC_DIR_IN ||
               command->data_direction == BH_USB_MSC_DIR_OUT) {
        if (command->data_length > 0u && command->data == NULL) {
            return BH_USB_MSC_ERR_INVALID_ARG;
        }
        if (command->data_length > (size_t)UINT32_MAX) {
            return BH_USB_MSC_ERR_OVERFLOW;
        }
        if (command->data_length > (size_t)BH_USB_MSC_MAX_TRANSFER_BYTES) {
            return BH_USB_MSC_ERR_NO_SPACE;
        }
    } else {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }

    now = bot->transport->now_ns(bot->transport_ctx);
    timeout = (command->timeout_ns != 0u) ? command->timeout_ns : bot->config.default_timeout_ns;
    if (UINT64_MAX - now < timeout) {
        bot->deadline_ns = UINT64_MAX;
    } else {
        bot->deadline_ns = now + timeout;
    }

    zero_bytes(&cbw, sizeof(cbw));
    cbw.tag = bot->next_tag;
    bot->next_tag++;
    if (bot->next_tag == 0u) {
        bot->next_tag = 1u;
    }
    cbw.data_transfer_length = (uint32_t)command->data_length;
    cbw.flags = (command->data_direction == BH_USB_MSC_DIR_IN) ? BH_USB_MSC_CBW_FLAG_IN : 0u;
    cbw.lun = command->lun;
    cbw.cb_length = command->cdb_length;
    for (uint8_t i = 0u; i < command->cdb_length; i++) {
        cbw.cdb[i] = command->cdb[i];
    }
    st = bh_usb_msc_cbw_build(&cbw, bot->cbw_wire);
    if (st != BH_USB_MSC_STATUS_OK) {
        return st;
    }

    zero_bytes(&bot->result, sizeof(bot->result));
    bot->active_tag = cbw.tag;
    bot->result.tag = cbw.tag;
    bot->active_lun = cbw.lun;
    bot->active_direction = command->data_direction;
    bot->active_data = command->data;
    bot->active_length = command->data_length;
    bot->active_transferred = 0u;
    bot->active_phase = BOT_PHASE_CBW;
    bot->reset_recoveries = 0u;
    bot->cancel_pending = false;
    bot->timed_out = false;
    bot->tx_in_flight = false;
    bot->state = BH_USB_MSC_BOT_SEND_CBW;
    bot->commands_started++;

    return bot_run(bot);
}

bh_usb_msc_status_t bh_usb_msc_bot_on_completion(bh_usb_msc_bot_t *bot,
                                                 const bh_usb_msc_completion_t *comp)
{
    bh_usb_msc_status_t st;
    bh_usb_msc_status_t phase_st;
    bh_usb_msc_status_t processed;

    if (bot == NULL || comp == NULL || !bot->initialized) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    if (!bot->tx_in_flight || comp->transaction_id != bot->active_tx_id ||
        bot->active_tx_id == 0u) {
        bot->stale_completions++;
        return BH_USB_MSC_ERR_STALE;
    }
    if (comp->endpoint_address != 0u) {
        uint8_t expected_ep;
        if (bot->active_phase == BOT_PHASE_CBW) {
            expected_ep = bot->config.bulk_out_endpoint;
        } else if (bot->active_phase == BOT_PHASE_DATA) {
            expected_ep = (bot->active_direction == BH_USB_MSC_DIR_IN) ?
                              bot->config.bulk_in_endpoint : bot->config.bulk_out_endpoint;
        } else if (bot->active_phase == BOT_PHASE_CSW) {
            expected_ep = bot->config.bulk_in_endpoint;
        } else {
            expected_ep = comp->endpoint_address;
        }
        if (comp->endpoint_address != expected_ep) {
            bot->stale_completions++;
            return BH_USB_MSC_ERR_STALE;
        }
    }
    if (comp->direction != BH_USB_MSC_DIR_NONE) {
        bh_usb_msc_dir_t expected_dir;
        if (bot->active_phase == BOT_PHASE_CBW) {
            expected_dir = BH_USB_MSC_DIR_OUT;
        } else if (bot->active_phase == BOT_PHASE_DATA) {
            expected_dir = bot->active_direction;
        } else if (bot->active_phase == BOT_PHASE_CSW) {
            expected_dir = BH_USB_MSC_DIR_IN;
        } else {
            expected_dir = comp->direction;
        }
        if (comp->direction != expected_dir) {
            bot->stale_completions++;
            return BH_USB_MSC_ERR_STALE;
        }
    }

    bot->tx_in_flight = false;
    if (bot->cancel_pending) {
        if (bot->cancel_reason_status == (uint8_t)BH_USB_MSC_ERR_TIMEOUT) {
            bot->timeouts++;
            return bot_reset_recovery_internal(bot, BH_USB_MSC_ERR_TIMEOUT);
        }
        return bot_reset_recovery_internal(bot, BH_USB_MSC_ERR_CANCELLED);
    }

    st = comp->status;
    if (st != BH_USB_MSC_STATUS_OK) {
        return bot_handle_transport_error(bot, st);
    }
    phase_st = bot_process_phase_result(bot, st, comp->bytes_transferred);
    if (phase_st != BH_USB_MSC_STATUS_IN_PROGRESS) {
        return phase_st;
    }
    if (bot->state == BH_USB_MSC_BOT_SEND_CBW) {
        bot->state = (bot->active_phase == BOT_PHASE_DATA) ?
                         BH_USB_MSC_BOT_DATA : BH_USB_MSC_BOT_RECV_CSW;
    } else if (bot->state == BH_USB_MSC_BOT_DATA) {
        bot->state = BH_USB_MSC_BOT_RECV_CSW;
    }
    processed = bot_run(bot);
    return processed;
}

bh_usb_msc_status_t bh_usb_msc_bot_tick(bh_usb_msc_bot_t *bot, uint64_t now_ns)
{
    bh_usb_msc_status_t st;
    if (bot == NULL || !bot->initialized) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    if (bot->state == BH_USB_MSC_BOT_IDLE || bot->state == BH_USB_MSC_BOT_DISCONNECTED) {
        return bot->result.status;
    }
    if (now_ns < bot->deadline_ns || bot->timed_out || bot->cancel_pending) {
        return (bot->state == BH_USB_MSC_BOT_IDLE) ? bot->result.status :
                                                     BH_USB_MSC_STATUS_IN_PROGRESS;
    }
    bot->timed_out = true;
    bot->cancel_reason_status = (uint8_t)BH_USB_MSC_ERR_TIMEOUT;
    if (!bot->tx_in_flight) {
        bot->timeouts++;
        return bot_reset_recovery_internal(bot, BH_USB_MSC_ERR_TIMEOUT);
    }
    st = bot->transport->cancel(bot->transport_ctx, bot->active_tx_id);
    if (st == BH_USB_MSC_STATUS_IN_PROGRESS) {
        bot->cancel_pending = true;
        bot->state = BH_USB_MSC_BOT_WAIT_CANCEL;
        return BH_USB_MSC_STATUS_IN_PROGRESS;
    }
    if (st != BH_USB_MSC_STATUS_OK) {
        bot->timeouts++;
        return bot_reset_recovery_internal(bot, BH_USB_MSC_ERR_TIMEOUT);
    }
    bot->tx_in_flight = false;
    bot->timeouts++;
    return bot_reset_recovery_internal(bot, BH_USB_MSC_ERR_TIMEOUT);
}

bh_usb_msc_status_t bh_usb_msc_bot_cancel(bh_usb_msc_bot_t *bot)
{
    bh_usb_msc_status_t st;
    if (bot == NULL || !bot->initialized) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    if (bot->state == BH_USB_MSC_BOT_IDLE || bot->state == BH_USB_MSC_BOT_DISCONNECTED) {
        return BH_USB_MSC_ERR_BAD_STATE;
    }
    if (bot->cancel_pending) {
        return BH_USB_MSC_STATUS_IN_PROGRESS;
    }
    if (bot->tx_in_flight) {
        st = bot->transport->cancel(bot->transport_ctx, bot->active_tx_id);
        if (st == BH_USB_MSC_STATUS_IN_PROGRESS) {
            bot->cancel_pending = true;
            bot->cancel_reason_status = (uint8_t)BH_USB_MSC_ERR_CANCELLED;
            bot->state = BH_USB_MSC_BOT_WAIT_CANCEL;
            return BH_USB_MSC_STATUS_IN_PROGRESS;
        }
        if (st != BH_USB_MSC_STATUS_OK) {
            return bot_reset_recovery_internal(bot, BH_USB_MSC_ERR_CANCELLED);
        }
        bot->tx_in_flight = false;
    }
    return bot_reset_recovery_internal(bot, BH_USB_MSC_ERR_CANCELLED);
}

void bh_usb_msc_bot_on_disconnect(bh_usb_msc_bot_t *bot)
{
    if (bot == NULL || !bot->initialized) {
        return;
    }
    if (bot->tx_in_flight && bot->transport != NULL &&
        bot->transport->cancel != NULL) {
        (void)bot->transport->cancel(bot->transport_ctx, bot->active_tx_id);
    }
    bot->disconnects++;
    bot_finalize(bot, BH_USB_MSC_ERR_DISCONNECTED);
    bot->state = BH_USB_MSC_BOT_DISCONNECTED;
}

bh_usb_msc_status_t bh_usb_msc_bot_on_reconnect(bh_usb_msc_bot_t *bot)
{
    if (bot == NULL || !bot->initialized) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    if (bot->state != BH_USB_MSC_BOT_DISCONNECTED && bot->state != BH_USB_MSC_BOT_IDLE) {
        return BH_USB_MSC_ERR_BAD_STATE;
    }
    bot->state = BH_USB_MSC_BOT_IDLE;
    bot->result.status = BH_USB_MSC_STATUS_OK;
    bot->tx_in_flight = false;
    bot->cancel_pending = false;
    return BH_USB_MSC_STATUS_OK;
}

bh_usb_msc_status_t bh_usb_msc_bot_reset_recovery(bh_usb_msc_bot_t *bot)
{
    if (bot == NULL || !bot->initialized) {
        return BH_USB_MSC_ERR_INVALID_ARG;
    }
    if (bot->tx_in_flight) {
        return BH_USB_MSC_ERR_BAD_STATE;
    }
    if (bot->transport->reset_recovery == NULL) {
        return BH_USB_MSC_ERR_UNSUPPORTED;
    }
    bot->resets++;
    if (bot->transport->reset_recovery(bot->transport_ctx) != BH_USB_MSC_STATUS_OK) {
        return BH_USB_MSC_ERR_RESET;
    }
    if (bot->state != BH_USB_MSC_BOT_IDLE && bot->state != BH_USB_MSC_BOT_DISCONNECTED) {
        bot_finalize(bot, BH_USB_MSC_ERR_RESET);
    }
    return BH_USB_MSC_STATUS_OK;
}

bool bh_usb_msc_bot_busy(const bh_usb_msc_bot_t *bot)
{
    if (bot == NULL) {
        return false;
    }
    return bot->state != BH_USB_MSC_BOT_IDLE && bot->state != BH_USB_MSC_BOT_DISCONNECTED;
}

const bh_usb_msc_bot_result_t *bh_usb_msc_bot_last_result(const bh_usb_msc_bot_t *bot)
{
    if (bot == NULL) {
        return NULL;
    }
    return &bot->result;
}

bh_usb_msc_bot_state_t bh_usb_msc_bot_state(const bh_usb_msc_bot_t *bot)
{
    if (bot == NULL) {
        return BH_USB_MSC_BOT_DISCONNECTED;
    }
    return bot->state;
}
