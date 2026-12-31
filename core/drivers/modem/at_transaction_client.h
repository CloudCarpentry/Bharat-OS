#ifndef BHARAT_AT_TRANSACTION_CLIENT_H
#define BHARAT_AT_TRANSACTION_CLIENT_H

/*
 * Bounded, freestanding AT command transaction client.
 *
 * The caller owns one bh_at_tx_client_t and one transport context. The client
 * uses the streaming parser in at_response_parser.h, accepts at most one
 * in-flight command, and never allocates memory, takes locks, calls an OS, or
 * busy-waits. The caller passes monotonic time on every call and drives the
 * client by calling bh_at_tx_poll() at its own cadence.
 *
 * Transport callbacks may read or write fewer bytes than requested. Each poll
 * moves at most BH_AT_TX_FRAGMENT_MAX bytes in each direction. A negative
 * callback return is an I/O error.
 *
 * Classification while a command is active:
 * - Echo: a line that exactly matches the command text (without the CR).
 * - Solicited response: a line that starts with the caller-provided
 *   solicited_prefix, plus other non-URC info lines. Lines are stored in the
 *   bounded response buffer separated by '\n'.
 * - Unsolicited response (URC): parser-classified URC lines that do not match
 *   the solicited prefix. Each URC goes to the callback and is counted.
 * - Final result: OK, ERROR, +CME ERROR, or +CMS ERROR completes the command.
 *
 * After a timeout, cancellation, malformed/oversized input, response buffer
 * overflow, or I/O error, the client refuses new commands until
 * bh_at_tx_resync() drains input and observes a quiet period. Bytes that
 * arrive during resync are discarded and cannot finish a later transaction.
 */

#include <stdint.h>
#include "at_response_parser.h"

#define BH_AT_CMD_MAX 128U
#define BH_AT_RESPONSE_MAX 256U
#define BH_AT_PREFIX_MAX 24U
#define BH_AT_TX_FRAGMENT_MAX 32U

typedef enum bh_at_tx_status {
    BH_AT_TX_STATUS_OK = 0,
    BH_AT_TX_STATUS_INVALID_ARG = -1,
    BH_AT_TX_STATUS_BUSY = -2,
    BH_AT_TX_STATUS_TIMEOUT = -3,
    BH_AT_TX_STATUS_OVERFLOW = -4,
    BH_AT_TX_STATUS_MALFORMED = -5,
    BH_AT_TX_STATUS_RESPONSE_OVERFLOW = -6,
    BH_AT_TX_STATUS_IO = -7,
    BH_AT_TX_STATUS_CANCELLED = -8
} bh_at_tx_status_t;

typedef enum bh_at_tx_state {
    BH_AT_TX_STATE_IDLE = 0,
    BH_AT_TX_STATE_SENDING = 1,
    BH_AT_TX_STATE_WAITING = 2,
    BH_AT_TX_STATE_DONE = 3,
    BH_AT_TX_STATE_NEEDS_RESYNC = 4,
    BH_AT_TX_STATE_RESYNCING = 5
} bh_at_tx_state_t;

typedef enum bh_at_tx_result {
    BH_AT_TX_RESULT_NONE = 0,
    BH_AT_TX_RESULT_OK = 1,
    BH_AT_TX_RESULT_ERROR = 2,
    BH_AT_TX_RESULT_CME_ERROR = 3,
    BH_AT_TX_RESULT_CMS_ERROR = 4,
    BH_AT_TX_RESULT_TIMEOUT = 5,
    BH_AT_TX_RESULT_CANCELLED = 6,
    BH_AT_TX_RESULT_OVERFLOW = 7,
    BH_AT_TX_RESULT_MALFORMED = 8,
    BH_AT_TX_RESULT_RESPONSE_OVERFLOW = 9,
    BH_AT_TX_RESULT_IO_ERROR = 10
} bh_at_tx_result_t;

