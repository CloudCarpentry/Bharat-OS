// SPDX-License-Identifier: MIT
#ifndef BHARAT_DRIVER_USB_VIRTUAL_DEVICE_H
#define BHARAT_DRIVER_USB_VIRTUAL_DEVICE_H

/*
 * Descriptor-based virtual USB device model (host-only simulation).
 * Not an operational class driver.
 */

#include "usb_transport.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BH_USB_VDEV_MAX_CONFIGS 4u

typedef struct {
    const uint8_t *data;
    size_t length;
    uint8_t value;
} bh_usb_vdev_config_t;

typedef struct {
    bh_usb_speed_t speed;
    const uint8_t *device_desc;
    size_t device_desc_length;
    bh_usb_vdev_config_t configs[BH_USB_VDEV_MAX_CONFIGS];
    uint8_t config_count;

    /* Current simulated runtime state. */
    uint8_t current_address;
    uint8_t current_config;

    /* Deterministic fault injection controls (BH-USB-002R Task 1.9). */
    uint64_t transfer_delay_ns;
    bool fail_reset;
    bool stall_all;
    bool stall_on_request;
    uint8_t stall_request_code;
    bool drop_next_completion;
    bool drop_all_completions;
    bool duplicate_completion;
    bool async_cancel;
    bool force_short_device_desc;
    uint16_t max_short_device_desc_bytes;
    bool override_config_reply_len;
    uint16_t config_reply_len;
    bool auto_disconnect_enabled;
    uint32_t auto_disconnect_after_tx;
    uint32_t tx_seen_count;

    /* Cancellation fault modes. */
    bool fail_cancel;                /* cancel_transfer returns BH_USB_ERR_IO */
    bool cancel_never_complete;      /* async cancel that never delivers */
    bool lose_cancel_completion;     /* async cancel completion is lost */
    uint64_t cancel_completion_delay_ns; /* late cancellation completion */

    /* SET_ADDRESS completion fault modes. */
    /* 0 = normal, 1 = drop before applying (device stays at 0),
       2 = apply address then drop completion (device accepted address). */
    uint8_t set_address_drop_mode;

    /* Port / recovery fault modes. */
    bool fail_port_status;           /* port_status returns BH_USB_ERR_IO */
    bool fail_port_recover;          /* port_recover returns BH_USB_ERR_IO */
    bool disconnect_during_recovery; /* port_recover disconnects device */
    bool overcurrent;                /* port reports overcurrent */
} bh_usb_vdev_t;

void bh_usb_vdev_init(bh_usb_vdev_t *vdev, bh_usb_speed_t speed,
                      const uint8_t *device_desc, size_t device_desc_len);

bh_usb_status_t bh_usb_vdev_add_config(bh_usb_vdev_t *vdev,
                                       const uint8_t *cfg_data,
                                       size_t cfg_len,
                                       uint8_t cfg_value);

void bh_usb_vdev_reset(bh_usb_vdev_t *vdev);

/* Handle a standard control setup packet against the simulated device. */
bh_usb_status_t bh_usb_vdev_handle_control(bh_usb_vdev_t *vdev,
                                           const bh_usb_control_request_t *req,
                                           uint16_t *out_transferred);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_DRIVER_USB_VIRTUAL_DEVICE_H */
