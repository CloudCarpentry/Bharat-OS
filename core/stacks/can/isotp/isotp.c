#include "stack/can/isotp.h"

static void bytes_zero(void *destination, size_t length)
{
    uint8_t *out = (uint8_t *)destination;
    for (size_t i = 0U; i < length; i++) {
        out[i] = 0U;
    }
}

static void bytes_copy(void *destination, const void *source, size_t length)
{
    uint8_t *out = (uint8_t *)destination;
    const uint8_t *in = (const uint8_t *)source;
    for (size_t i = 0U; i < length; i++) {
        out[i] = in[i];
    }
}

static uint64_t deadline_after(uint64_t now_us, uint32_t timeout_us)
{
    if (UINT64_MAX - now_us < timeout_us) {
        return UINT64_MAX;
    }
    return now_us + timeout_us;
}

static bool deadline_elapsed(uint64_t now_us, uint64_t deadline_us)
{
    return deadline_us != 0U && now_us >= deadline_us;
}

static bool valid_frame(const can_frame_t *frame)
{
    if (frame == NULL) {
        return false;
    }
    if (frame->kind != CAN_FRAME_DATA || frame->is_fd ||
        frame->dlc > 8U || frame->data_len > 8U) {
        return false;
    }
    if (frame->dlc != 0U && frame->data_len != frame->dlc) {
        return false;
    }
    return frame->data_len != 0U;
}

static bool valid_id(uint32_t id, bool is_extended)
{
    return id <= (is_extended ? 0x1FFFFFFFU : 0x7FFU);
}

static bh_status_t set_error(bh_isotp_session_t *session,
                             bh_isotp_error_t error,
                             bh_status_t status)
{
    if (session != NULL) {
        session->last_error = error;
    }
    return status;
}

static can_frame_t make_frame(uint32_t id, bool is_extended)
{
    can_frame_t frame;
    bytes_zero(&frame, sizeof(frame));
    frame.id = id;
    frame.dlc = 8U;
    frame.data_len = 8U;
    frame.is_extended = is_extended;
    frame.is_fd = false;
    frame.kind = CAN_FRAME_DATA;
    return frame;
}

static bh_status_t transmit_frame(bh_isotp_session_t *session,
                                  const can_frame_t *frame)
{
    if (session->config.transmit == NULL) {
        return set_error(session, BH_ISOTP_ERROR_TRANSMIT,
                         BH_ERR_NOT_SUPPORTED);
    }
    bh_status_t status = session->config.transmit(
        frame, session->config.transmit_context);
    if (status == BH_OK) {
        return BH_OK;
    }
    if (status == BH_ERR_TRY_AGAIN || status == BH_ERR_BUFFER_FULL) {
        return set_error(session, BH_ISOTP_ERROR_BUSY, status);
    }
    return set_error(session, BH_ISOTP_ERROR_TRANSMIT, status);
}

static uint32_t stmin_encode(uint32_t stmin_us)
{
    if (stmin_us == 0U) {
        return 0U;
    }
    if (stmin_us >= 100U && stmin_us <= 900U &&
        (stmin_us % 100U) == 0U) {
        return 0xF0U + (stmin_us / 100U);
    }
    if (stmin_us <= 127000U) {
        uint32_t ms = (stmin_us + 999U) / 1000U;
        if (ms == 0U) {
            ms = 1U;
        }
        return ms;
    }
    return 127U;
}

static bh_status_t stmin_decode(uint8_t byte, uint32_t *stmin_us)
{
    if (byte <= 0x7FU) {
        *stmin_us = (uint32_t)byte * 1000U;
        return BH_OK;
    }
    if (byte >= 0xF1U && byte <= 0xF9U) {
        *stmin_us = (uint32_t)(byte - 0xF0U) * 100U;
        return BH_OK;
    }
    return BH_ERR_INVALID_ARGUMENT;
}

static bh_status_t queue_initial_fc(bh_isotp_session_t *session,
                                    uint64_t now_us)
{
    can_frame_t fc = make_frame(session->config.tx_can_id,
                                session->config.tx_is_extended);
    (void)now_us;
    fc.data[0] = 0x30U;
    fc.data[1] = session->config.block_size;
    fc.data[2] = (uint8_t)stmin_encode(session->config.stmin_us);
    session->rx_pending_fc = fc;
    session->state = BH_ISOTP_STATE_RX_FC_PENDING;
    session->rx_deadline_us = deadline_after(now_us,
                                             session->config.rx_timeout_us);
    return BH_OK;
}

