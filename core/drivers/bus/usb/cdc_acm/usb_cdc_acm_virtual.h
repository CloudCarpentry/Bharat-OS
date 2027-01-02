// SPDX-License-Identifier: MIT
#ifndef BHARAT_DRIVER_USB_CDC_ACM_VIRTUAL_H
#define BHARAT_DRIVER_USB_CDC_ACM_VIRTUAL_H

#include "usb_cdc_acm_serial.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint8_t *echo_buf;
    size_t echo_cap;
    uint64_t async_delay_ns;
    bool async_cancel_in_progress;
} bh_usb_cdc_acm_virtual_config_t;

typedef struct {
    uint8_t *echo_buf;
    size_t echo_cap;
    size_t echo_head;
    size_t echo_tail;
    size_t echo_count;

    bool connected;

    bool inject_stall_next;
    bool inject_disconnect_next;
    bool inject_reset_next;
    bh_usb_cdc_acm_status_t inject_transport_status_next;
    bool inject_short_transfer;
    size_t short_transfer_bytes;

    uint64_t async_delay_ns;
    bool async_cancel_in_progress;

    bool pending_valid;
    bool pending_cancelled;
    uint64_t pending_ready_ns;
    bh_usb_cdc_acm_completion_t pending_comp;

    uint64_t now_ns;
    uint64_t commands;
    uint64_t resets;
    uint64_t disconnects;
    uint64_t stalls;
} bh_usb_cdc_acm_virtual_t;

bh_usb_cdc_acm_status_t bh_usb_cdc_acm_virtual_init(
    bh_usb_cdc_acm_virtual_t *vdev,
    const bh_usb_cdc_acm_virtual_config_t *config);

void bh_usb_cdc_acm_virtual_disconnect(bh_usb_cdc_acm_virtual_t *vdev);
bh_usb_cdc_acm_status_t bh_usb_cdc_acm_virtual_reconnect(bh_usb_cdc_acm_virtual_t *vdev);
bh_usb_cdc_acm_status_t bh_usb_cdc_acm_virtual_reset(bh_usb_cdc_acm_virtual_t *vdev);

void bh_usb_cdc_acm_virtual_advance_ns(bh_usb_cdc_acm_virtual_t *vdev, uint64_t delta_ns);

const bh_usb_cdc_acm_transport_ops_t *bh_usb_cdc_acm_virtual_transport_ops(void);

bh_usb_cdc_acm_status_t bh_usb_cdc_acm_virtual_step(
    bh_usb_cdc_acm_virtual_t *vdev, bh_usb_cdc_acm_device_t *dev);

bool bh_usb_cdc_acm_virtual_take_completion(
    bh_usb_cdc_acm_virtual_t *vdev, uint64_t now_ns,
    bh_usb_cdc_acm_completion_t *out);

bh_usb_cdc_acm_status_t bh_usb_cdc_acm_virtual_inject_completion(
    bh_usb_cdc_acm_virtual_t *vdev, bh_usb_cdc_acm_device_t *dev,
    const bh_usb_cdc_acm_completion_t *comp);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_DRIVER_USB_CDC_ACM_VIRTUAL_H */