typedef struct bh_at_tx_ops {
    /* Writes up to len bytes. Returns bytes accepted (0..len) or < 0. */
    int32_t (*write)(void *ctx, const uint8_t *data, uint16_t len);
    /* Reads up to max_len bytes. Returns bytes read (0..max_len) or < 0. */
    int32_t (*read)(void *ctx, uint8_t *data, uint16_t max_len);
} bh_at_tx_ops_t;

/* Called for each URC line. The line pointer is valid only during the call. */
typedef void (*bh_at_tx_urc_fn)(void *ctx, const char *line, uint16_t line_len);

typedef struct bh_at_tx_client {
    bh_at_parser_t parser;
    const bh_at_tx_ops_t *ops;
    void *io_ctx;
    bh_at_tx_urc_fn on_urc;
    void *urc_ctx;

    char command[BH_AT_CMD_MAX];
    char response[BH_AT_RESPONSE_MAX];
    char solicited_prefix[BH_AT_PREFIX_MAX];

    uint64_t deadline_ms;
    uint64_t resync_last_ms;
    uint32_t resync_quiet_ms;

    uint16_t command_len;
    uint16_t tx_offset;
    uint16_t response_len;
    uint32_t error_code;
    uint16_t urc_count;
    uint16_t echo_count;

    uint8_t state;
    uint8_t result;
} bh_at_tx_client_t;

#ifdef __cplusplus
extern "C" {
#endif

/* Clears all state and binds transport and URC callbacks. */
void bh_at_tx_init(bh_at_tx_client_t *client,
                   const bh_at_tx_ops_t *ops,
                   void *io_ctx,
                   bh_at_tx_urc_fn on_urc,
                   void *urc_ctx);

/*
 * Starts one command transaction. The command is printable ASCII without
 * CR/LF; the client appends the terminating CR. solicited_prefix is optional
 * (NULL or "") and must start with a printable prefix, for example "+COPS:".
 * timeout_ms must be greater than zero. The deadline is now_ms + timeout_ms.
 * Allowed only in IDLE or DONE; otherwise returns BH_AT_TX_STATUS_BUSY.
 */
bh_at_tx_status_t bh_at_tx_start(bh_at_tx_client_t *client,
                                 const char *command,
                                 const char *solicited_prefix,
                                 uint32_t timeout_ms,
                                 uint64_t now_ms);

/*
 * Advances the active transaction with bounded work. Returns OK while the
 * transaction is progressing or has reached DONE (inspect the result), or a
 * failure status after moving to NEEDS_RESYNC. Returns BUSY while recovery is
 * pending, and INVALID_ARG when idle or when arguments are invalid.
 */
bh_at_tx_status_t bh_at_tx_poll(bh_at_tx_client_t *client, uint64_t now_ms);

/*
 * Cancels an active transaction. Returns OK for an active or recovering
 * client, or INVALID_ARG when idle or already done.
 */
bh_at_tx_status_t bh_at_tx_cancel(bh_at_tx_client_t *client);

/*
 * Drains and discards transport input after a failed or cancelled
 * transaction. quiet_ms must be greater than zero. Returns OK when no bytes
 * arrive for quiet_ms and the client returns to IDLE; returns BUSY while more
 * polling is needed. Allowed only in NEEDS_RESYNC or RESYNCING.
 */
bh_at_tx_status_t bh_at_tx_resync(bh_at_tx_client_t *client,
                                  uint64_t now_ms,
                                  uint32_t quiet_ms);

bh_at_tx_state_t bh_at_tx_state(const bh_at_tx_client_t *client);
bh_at_tx_result_t bh_at_tx_result(const bh_at_tx_client_t *client);
uint32_t bh_at_tx_error_code(const bh_at_tx_client_t *client);
uint16_t bh_at_tx_urc_count(const bh_at_tx_client_t *client);
uint16_t bh_at_tx_echo_count(const bh_at_tx_client_t *client);
const char *bh_at_tx_response(const bh_at_tx_client_t *client, uint16_t *len);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_AT_TRANSACTION_CLIENT_H */