bh_status_t bh_isotp_init(bh_isotp_session_t *session,
                          const bh_isotp_config_t *config,
                          uint8_t *rx_buffer,
                          uint32_t rx_buffer_size)
{
    if (session == NULL || config == NULL || rx_buffer == NULL ||
        rx_buffer_size == 0U) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (!valid_id(config->tx_can_id, config->tx_is_extended) ||
        !valid_id(config->rx_can_id, config->rx_is_extended) ||
        config->stmin_us > 127000U ||
        config->rx_timeout_us == 0U ||
        config->tx_timeout_us == 0U ||
        config->max_wait_frames > BH_ISOTP_MAX_WAIT_FRAMES ||
        config->max_message_length == 0U ||
        config->max_message_length > BH_ISOTP_MAX_PAYLOAD ||
        rx_buffer_size > BH_ISOTP_MAX_PAYLOAD) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    bytes_zero(session, sizeof(*session));
    session->config = *config;
    session->rx_buffer = rx_buffer;
    session->rx_buffer_size = rx_buffer_size;
    session->state = BH_ISOTP_STATE_IDLE;
    session->last_error = BH_ISOTP_ERROR_NONE;
    return BH_OK;
}

void bh_isotp_reset(bh_isotp_session_t *session)
{
    if (session == NULL) {
        return;
    }
    bh_isotp_config_t config = session->config;
    uint8_t *rx_buffer = session->rx_buffer;
    uint32_t rx_buffer_size = session->rx_buffer_size;
    bytes_zero(session, sizeof(*session));
    session->config = config;
    session->rx_buffer = rx_buffer;
    session->rx_buffer_size = rx_buffer_size;
    session->last_error = BH_ISOTP_ERROR_NONE;
}

void bh_isotp_cancel(bh_isotp_session_t *session)
{
    if (session == NULL) {
        return;
    }
    session->state = BH_ISOTP_STATE_IDLE;
    session->tx_payload = NULL;
    session->tx_length = 0U;
    session->tx_offset = 0U;
    session->rx_offset = 0U;
    session->rx_length = 0U;
    session->rx_complete = false;
    session->tx_deadline_us = 0U;
    session->tx_next_cf_us = 0U;
    session->rx_deadline_us = 0U;
    session->last_error = BH_ISOTP_ERROR_NONE;
}

bh_status_t bh_isotp_tx_send(bh_isotp_session_t *session,
                             const uint8_t *payload,
                             uint32_t payload_length,
                             uint64_t now_us)
{
    if (session == NULL || payload == NULL || payload_length == 0U ||
        payload_length > session->config.max_message_length ||
        payload_length > BH_ISOTP_MAX_PAYLOAD) {
        return set_error(session, BH_ISOTP_ERROR_INVALID_ARGUMENT,
                         BH_ERR_INVALID_ARGUMENT);
    }
    if (session->state != BH_ISOTP_STATE_IDLE) {
        return set_error(session, BH_ISOTP_ERROR_OUT_OF_ORDER,
                         BH_ERR_BAD_STATE);
    }

    session->tx_payload = payload;
    session->tx_length = payload_length;
    session->tx_offset = 0U;
    session->tx_sequence = 1U;
    session->rx_complete = false;
    session->last_error = BH_ISOTP_ERROR_NONE;
    session->tx_wait_count = 0U;

    if (payload_length <= 7U) {
        session->state = BH_ISOTP_STATE_TX_SINGLE;
    } else {
        session->tx_offset = 6U;
        session->state = BH_ISOTP_STATE_TX_FF_PENDING;
        session->tx_deadline_us = deadline_after(
            now_us, session->config.tx_timeout_us);
    }
    return bh_isotp_tx_poll(session, now_us);
}

