// SPDX-License-Identifier: MIT
#ifndef BHARAT_DRIVER_USB_MSC_BOT_H
#define BHARAT_DRIVER_USB_MSC_BOT_H

/*
 * Portable USB Mass Storage Bulk-Only Transport (BOT) state machine (WP2).
 *
 * Event-driven and bounded:
 *   - CBW is 31 bytes, CSW is 13 bytes, both encoded/decoded explicitly.
 *   - Transport can complete a phase synchronously, or return IN_PROGRESS and
 *     deliver a completion through bh_usb_msc_bot_on_completion().
 *   - A monotonic deadline is checked by bh_usb_msc_bot_tick().
 *   - Endpoint stall and phase error invoke bounded reset recovery.
 *   - No command is replayed after an ambiguous completion.
 *   - Stale or duplicate completions are rejected without changing state.
 */

#include "usb_msc.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BH_USB_MSC_BOT_DEFAULT_TIMEOUT_NS UINT64_C(5000000000) /* 5 s */

typedef enum {
    BH_USB_MSC_DIR_NONE = 0,
    BH_USB_MSC_DIR_IN = 1,  /* device to host */
    BH_USB_MSC_DIR_OUT = 2  /* host to device */
} bh_usb_msc_dir_t;

typedef struct {
    uint32_t tag;
    uint32_t data_transfer_length;
    uint8_t flags;
    uint8_t lun;
    uint8_t cb_length;
    uint8_t cdb[BH_USB_MSC_MAX_CDB_LENGTH];
} bh_usb_msc_cbw_t;

typedef struct {
    uint32_t signature;
    uint32_t tag;
    uint32_t data_residue;
    uint8_t status;
} bh_usb_msc_csw_t;

/* Explicit wire encoding/decoding. No packed C struct casts. */
bh_usb_msc_status_t bh_usb_msc_cbw_build(const bh_usb_msc_cbw_t *cbw,
                                         uint8_t out[BH_USB_MSC_CBW_SIZE]);
bh_usb_msc_status_t bh_usb_msc_cbw_parse(const uint8_t *wire, size_t len,
                                         bh_usb_msc_cbw_t *out);
bh_usb_msc_status_t bh_usb_msc_csw_build(const bh_usb_msc_csw_t *csw,
                                         uint8_t out[BH_USB_MSC_CSW_SIZE]);
bh_usb_msc_status_t bh_usb_msc_csw_parse(const uint8_t *wire, size_t len,
                                         bh_usb_msc_csw_t *out);

typedef struct {
    uint8_t endpoint_address;
    bh_usb_msc_dir_t direction;
    const uint8_t *out_data; /* source for DIR_OUT */
    uint8_t *in_data;        /* destination for DIR_IN */
    size_t length;
    uint64_t timeout_ns;
} bh_usb_msc_bulk_request_t;

typedef struct {
    uint64_t transaction_id;
    uint8_t endpoint_address;
    bh_usb_msc_dir_t direction;
    bh_usb_msc_status_t status;
    size_t bytes_transferred;
} bh_usb_msc_completion_t;

typedef struct {
    /*
     * Submit one bulk transfer. Return STATUS_OK for synchronous completion
     * (with *out_transferred set), STATUS_IN_PROGRESS to complete later via
     * bh_usb_msc_bot_on_completion(), or a negative error status.
     */
    bh_usb_msc_status_t (*submit_bulk)(void *context,
                                       const bh_usb_msc_bulk_request_t *request,
                                       uint64_t transaction_id,
                                       size_t *out_transferred);

    /* Cancel one in-flight transfer. Return OK or IN_PROGRESS. */
    bh_usb_msc_status_t (*cancel)(void *context, uint64_t transaction_id);

    /*
     * Perform BOT reset recovery: Bulk-Only Mass Storage Reset class request
     * followed by CLEAR_FEATURE(ENDPOINT_HALT) on both bulk endpoints.
     * Returns STATUS_OK on success.
     */
    bh_usb_msc_status_t (*reset_recovery)(void *context);

    /* Monotonic nanosecond clock used for bounded deadline checks. */
    uint64_t (*now_ns)(void *context);
} bh_usb_msc_transport_ops_t;

typedef struct {
    uint8_t bulk_in_endpoint;
    uint8_t bulk_out_endpoint;
    uint8_t max_lun;
    uint64_t default_timeout_ns;
} bh_usb_msc_bot_config_t;

