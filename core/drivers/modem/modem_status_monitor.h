#ifndef BHARAT_MODEM_STATUS_MONITOR_H
#define BHARAT_MODEM_STATUS_MONITOR_H

/*
 * Bounded, freestanding SIM, network registration, operator, and signal
 * status monitor for AT modems.
 *
 * The caller owns one bh_modem_status_monitor_t and a transport context. The
 * monitor embeds one AT transaction client and runs a fixed four-command
 * refresh sequence (CPIN, CREG, COPS, CSQ) with one command in flight. It
 * uses no heap allocation, locks, syscalls, or unbounded busy polling.
 *
 * All state is caller-owned and fixed-size. Every call takes monotonic time
 * from the caller. The monitor reports status parsed from AT text only; it
 * does not claim physical modem, SIM, or cellular hardware qualification.
 *
 * Asynchronous URCs delivered by the transaction client update the snapshot
 * for +CPIN, +CREG, +CGREG, +CEREG, +COPS, and +CSQ lines. Because a plain AT
 * stream cannot distinguish a solicited response from a URC with the same
 * prefix, a URC that uses the active command's prefix is handled as response
 * text; for +CREG the parser accepts the query form and ignores the one-field
 * URC form. Other lines follow the transaction client's documented rules.
 */

#include <stdint.h>
#include "at_transaction_client.h"
#include "bharat_telephony_v1.h"

#define BH_MODEM_STATUS_VALID_SIM      (1U << 0)
#define BH_MODEM_STATUS_VALID_REG      (1U << 1)
#define BH_MODEM_STATUS_VALID_OPERATOR (1U << 2)
#define BH_MODEM_STATUS_VALID_SIGNAL   (1U << 3)

#define BH_MODEM_STATUS_UNKNOWN_DBM (-32768)
#define BH_MODEM_STATUS_UNKNOWN_BER 99U

typedef enum bh_modem_status_state {
    BH_MODEM_STATUS_STATE_IDLE = 0,
    BH_MODEM_STATUS_STATE_ACTIVE = 1,
    BH_MODEM_STATUS_STATE_COMPLETE = 2,
    BH_MODEM_STATUS_STATE_NEEDS_RESYNC = 3,
    BH_MODEM_STATUS_STATE_RESYNCING = 4
} bh_modem_status_state_t;

typedef enum bh_modem_status_result {
    BH_MODEM_STATUS_RESULT_NONE = 0,
    BH_MODEM_STATUS_RESULT_OK = 1,
    BH_MODEM_STATUS_RESULT_PARTIAL = 2,
    BH_MODEM_STATUS_RESULT_TIMEOUT = 3,
    BH_MODEM_STATUS_RESULT_CANCELLED = 4,
    BH_MODEM_STATUS_RESULT_OVERFLOW = 5,
    BH_MODEM_STATUS_RESULT_MALFORMED = 6,
    BH_MODEM_STATUS_RESULT_RESPONSE_OVERFLOW = 7,
    BH_MODEM_STATUS_RESULT_IO_ERROR = 8
} bh_modem_status_result_t;

typedef struct bh_modem_status_config {
    /* Deadline for each command in a refresh cycle. Must be > 0. */
    uint32_t command_timeout_ms;
    /* Quiet period that completes recovery. Must be > 0. */
    uint32_t resync_quiet_ms;
} bh_modem_status_config_t;

typedef struct bh_modem_status_snapshot {
    bh_sim_state_t sim_state;
    bh_reg_state_t reg_state;
    bh_rat_t rat;
    uint16_t mcc;
    uint16_t mnc;
    int32_t rssi_dbm;
    uint32_t urc_updates; /* Cumulative recognized URC updates. */
    char operator_name[BH_TEL_MAX_OP_LEN];
    uint8_t signal_bars; /* 0..4 */
    uint8_t ber;         /* 0..7 or BH_MODEM_STATUS_UNKNOWN_BER */
    uint8_t valid_mask;  /* BH_MODEM_STATUS_VALID_* bits updated */
    uint8_t reserved;
} bh_modem_status_snapshot_t;

/* Called after a completed refresh or a recognized URC update. Do not call
 * back into the monitor from this callback. */
typedef void (*bh_modem_status_update_fn)(void *ctx,
                                          const bh_modem_status_snapshot_t *snapshot);

typedef struct bh_modem_status_monitor {
    bh_at_tx_client_t tx;
    bh_modem_status_config_t config;
    bh_modem_status_snapshot_t snapshot;
    bh_modem_status_update_fn on_update;
    void *update_ctx;

    uint32_t refresh_count;
    uint32_t last_error_code;

    uint8_t state;
    uint8_t result;
    uint8_t step;
    uint8_t failed_mask;
    uint8_t last_error_step;
    uint8_t reserved[3];
} bh_modem_status_monitor_t;

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Clears the monitor and binds transport callbacks and configuration.
 * command_timeout_ms and resync_quiet_ms must be greater than zero.
 * on_update is optional.
 */
bh_at_tx_status_t bh_modem_status_init(bh_modem_status_monitor_t *monitor,
                                       const bh_at_tx_ops_t *ops,
                                       void *io_ctx,
                                       const bh_modem_status_config_t *config,
                                       bh_modem_status_update_fn on_update,
                                       void *update_ctx);

/*
 * Starts one refresh cycle: AT+CPIN?, AT+CREG?, AT+COPS?, AT+CSQ.
 * Allowed only in IDLE or COMPLETE. Returns BUSY while a cycle or recovery is
 * active. Each completed cycle clears the previous valid bits and values.
 */
bh_at_tx_status_t bh_modem_status_refresh(bh_modem_status_monitor_t *monitor,
                                          uint64_t now_ms);

/*
 * Advances the state machine with bounded work. Returns OK while active or
 * complete, BUSY while recovery is pending, INVALID_ARG when idle, or the
 * transaction client failure status after entering NEEDS_RESYNC. In COMPLETE,
 * polling drains late URCs through the transaction client.
 */
bh_at_tx_status_t bh_modem_status_poll(bh_modem_status_monitor_t *monitor,
                                       uint64_t now_ms);

/* Cancels the active cycle and enters recovery. */
bh_at_tx_status_t bh_modem_status_cancel(bh_modem_status_monitor_t *monitor);

/*
 * Drains and discards transport input after a failure or cancellation using
 * the configured quiet_ms. Returns OK after returning to IDLE, or BUSY while
 * recovery continues. New refreshes are refused until OK.
 */
bh_at_tx_status_t bh_modem_status_resync(bh_modem_status_monitor_t *monitor,
                                         uint64_t now_ms);

bh_modem_status_state_t bh_modem_status_state(const bh_modem_status_monitor_t *monitor);
bh_modem_status_result_t bh_modem_status_result(const bh_modem_status_monitor_t *monitor);
const bh_modem_status_snapshot_t *bh_modem_status_snapshot(const bh_modem_status_monitor_t *monitor);
uint32_t bh_modem_status_refresh_count(const bh_modem_status_monitor_t *monitor);
uint8_t bh_modem_status_failed_mask(const bh_modem_status_monitor_t *monitor);
uint8_t bh_modem_status_last_error_step(const bh_modem_status_monitor_t *monitor);
uint32_t bh_modem_status_last_error_code(const bh_modem_status_monitor_t *monitor);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_MODEM_STATUS_MONITOR_H */