bh_status_t bh_isotp_tx_poll(bh_isotp_session_t *session, uint64_t now_us)
{
    if (session == NULL) {
        return BH_ERR_INVALID_ARGUMENT;
    }

    if (session->state == BH_ISOTP_STATE_IDLE) {
        return BH_OK;
    }

    if (session->state == BH_ISOTP_STATE_TX_WAIT_FC &&
        deadline_elapsed(now_us, session->tx_deadline_us)) {
        bh_isotp_cancel(session);
        return set_error(session, BH_ISOTP_ERROR_TIMEOUT, BH_ERR_TIMEOUT);
    }
    if (session->state == BH_ISOTP_STATE_TX_FF_PENDING &&
        deadline_elapsed(now_us, session->tx_deadline_us)) {
        bh_isotp_cancel(session);
        return set_error(session, BH_ISOTP_ERROR_TIMEOUT, BH_ERR_TIMEOUT);
    }
    if (session->state == BH_ISOTP_STATE_TX_WAIT_STMIN &&
        deadline_elapsed(now_us, session->tx_deadline_us)) {
        bh_isotp_cancel(session);
        return set_error(session, BH_ISOTP_ERROR_TIMEOUT, BH_ERR_TIMEOUT);
    }

    if (session->state == BH_ISOTP_STATE_TX_SINGLE) {
        can_frame_t frame = make_frame(session->config.tx_can_id,
                                       session->config.tx_is_extended);
        frame.data[0] = (uint8_t)session->tx_length;
        bytes_copy(&frame.data[1], session->tx_payload, session->tx_length);
        bh_status_t status = transmit_frame(session, &frame);
        if (status == BH_OK) {
            session->state = BH_ISOTP_STATE_IDLE;
            session->tx_payload = NULL;
            return BH_OK;
        }
        return status;
    }

    if (session->state == BH_ISOTP_STATE_TX_WAIT_FC) {
        return BH_OK;
    }

    if (session->state == BH_ISOTP_STATE_TX_FF_PENDING) {
        can_frame_t frame = make_frame(session->config.tx_can_id,
                                       session->config.tx_is_extended);
        frame.data[0] = 0x10U |
                        (uint8_t)((session->tx_length >> 8U) & 0x0FU);
        frame.data[1] = (uint8_t)(session->tx_length & 0xFFU);
        bytes_copy(&frame.data[2], &session->tx_payload[0], 6U);

        bh_status_t status = transmit_frame(session, &frame);
        if (status == BH_OK) {
            session->tx_offset = 6U;
            if (session->state == BH_ISOTP_STATE_TX_FF_PENDING) {
                session->state = BH_ISOTP_STATE_TX_WAIT_FC;
            }
            session->tx_deadline_us = deadline_after(
                now_us, session->config.tx_timeout_us);
        }
        return status;
    }

    if (session->state == BH_ISOTP_STATE_TX_WAIT_STMIN) {
        if (now_us < session->tx_next_cf_us) {
            return BH_ERR_TRY_AGAIN;
        }

        can_frame_t frame = make_frame(session->config.tx_can_id,
                                       session->config.tx_is_extended);
        frame.data[0] = 0x20U | (session->tx_sequence & 0x0FU);
        uint32_t remaining = session->tx_length - session->tx_offset;
        uint32_t count = remaining < 7U ? remaining : 7U;
        bytes_copy(&frame.data[1],
                   &session->tx_payload[session->tx_offset], count);
        bh_status_t status = transmit_frame(session, &frame);
        if (status != BH_OK) {
            return status;
        }

        session->tx_offset += count;
        session->tx_sequence = (uint8_t)((session->tx_sequence + 1U) & 0x0FU);
        session->tx_next_cf_us = deadline_after(
            now_us, session->tx_stmin_us);

        if (session->tx_offset >= session->tx_length) {
            session->state = BH_ISOTP_STATE_IDLE;
            session->tx_payload = NULL;
            return BH_OK;
        }
        if (session->tx_block_size != 0U) {
            if (session->tx_block_remaining > 0U) {
                session->tx_block_remaining--;
            }
            if (session->tx_block_remaining == 0U) {
                session->state = BH_ISOTP_STATE_TX_WAIT_FC;
                session->tx_wait_count = 0U;
                session->tx_deadline_us = deadline_after(
                    now_us, session->config.tx_timeout_us);
                return BH_OK;
            }
        }
        session->state = BH_ISOTP_STATE_TX_WAIT_STMIN;
        return BH_OK;
    }
    return BH_OK;
}

