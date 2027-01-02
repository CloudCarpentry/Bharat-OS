// SPDX-License-Identifier: MIT
#ifndef BHARAT_DRIVER_USB_XHCI_TRANSFER_H
#define BHARAT_DRIVER_USB_XHCI_TRANSFER_H

/*
 * Portable preparation of xHCI control, bulk and interrupt transfers.
 *
 * Control transfers are prepared as the xHCI-defined sequence of a Setup Stage
 * TD, an optional Data Stage TD and a Status Stage TD (a no-data control
 * transfer has only Setup and Status). Bulk and interrupt transfers use one
 * Normal TRB.
 *
 * Address Device semantics:
 *   xHCI assigns the USB device address through the Address Device command.
 *   A legacy USB SET_ADDRESS control request MUST NOT be forwarded unchanged.
 *   bh_xhci_prepare_control() rejects it with BH_XHCI_ERR_ADDRESS_DEVICE_REQUIRED
 *   and documents that the USB enumeration transport adapter must issue an
 *   Address Device command instead and report its completion as the result of
 *   the prior "set address" step.
 */

#include "../enumeration/usb_transport.h"
#include "xhci_ring.h"
#include "xhci_trb.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BH_XHCI_CONTROL_MAX_TRBS 3u

typedef struct {
    bh_xhci_trb_t trbs[BH_XHCI_CONTROL_MAX_TRBS];
    uint32_t trb_count;
    uint16_t data_length;
    bool has_data;
    bool dir_in;
} bh_xhci_transfer_plan_t;

/* Returns true for a standard device SET_ADDRESS setup request. */
bool bh_xhci_setup_is_set_address(const bh_usb_setup_packet_t *setup);

/*
 * Prepare a control transfer.
 * `length` must equal setup->wLength. For a data stage the direction is taken
 * from bmRequestType bit 7 and `data_dma` must be a valid non-zero DMA address.
 */
bh_xhci_status_t bh_xhci_prepare_control(const bh_usb_setup_packet_t *setup,
                                         uint64_t data_dma,
                                         uint16_t length,
                                         uint16_t interrupter_target,
                                         bh_xhci_transfer_plan_t *out_plan);

/* Prepare a single Normal TRB for a bulk IN/OUT transfer. */
bh_xhci_status_t bh_xhci_prepare_bulk(uint64_t buffer_dma,
                                      uint32_t length,
                                      bool dir_in,
                                      uint16_t interrupter_target,
                                      bh_xhci_trb_t *out_trb);

/* Prepare a single Normal TRB for an interrupt IN/OUT transfer. */
bh_xhci_status_t bh_xhci_prepare_interrupt(uint64_t buffer_dma,
                                           uint32_t length,
                                           bool dir_in,
                                           uint16_t interrupter_target,
                                           bool block_event_interrupt,
                                           bh_xhci_trb_t *out_trb);

/* Submit all TRBs in a control plan as one tracked transfer descriptor. */
bh_xhci_status_t bh_xhci_submit_plan(bh_xhci_ring_t *ring,
                                     const bh_xhci_transfer_plan_t *plan,
                                     bh_xhci_td_t *out_td);

/* Map a USB endpoint address to an xHCI Device Context Index (DCI). */
uint8_t bh_xhci_endpoint_dci(uint8_t endpoint_address);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_DRIVER_USB_XHCI_TRANSFER_H */