typedef struct {
    bh_usb_msc_status_t status;
    bh_usb_msc_csw_t csw;
    bool csw_valid;
    size_t data_transferred;
    uint32_t residue;
    uint32_t tag;
} bh_usb_msc_bot_result_t;

typedef enum {
    BH_USB_MSC_BOT_IDLE = 0,
    BH_USB_MSC_BOT_SEND_CBW,
    BH_USB_MSC_BOT_DATA,
    BH_USB_MSC_BOT_RECV_CSW,
    BH_USB_MSC_BOT_WAIT_CANCEL,
    BH_USB_MSC_BOT_RESET_RECOVERY,
    BH_USB_MSC_BOT_DISCONNECTED
} bh_usb_msc_bot_state_t;

typedef struct {
    uint8_t lun;
    const uint8_t *cdb;
    uint8_t cdb_length;
    bh_usb_msc_dir_t data_direction;
    uint8_t *data;
    size_t data_length;
    uint64_t timeout_ns;
} bh_usb_msc_command_t;

typedef struct {
    bh_usb_msc_bot_config_t config;
    const bh_usb_msc_transport_ops_t *transport;
    void *transport_ctx;

    bh_usb_msc_bot_state_t state;
    bh_usb_msc_bot_result_t result;
    uint32_t next_tag;
    uint32_t active_tag;
    uint64_t next_tx_id;
    uint64_t active_tx_id;
    bool tx_in_flight;
    bool cancel_pending;
    bool timed_out;
    uint8_t cancel_reason_status;
    uint64_t deadline_ns;
    uint8_t active_phase;

    uint8_t active_lun;
    bh_usb_msc_dir_t active_direction;
    uint8_t *active_data;
    size_t active_length;
    size_t active_transferred;
    uint8_t cbw_wire[BH_USB_MSC_CBW_SIZE];
    uint8_t csw_wire[BH_USB_MSC_CSW_SIZE];
    uint8_t reset_recoveries;
    bool initialized;

    /* Observable diagnostics. */
    uint64_t stale_completions;
    uint64_t timeouts;
    uint64_t stalls;
    uint64_t phase_errors;
    uint64_t disconnects;
    uint64_t resets;
    uint64_t commands_started;
    uint64_t commands_completed;
} bh_usb_msc_bot_t;

bh_usb_msc_status_t bh_usb_msc_bot_init(bh_usb_msc_bot_t *bot,
                                        const bh_usb_msc_bot_config_t *config,
                                        const bh_usb_msc_transport_ops_t *transport,
                                        void *transport_ctx);

/*
 * Start one command. Returns:
 *   STATUS_OK: command completed synchronously; inspect last_result().
 *   STATUS_IN_PROGRESS: command is active; drive completion or tick().
 *   negative error: rejected before or during start.
 * The CDB and data buffer must stay valid until the command completes.
 */
bh_usb_msc_status_t bh_usb_msc_bot_start(bh_usb_msc_bot_t *bot,
                                         const bh_usb_msc_command_t *command);

bh_usb_msc_status_t bh_usb_msc_bot_on_completion(bh_usb_msc_bot_t *bot,
                                                 const bh_usb_msc_completion_t *comp);

bh_usb_msc_status_t bh_usb_msc_bot_tick(bh_usb_msc_bot_t *bot, uint64_t now_ns);

bh_usb_msc_status_t bh_usb_msc_bot_cancel(bh_usb_msc_bot_t *bot);

/* Device disconnect: cancel any in-flight transfer and fail the command. */
void bh_usb_msc_bot_on_disconnect(bh_usb_msc_bot_t *bot);

/* Device reconnect: clear DISCONNECTED state when no command is active. */
bh_usb_msc_status_t bh_usb_msc_bot_on_reconnect(bh_usb_msc_bot_t *bot);

/* Explicit BOT reset recovery; no command replay is performed. */
bh_usb_msc_status_t bh_usb_msc_bot_reset_recovery(bh_usb_msc_bot_t *bot);

bool bh_usb_msc_bot_busy(const bh_usb_msc_bot_t *bot);
const bh_usb_msc_bot_result_t *bh_usb_msc_bot_last_result(const bh_usb_msc_bot_t *bot);
bh_usb_msc_bot_state_t bh_usb_msc_bot_state(const bh_usb_msc_bot_t *bot);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_DRIVER_USB_MSC_BOT_H */
