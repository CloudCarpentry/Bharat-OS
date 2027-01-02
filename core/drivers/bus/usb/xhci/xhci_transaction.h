// SPDX-License-Identifier: MIT
#ifndef BHARAT_DRIVER_USB_XHCI_TRANSACTION_H
#define BHARAT_DRIVER_USB_XHCI_TRANSACTION_H

/*
 * Bounded USB transaction lifecycle manager for the xHCI core.
 *
 * States:
 *   FREE -> PENDING -> SUBMITTED -> COMPLETED | FAILED
 *                            \-> CANCEL_PENDING -> CANCELLED | FAILED
 *   Any outstanding state on controller reset -> CONTROLLER_RESET
 *
 * Resource reclamation contract:
 *   - COMPLETED, FAILED, CANCELLED and CONTROLLER_RESET are terminal states
 *     but still hold their transaction entry until bh_xhci_tx_release().
 *   - A timeout (bh_xhci_tx_tick) only moves SUBMITTED -> CANCEL_PENDING. It
 *     does not free the entry, and the caller must NOT retire the ring TD or
 *     reuse the transfer buffer yet.
 *   - Cancellation reclamation requires controller acknowledgement: either a
 *     matching completion event for the transaction or a completed Stop
 *     Endpoint command passed to bh_xhci_tx_ack_cancel(). Only then does the
 *     transaction reach CANCELLED and become releasable.
 *   - Controller reset invalidates all outstanding requests and bumps the
 *     manager generation. Completions tagged with an older generation are
 *     rejected as stale even if their TRB address matches a new transaction.
 */

#include "xhci_trb.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    BH_XHCI_TX_KIND_COMMAND = 0,
    BH_XHCI_TX_KIND_TRANSFER = 1
} bh_xhci_tx_kind_t;

typedef enum {
    BH_XHCI_TX_FREE = 0,
    BH_XHCI_TX_PENDING,
    BH_XHCI_TX_SUBMITTED,
    BH_XHCI_TX_COMPLETED,
    BH_XHCI_TX_FAILED,
    BH_XHCI_TX_CANCEL_PENDING,
    BH_XHCI_TX_CANCELLED,
    BH_XHCI_TX_CONTROLLER_RESET
} bh_xhci_tx_state_t;

typedef struct {
    uint64_t id;
    uint64_t generation;
    uint64_t trb_dma_addr;
    uint64_t buffer_dma;
    uint64_t created_ns;
    uint64_t deadline_ns;
    uint32_t length;
    uint32_t bytes_transferred;
    uint8_t slot_id;
    uint8_t endpoint_id;
    uint8_t kind;
    uint8_t state;
    uint8_t completion_code;
    uint8_t flags; /* bit0 short_packet, bit1 timeout_notified */
    bh_xhci_status_t status;
} bh_xhci_transaction_t;

#define BH_XHCI_TX_FLAG_SHORT_PACKET 0x01u
#define BH_XHCI_TX_FLAG_TIMEOUT_NOTIFIED 0x02u

typedef struct {
    bh_xhci_transaction_t *entries;
    uint32_t capacity;
    const bh_xhci_clock_ops_t *clock;
    void *clock_ctx;
    void (*on_timeout)(void *ctx, uint64_t tx_id);
    void *timeout_ctx;
} bh_xhci_tx_manager_config_t;

typedef struct {
    bh_xhci_transaction_t *entries;
    uint32_t capacity;
    uint64_t next_id;
    uint64_t generation;
    const bh_xhci_clock_ops_t *clock;
    void *clock_ctx;
    void (*on_timeout)(void *ctx, uint64_t tx_id);
    void *timeout_ctx;
    bool initialized;

    /* Observable diagnostics. */
    uint64_t stale_events;
    uint64_t duplicate_events;
    uint64_t malformed_events;
    uint64_t invalid_events;
    uint64_t timeouts;
    uint64_t cancels_requested;
    uint64_t cancels_acknowledged;
    uint64_t reset_invalidations;
    uint64_t created;
    uint64_t completed;
    uint64_t failed;
} bh_xhci_tx_manager_t;