bh_status_t bh_isotp_rx_feed(bh_isotp_session_t *session,
                             const can_frame_t *frame,
                             uint64_t now_us)
{
    if (session == NULL || frame == NULL) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (!valid_frame(frame)) {
        return set_error(session, BH_ISOTP_ERROR_INVALID_FRAME,
                         BH_ERR_INVALID_ARGUMENT);
    }

    uint8_t pci = frame->data[0] & 0xF0U;

    if (pci == 0x30U) {
        if (session->state != BH_ISOTP_STATE_TX_WAIT_FC &&
            session->state != BH_ISOTP_STATE_TX_FF_PENDING) {
            return set_error(session, BH_ISOTP_ERROR_OUT_OF_ORDER,
                             BH_ERR_BAD_STATE);
        }
        if (frame->id != session->config.rx_can_id ||
            frame->is_extended != session->config.rx_is_extended ||
            frame->data_len < 3U) {
            return set_error(session, BH_ISOTP_ERROR_INVALID_FRAME,
                             BH_ERR_INVALID_ARGUMENT);
        }
        uint8_t fs = frame->data[0] & 0x0FU;
        if (fs == 0U) {
            uint32_t stmin_us;
            if (stmin_decode(frame->data[2], &stmin_us) != BH_OK) {
                return set_error(session, BH_ISOTP_ERROR_STMIN,
                                 BH_ERR_INVALID_ARGUMENT);
            }
            session->tx_block_size = frame->data[1];
            session->tx_block_remaining = frame->data[1];
            session->tx_stmin_us = stmin_us;
            session->tx_wait_count = 0U;
            session->tx_next_cf_us = deadline_after(now_us, stmin_us);
            session->tx_deadline_us = deadline_after(
                now_us, session->config.tx_timeout_us);
            session->state = BH_ISOTP_STATE_TX_WAIT_STMIN;
            return BH_OK;
        }
        if (fs == 1U) {
            session->tx_wait_count++;
            if (session->tx_wait_count >
                (session->config.max_wait_frames == 0U ?
                 255U : session->config.max_wait_frames)) {
                bh_isotp_cancel(session);
                return set_error(session, BH_ISOTP_ERROR_WAIT_LIMIT,
                                 BH_ERR_OVERFLOW);
            }
            session->tx_deadline_us = deadline_after(
                now_us, session->config.tx_timeout_us);
            return BH_OK;
        }
        if (fs == 2U) {
            bh_isotp_cancel(session);
            return set_error(session, BH_ISOTP_ERROR_OVERFLOW,
                             BH_ERR_OVERFLOW);
        }
        return set_error(session, BH_ISOTP_ERROR_INVALID_FRAME,
                         BH_ERR_INVALID_ARGUMENT);
    }

    if (frame->id != session->config.rx_can_id ||
        frame->is_extended != session->config.rx_is_extended) {
        return BH_OK;
    }

    if (session->state == BH_ISOTP_STATE_RX_WAIT_CF) {
        if (pci == 0x20U) {
            uint8_t sequence = frame->data[0] & 0x0FU;
            if (sequence != session->rx_sequence) {
                bh_isotp_cancel(session);
                return set_error(session, BH_ISOTP_ERROR_SEQUENCE,
                                 BH_ERR_INVALID_ARGUMENT);
            }
            uint32_t remaining = session->rx_length - session->rx_offset;
            uint32_t count = remaining < 7U ? remaining : 7U;
            if (count == 0U || frame->data_len < (count + 1U)) {
                bh_isotp_cancel(session);
                return set_error(session, BH_ISOTP_ERROR_INVALID_FRAME,
                                 BH_ERR_INVALID_ARGUMENT);
            }
            bytes_copy(&session->rx_buffer[session->rx_offset],
                       &frame->data[1], count);
            session->rx_offset += count;
            session->rx_sequence =
                (uint8_t)((session->rx_sequence + 1U) & 0x0FU);
            session->rx_deadline_us = deadline_after(
                now_us, session->config.rx_timeout_us);

            if (session->rx_offset >= session->rx_length) {
                session->rx_complete = true;
                session->state = BH_ISOTP_STATE_IDLE;
                session->last_error = BH_ISOTP_ERROR_NONE;
                return BH_OK;
            }

            if (session->rx_block_remaining > 0U) {
                session->rx_block_remaining--;
                if (session->rx_block_remaining == 0U) {
                    can_frame_t fc = make_frame(
                        session->config.tx_can_id,
                        session->config.tx_is_extended);
                    fc.data[0] = 0x30U;
                    fc.data[1] = session->config.block_size;
                    fc.data[2] = (uint8_t)stmin_encode(
                        session->config.stmin_us);
                    session->rx_pending_fc = fc;
                    session->state = BH_ISOTP_STATE_RX_FC_PENDING;
                }
            }
            return BH_OK;
        }
        if (pci == 0x10U) {
            bh_isotp_cancel(session);
            return set_error(session, BH_ISOTP_ERROR_OUT_OF_ORDER,
                             BH_ERR_BAD_STATE);
        }
        if (pci == 0x00U) {
            bh_isotp_cancel(session);
            return set_error(session, BH_ISOTP_ERROR_OUT_OF_ORDER,
                             BH_ERR_BAD_STATE);
        }
        return set_error(session, BH_ISOTP_ERROR_UNSUPPORTED_FRAME,
                         BH_ERR_NOT_SUPPORTED);
    }

    if (session->state != BH_ISOTP_STATE_IDLE &&
        session->state != BH_ISOTP_STATE_RX_FC_PENDING) {
        return set_error(session, BH_ISOTP_ERROR_OUT_OF_ORDER,
                         BH_ERR_BAD_STATE);
    }

    if (pci == 0x00U) {
        uint32_t length = frame->data[0] & 0x0FU;
        if (length == 0U || length > 7U) {
            return set_error(session, BH_ISOTP_ERROR_INVALID_FRAME,
                             BH_ERR_INVALID_ARGUMENT);
        }
        if (length > session->rx_buffer_size ||
            length > session->config.max_message_length) {
            return set_error(session, BH_ISOTP_ERROR_BUFFER,
                             BH_ERR_RESOURCE_EXHAUSTED);
        }
        if (frame->data_len < (length + 1U)) {
            return set_error(session, BH_ISOTP_ERROR_LENGTH,
                             BH_ERR_INVALID_ARGUMENT);
        }
        bytes_copy(session->rx_buffer, &frame->data[1], length);
        session->rx_length = length;
        session->rx_offset = length;
        session->rx_complete = true;
        session->state = BH_ISOTP_STATE_IDLE;
        session->last_error = BH_ISOTP_ERROR_NONE;
        return BH_OK;
    }

    if (pci == 0x10U) {
        uint32_t length =
            ((uint32_t)(frame->data[0] & 0x0FU) << 8U) |
            (uint32_t)frame->data[1];
        if (length < 8U || length > BH_ISOTP_MAX_PAYLOAD ||
            length > session->config.max_message_length) {
            return set_error(session, BH_ISOTP_ERROR_LENGTH,
                             BH_ERR_INVALID_ARGUMENT);
        }
        if (length > session->rx_buffer_size) {
            return set_error(session, BH_ISOTP_ERROR_BUFFER,
                             BH_ERR_RESOURCE_EXHAUSTED);
        }
        if (frame->data_len < 8U) {
            return set_error(session, BH_ISOTP_ERROR_INVALID_FRAME,
                             BH_ERR_INVALID_ARGUMENT);
        }
        bytes_copy(session->rx_buffer, &frame->data[2], 6U);
        session->rx_length = length;
        session->rx_offset = 6U;
        session->rx_sequence = 1U;
        session->rx_complete = false;
        session->rx_block_remaining = session->config.block_size;
        session->rx_deadline_us = deadline_after(
            now_us, session->config.rx_timeout_us);
        bh_status_t status = queue_initial_fc(session, now_us);
        if (status != BH_OK) {
            return status;
        }
        return bh_isotp_rx_poll(session, now_us);
    }

    if (pci == 0x20U) {
        return set_error(session, BH_ISOTP_ERROR_OUT_OF_ORDER,
                         BH_ERR_BAD_STATE);
    }
    return set_error(session, BH_ISOTP_ERROR_UNSUPPORTED_FRAME,
                     BH_ERR_NOT_SUPPORTED);
}

