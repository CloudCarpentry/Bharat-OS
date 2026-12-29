#pragma once

#include <stddef.h>
#include <stdint.h>

#include "stack/can/can_frame.h"
#include "bharat/uapi/syscall/bh_syscall_status.h"

#define BH_ISOTP_MAX_PAYLOAD 4095U
#define BH_ISOTP_MAX_WAIT_FRAMES 255U

typedef bh_status_t (*bh_isotp_tx_fn_t)(const can_frame_t *frame, void *context);

typedef struct {
    uint32_t tx_can_id;
    uint32_t rx_can_id;
    bool tx_is_extended;
    bool rx_is_extended;
    uint8_t block_size;
    uint32_t stmin_us;
    uint32_t rx_timeout_us;
    uint32_t tx_timeout_us;
    uint16_t max_wait_frames;
    uint16_t max_message_length;
    bh_isotp_tx_fn_t transmit;
    void *transmit_context;
} bh_isotp_config_t;

typedef enum {
    BH_ISOTP_ERROR_NONE = 0,
    BH_ISOTP_ERROR_INVALID_ARGUMENT,
    BH_ISOTP_ERROR_INVALID_FRAME,
    BH_ISOTP_ERROR_UNSUPPORTED_FRAME,
    BH_ISOTP_ERROR_SEQUENCE,
    BH_ISOTP_ERROR_LENGTH,
    BH_ISOTP_ERROR_BUFFER,
    BH_ISOTP_ERROR_WAIT_LIMIT,
    BH_ISOTP_ERROR_OVERFLOW,
    BH_ISOTP_ERROR_STMIN,
    BH_ISOTP_ERROR_TIMEOUT,
    BH_ISOTP_ERROR_BUSY,
    BH_ISOTP_ERROR_TRANSMIT,
    BH_ISOTP_ERROR_OUT_OF_ORDER
} bh_isotp_error_t;

typedef enum {
    BH_ISOTP_STATE_IDLE = 0,
    BH_ISOTP_STATE_TX_SINGLE,
    BH_ISOTP_STATE_TX_FF_PENDING,
    BH_ISOTP_STATE_TX_WAIT_FC,
    BH_ISOTP_STATE_TX_WAIT_STMIN,
    BH_ISOTP_STATE_RX_WAIT_CF,
    BH_ISOTP_STATE_RX_FC_PENDING
} bh_isotp_state_t;

typedef struct {
    bh_isotp_config_t config;
    bh_isotp_state_t state;
    bh_isotp_error_t last_error;

    const uint8_t *tx_payload;
    uint32_t tx_length;
    uint32_t tx_offset;
    uint8_t tx_sequence;
    uint8_t tx_block_remaining;
    uint8_t tx_block_size;
    uint32_t tx_stmin_us;
    uint32_t tx_wait_count;
    uint64_t tx_deadline_us;
    uint64_t tx_next_cf_us;

    uint8_t *rx_buffer;
    uint32_t rx_buffer_size;
    uint32_t rx_length;
    uint32_t rx_offset;
    uint8_t rx_sequence;
    uint8_t rx_block_remaining;
    uint64_t rx_deadline_us;
    can_frame_t rx_pending_fc;
    bool rx_complete;
} bh_isotp_session_t;

bh_status_t bh_isotp_init(bh_isotp_session_t *session,
                          const bh_isotp_config_t *config,
                          uint8_t *rx_buffer,
                          uint32_t rx_buffer_size);
void bh_isotp_reset(bh_isotp_session_t *session);
void bh_isotp_cancel(bh_isotp_session_t *session);

bh_status_t bh_isotp_tx_send(bh_isotp_session_t *session,
                             const uint8_t *payload,
                             uint32_t payload_length,
                             uint64_t now_us);
bh_status_t bh_isotp_tx_poll(bh_isotp_session_t *session, uint64_t now_us);

bh_status_t bh_isotp_rx_feed(bh_isotp_session_t *session,
                             const can_frame_t *frame,
                             uint64_t now_us);
bh_status_t bh_isotp_rx_poll(bh_isotp_session_t *session, uint64_t now_us);

bool bh_isotp_rx_is_complete(const bh_isotp_session_t *session);
uint32_t bh_isotp_rx_length(const bh_isotp_session_t *session);
const uint8_t *bh_isotp_rx_buffer(const bh_isotp_session_t *session);
bh_isotp_state_t bh_isotp_state(const bh_isotp_session_t *session);
bh_isotp_error_t bh_isotp_last_error(const bh_isotp_session_t *session);
