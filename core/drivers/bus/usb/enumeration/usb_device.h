// SPDX-License-Identifier: MIT
#ifndef BHARAT_DRIVER_USB_DEVICE_H
#define BHARAT_DRIVER_USB_DEVICE_H

/*
 * USB device lifecycle states and enumerated device record.
 *
 * All storage is bounded and caller-owned. A device MUST NOT be treated as
 * available to class drivers until `state == BH_USB_DEV_CONFIGURED` and
 * `ready_for_class_drivers == true`.
 */

#include "usb_classify.h"
#include "usb_descriptor.h"
#include "usb_transport.h"
#include "usb_interface.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef BH_USB_ENUM_MAX_INTERFACES
#define BH_USB_ENUM_MAX_INTERFACES 16u
#endif

#ifndef BH_USB_ENUM_CONFIG_BUF_SIZE
#define BH_USB_ENUM_CONFIG_BUF_SIZE 1024u
#endif

typedef enum {
    BH_USB_DEV_DISCONNECTED = 0,
    BH_USB_DEV_ATTACHED,
    BH_USB_DEV_DEBOUNCE,
    BH_USB_DEV_RESET_ASSERT,
    BH_USB_DEV_RESET_RECOVERY,
    BH_USB_DEV_DEFAULT_ADDR,
    BH_USB_DEV_GET_DEVICE_DESC_SHORT,
    BH_USB_DEV_SET_ADDRESS,
    BH_USB_DEV_SET_ADDRESS_SETTLE,
    BH_USB_DEV_GET_DEVICE_DESC_FULL,
    BH_USB_DEV_GET_CONFIG_HEADER,
    BH_USB_DEV_GET_CONFIG_FULL,
    BH_USB_DEV_VALIDATE_DESCRIPTORS,
    BH_USB_DEV_SELECT_CONFIG,
    BH_USB_DEV_SET_CONFIGURATION,
    BH_USB_DEV_CONFIGURED,
    BH_USB_DEV_FAILED,
    BH_USB_DEV_CLEANUP_WAIT
} bh_usb_dev_state_t;

typedef struct {
    bh_usb_interface_desc_t desc;
    bh_usb_class_info_t class_info;
} bh_usb_enum_interface_t;

typedef struct {
    bool in_use;
    uint32_t port;
    uint64_t generation;
    bh_usb_dev_state_t state;
    bh_usb_speed_t speed;

    uint8_t address;
    bool holds_default_addr;
    bool address_assigned;
    bool address_retiring;
    bool reset_asserted;

    bool configured;
    bool ready_for_class_drivers;

    uint8_t ep0_max_packet_size;
    bh_usb_device_desc_t device_desc;
    bh_usb_config_desc_t config_desc;
    bh_usb_config_summary_t config_summary;
    bh_usb_class_info_t device_class;

    bh_usb_enum_interface_t interfaces[BH_USB_ENUM_MAX_INTERFACES];
    uint8_t interface_count;

    bh_usb_interface_manager_t iface_mgr;

    uint8_t selected_config_value;
    uint8_t config_index_next;
    uint8_t config_candidates_checked;
    bool config_found;

    uint64_t active_tx_id;
    bool tx_in_flight;
    bool cancel_pending;
    bool detached_during_cleanup;
    uint16_t expected_length;

    uint64_t deadline_ns;
    uint8_t retry_count;
    bh_usb_status_t last_error;
    bh_usb_desc_status_t last_desc_error;

    /* Per-device control transfer scratch buffer (never shared while busy). */
    uint8_t scratch[BH_USB_ENUM_CONFIG_BUF_SIZE];
} bh_usb_device_t;

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_DRIVER_USB_DEVICE_H */