typedef struct {
    bh_xhci_tx_kind_t kind;
    uint16_t slot_id;     /* 1..255 for transfers; 0..255 for commands */
    uint8_t endpoint_id;  /* DCI 1..31 for transfers; 0..31 for commands */
    uint64_t buffer_dma;  /* optional for zero-length transfers */
    uint32_t length;
    uint64_t timeout_ns;  /* 0 = no deadline */
} bh_xhci_tx_params_t;

bh_xhci_status_t bh_xhci_tx_init(bh_xhci_tx_manager_t *mgr,
                                 const bh_xhci_tx_manager_config_t *config);

/* Allocate a unique software transaction ID in state PENDING. */
bh_xhci_status_t bh_xhci_tx_begin(bh_xhci_tx_manager_t *mgr,
                                  const bh_xhci_tx_params_t *params,
                                  uint64_t *out_tx_id);

/* PENDING -> SUBMITTED; binds the completion TRB address. */
bh_xhci_status_t bh_xhci_tx_mark_submitted(bh_xhci_tx_manager_t *mgr,
                                            uint64_t tx_id,
                                            uint64_t trb_dma_addr);

/*
 * Process a decoded command completion event tagged with the controller
 * generation. Returns BH_XHCI_OK when the event was accepted (even when the
 * command itself failed; inspect the transaction status) and *out_tx_id holds
 * the matched transaction ID. Rejected events return a negative status and do
 * not change any transaction.
 */
bh_xhci_status_t bh_xhci_tx_on_command_completion(
    bh_xhci_tx_manager_t *mgr, uint64_t event_generation,
    const bh_xhci_command_completion_event_t *event, uint64_t *out_tx_id);

/* Same contract as command completion, for transfer events. */
bh_xhci_status_t bh_xhci_tx_on_transfer_event(
    bh_xhci_tx_manager_t *mgr, uint64_t event_generation,
    const bh_xhci_transfer_event_t *event, uint64_t *out_tx_id);

/* Request cancellation. PENDING cancels immediately; SUBMITTED needs ack. */
bh_xhci_status_t bh_xhci_tx_cancel(bh_xhci_tx_manager_t *mgr, uint64_t tx_id);

/*
 * Check deadlines using the injected clock. Overdue PENDING transactions fail
 * with TIMEOUT; overdue SUBMITTED transactions move to CANCEL_PENDING and the
 * on_timeout callback (if any) fires. Returns the number of transitions.
 */
uint32_t bh_xhci_tx_tick(bh_xhci_tx_manager_t *mgr);

/* Controller acknowledgement (Stop Endpoint complete) for a cancellation. */
bh_xhci_status_t bh_xhci_tx_ack_cancel(bh_xhci_tx_manager_t *mgr,
                                       uint64_t tx_id,
                                       bh_xhci_status_t controller_status);

/* Release a terminal transaction entry back to the free pool. */
bh_xhci_status_t bh_xhci_tx_release(bh_xhci_tx_manager_t *mgr, uint64_t tx_id);

/* Invalidate all outstanding requests; bump generation. Returns count. */
uint32_t bh_xhci_tx_on_controller_reset(bh_xhci_tx_manager_t *mgr);

/* Fail outstanding transactions owned by a disconnected slot. Returns count. */
uint32_t bh_xhci_tx_on_slot_disconnect(bh_xhci_tx_manager_t *mgr,
                                       uint8_t slot_id);

const bh_xhci_transaction_t *bh_xhci_tx_find(const bh_xhci_tx_manager_t *mgr,
                                             uint64_t tx_id);
uint64_t bh_xhci_tx_generation(const bh_xhci_tx_manager_t *mgr);
uint32_t bh_xhci_tx_active_count(const bh_xhci_tx_manager_t *mgr);
const char *bh_xhci_tx_state_string(bh_xhci_tx_state_t state);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_DRIVER_USB_XHCI_TRANSACTION_H */