bh_status_t bh_isotp_rx_poll(bh_isotp_session_t *session, uint64_t now_us)
{
    if (session == NULL) {
        return BH_ERR_INVALID_ARGUMENT;
    }

    if (session->state == BH_ISOTP_STATE_RX_WAIT_CF &&
        deadline_elapsed(now_us, session->rx_deadline_us)) {
        bh_isotp_cancel(session);
        return set_error(session, BH_ISOTP_ERROR_TIMEOUT, BH_ERR_TIMEOUT);
    }

    if (session->state == BH_ISOTP_STATE_RX_FC_PENDING) {
        if (deadline_elapsed(now_us, session->rx_deadline_us)) {
            bh_isotp_cancel(session);
            return set_error(session, BH_ISOTP_ERROR_TIMEOUT, BH_ERR_TIMEOUT);
        }
        bh_status_t status = transmit_frame(session,
                                            &session->rx_pending_fc);
        if (status == BH_OK) {
            session->state = BH_ISOTP_STATE_RX_WAIT_CF;
            session->rx_deadline_us = deadline_after(
                now_us, session->config.rx_timeout_us);
        }
        return status;
    }
    return BH_OK;
}

bool bh_isotp_rx_is_complete(const bh_isotp_session_t *session)
{
    return session != NULL && session->rx_complete;
}

uint32_t bh_isotp_rx_length(const bh_isotp_session_t *session)
{
    return session != NULL ? session->rx_length : 0U;
}

const uint8_t *bh_isotp_rx_buffer(const bh_isotp_session_t *session)
{
    return session != NULL ? session->rx_buffer : NULL;
}

bh_isotp_state_t bh_isotp_state(const bh_isotp_session_t *session)
{
    return session != NULL ? session->state : BH_ISOTP_STATE_IDLE;
}

bh_isotp_error_t bh_isotp_last_error(const bh_isotp_session_t *session)
{
    return session != NULL ? session->last_error : BH_ISOTP_ERROR_INVALID_ARGUMENT;
}
