// SPDX-License-Identifier: MIT
#ifndef BHARAT_DRIVER_USB_VIRTUAL_HCD_H
#define BHARAT_DRIVER_USB_VIRTUAL_HCD_H

/*
 * Deterministic simulated USB host controller (host-only test backend).
 * Uses a fake monotonic nanosecond clock and never touches hardware or sleeps.
 *
 * Fault injection (BH-USB-002R Task 1.9) is driven by fields on the virtual
 * device (bh_usb_vdev_t) and the controller-level flags below.
 */

#include "usb_enum.h"
#include "usb_virtual_device.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BH_USB_VHCD_MAX_PORTS 8u
#define BH_USB_VHCD_MAX_PENDING 16u

typedef struct {
    bool in_use;
    bool cancelled;
    bool async_cancel;
    bool dropped;
    bool duplicate_after;
    bool cancel_fail;
    bool cancel_never_complete;
    bool cancel_lost_completion;
    uint64_t cancel_delay_ns;
    uint64_t transaction_id;
    uint64_t generation;
    uint32_t port;
    uint8_t device_address;
    uint64_t ready_ns;
    bh_usb_status_t status;
    uint16_t bytes_transferred;
} bh_usb_vhcd_tx_t;

typedef struct {
    bh_usb_vdev_t *device;
    bool connected;
    bool reset_active;
    bool connect_changed;
} bh_usb_vhcd_port_t;

typedef struct {
    uint64_t now_ns;
    bh_usb_vhcd_port_t ports[BH_USB_VHCD_MAX_PORTS];
    bh_usb_vhcd_tx_t pending[BH_USB_VHCD_MAX_PENDING];

    /* Controller-level fault injection. */
    bool controller_dead;        /* all operations return BH_USB_ERR_CONTROLLER */
    bool fail_controller_recover; /* controller_recover returns BH_USB_ERR_IO */

    /* Diagnostics. */
    uint64_t submits;
    uint64_t cancels;
    uint64_t resets;
    uint64_t completions_delivered;
    uint64_t last_tx_id;
    bh_usb_completion_t last_completed;
    bool has_last_completed;
    bool duplicate_addr_detected;

    bh_usb_transport_ops_t transport_ops;
    bh_usb_clock_ops_t clock_ops;
} bh_usb_vhcd_t;

void bh_usb_vhcd_init(bh_usb_vhcd_t *hcd);

bh_usb_status_t bh_usb_vhcd_attach(bh_usb_vhcd_t *hcd, bh_usb_enumerator_t *e,
                                   uint32_t port, bh_usb_vdev_t *vdev);

bh_usb_status_t bh_usb_vhcd_detach(bh_usb_vhcd_t *hcd, bh_usb_enumerator_t *e,
                                   uint32_t port);

/* Advance the simulated monotonic clock and drive timers + due completions. */
void bh_usb_vhcd_advance_ns(bh_usb_vhcd_t *hcd, bh_usb_enumerator_t *e,
                            uint64_t delta_ns);

/* Convenience helper: step until idle or max_steps reached. */
uint32_t bh_usb_vhcd_run_until_settled(bh_usb_vhcd_t *hcd,
                                       bh_usb_enumerator_t *e,
                                       uint64_t step_ns,
                                       uint32_t max_steps);

/* Explicitly deliver a stale/duplicate completion to test rejection. */
bh_usb_status_t bh_usb_vhcd_inject_completion(bh_usb_vhcd_t *hcd,
                                              bh_usb_enumerator_t *e,
                                              const bh_usb_completion_t *comp);

/* Explicitly complete any pending async-cancelled transfers. */
void bh_usb_vhcd_flush_cancelled(bh_usb_vhcd_t *hcd, bh_usb_enumerator_t *e);

uint32_t bh_usb_vhcd_pending_count(const bh_usb_vhcd_t *hcd);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_DRIVER_USB_VIRTUAL_HCD_H */
