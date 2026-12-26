// SPDX-License-Identifier: MIT
#ifndef BHARAT_DRIVER_USB_DEVICE_H
#define BHARAT_DRIVER_USB_DEVICE_H

/*
 * USB device lifecycle states and enumerated device record.
 *
 * All storage is bounded and caller-owned. A device MUST NOT be treated as
 * available to class drivers until `state == BH_USB_DEV_CONFIGURED` and
 * `ready_for_class_drivers == true`.
 *
 * Resource profiles (BH-USB-002R Task 1.8):
 *   BH_USB_ENUM_PROFILE_TINY      2 devices,  2 interfaces, 256-byte scratch
 *   BH_USB_ENUM_PROFILE_EMBEDDED  4 devices,  4 interfaces, 1024-byte scratch
 *   BH_USB_ENUM_PROFILE_GENERAL   8 devices, 16 interfaces, 1024-byte scratch
 *
 * Every macro can still be overridden explicitly. Unsupported combinations
 * fail to compile below.
 */

#include "usb_classify.h"
#include "usb_descriptor.h"
#include "usb_transport.h"

#ifdef __cplusplus
extern "C" {
#endif

#if defined(BH_USB_ENUM_PROFILE_TINY)
#ifndef BH_USB_ENUM_MAX_DEVICES
#define BH_USB_ENUM_MAX_DEVICES 2u
#endif
#ifndef BH_USB_ENUM_MAX_INTERFACES
#define BH_USB_ENUM_MAX_INTERFACES 2u
#endif
#ifndef BH_USB_ENUM_CONFIG_BUF_SIZE
#define BH_USB_ENUM_CONFIG_BUF_SIZE 256u
#endif
#elif defined(BH_USB_ENUM_PROFILE_EMBEDDED)
#ifndef BH_USB_ENUM_MAX_DEVICES
#define BH_USB_ENUM_MAX_DEVICES 4u
#endif
#ifndef BH_USB_ENUM_MAX_INTERFACES
#define BH_USB_ENUM_MAX_INTERFACES 4u
#endif
#ifndef BH_USB_ENUM_CONFIG_BUF_SIZE
#define BH_USB_ENUM_CONFIG_BUF_SIZE 1024u
#endif
#else
#ifndef BH_USB_ENUM_MAX_DEVICES
#define BH_USB_ENUM_MAX_DEVICES 8u
#endif
#ifndef BH_USB_ENUM_MAX_INTERFACES
#define BH_USB_ENUM_MAX_INTERFACES 16u
#endif
#ifndef BH_USB_ENUM_CONFIG_BUF_SIZE
#define BH_USB_ENUM_CONFIG_BUF_SIZE 1024u
#endif
#endif

/* Compile-time validation of unsupported resource combinations. */
#if (BH_USB_ENUM_MAX_DEVICES < 1) || (BH_USB_ENUM_MAX_DEVICES > BH_USB_MAX_DEVICE_ADDR)
#error "BH_USB_ENUM_MAX_DEVICES must be in 1..127"
#endif
#if (BH_USB_ENUM_MAX_INTERFACES < 1) || (BH_USB_ENUM_MAX_INTERFACES > 32)
#error "BH_USB_ENUM_MAX_INTERFACES must be in 1..32 (descriptor parser limit)"
#endif
#if (BH_USB_ENUM_CONFIG_BUF_SIZE < BH_USB_DESC_DEVICE_SIZE) || \
    (BH_USB_ENUM_CONFIG_BUF_SIZE > BH_USB_DESC_MAX_CONFIGURATION_BYTES)
#error "BH_USB_ENUM_CONFIG_BUF_SIZE must be in 18..4096"
#endif

typedef enum {
    BH_USB_DEV_DISCONNECTED = 0,
    BH_USB_DEV_ATTACHED,
    BH_USB_DEV_DEBOUNCE,
    BH_USB_DEV_DEFAULT_ADDR_WAIT,
    BH_USB_DEV_RESET_ASSERT,
    BH_USB_DEV_RESET_RECOVERY,
    BH_USB_DEV_DEFAULT_ADDR,
    BH_USB_DEV_GET_DEVICE_DESC_SHORT,
    BH_USB_DEV_SET_ADDRESS,
    BH_USB_DEV_SET_ADDRESS_UNCERTAIN,
    BH_USB_DEV_SET_ADDRESS_SETTLE,
    BH_USB_DEV_GET_DEVICE_DESC_FULL,
    BH_USB_DEV_GET_CONFIG_HEADER,
    BH_USB_DEV_GET_CONFIG_FULL,
    BH_USB_DEV_VALIDATE_DESCRIPTORS,
    BH_USB_DEV_SELECT_CONFIG,
    BH_USB_DEV_SET_CONFIGURATION,
    BH_USB_DEV_CONFIGURED,
    BH_USB_DEV_FAILED,
    BH_USB_DEV_CLEANUP_WAIT,
    BH_USB_DEV_QUARANTINED
} bh_usb_dev_state_t;

/* Observable reason why a device entered CLEANUP_WAIT or QUARANTINED. */
typedef enum {
    BH_USB_FAIL_REASON_NONE = 0,
    BH_USB_FAIL_REASON_DISCONNECTED,
    BH_USB_FAIL_REASON_DESCRIPTOR,
    BH_USB_FAIL_REASON_PROTOCOL,
    BH_USB_FAIL_REASON_NO_ADDRESS,
    BH_USB_FAIL_REASON_OVER_CURRENT,
    BH_USB_FAIL_REASON_PORT_STATUS,
    BH_USB_FAIL_REASON_RESET,
    BH_USB_FAIL_REASON_TIMEOUT,
    BH_USB_FAIL_REASON_CANCEL_UNCONFIRMED,
    BH_USB_FAIL_REASON_SET_ADDRESS_AMBIGUOUS,
    BH_USB_FAIL_REASON_RECOVERY_FAILED,
    BH_USB_FAIL_REASON_CONTROLLER_UNRESPONSIVE,
    BH_USB_FAIL_REASON_RESOURCE_LIMIT
} bh_usb_fail_reason_t;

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
    bool address_quarantined;
    bool reset_asserted;

    bool configured;
    bool ready_for_class_drivers;
    bool degraded;
    bool quarantined;

    uint8_t ep0_max_packet_size;
    bh_usb_device_desc_t device_desc;
    bh_usb_config_desc_t config_desc;
    bh_usb_config_summary_t config_summary;
    bh_usb_class_info_t device_class;

    bh_usb_enum_interface_t interfaces[BH_USB_ENUM_MAX_INTERFACES];
    uint8_t interface_count;

    uint8_t selected_config_value;
    uint8_t config_index_next;
    uint8_t config_candidates_checked;
    bool config_found;

    uint64_t active_tx_id;
    uint64_t active_tx_generation;
    uint8_t active_tx_address;
    bh_usb_dev_state_t active_tx_state;
    bool tx_in_flight;
    bool cancel_pending;
    bool detached_during_cleanup;
    bool cleanup_needs_recovery;
    bool cleanup_set_address_uncertain;
    uint16_t expected_length;

    uint64_t deadline_ns;
    uint64_t wait_deadline_ns;
    uint64_t cleanup_deadline_ns;
    uint64_t recovery_deadline_ns;
    uint8_t retry_count;
    uint8_t cancel_retry_count;
    uint8_t recovery_retry_count;
    bh_usb_status_t last_error;
    bh_usb_status_t last_cancel_result;
    bh_usb_fail_reason_t fail_reason;
    bh_usb_desc_status_t last_desc_error;

    /* Per-device control transfer scratch buffer (never shared while busy). */
    uint8_t scratch[BH_USB_ENUM_CONFIG_BUF_SIZE];
} bh_usb_device_t;

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_DRIVER_USB_DEVICE_H */
