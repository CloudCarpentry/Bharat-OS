// SPDX-License-Identifier: MIT
#ifndef BHARAT_DRIVER_USB_HUB_H
#define BHARAT_DRIVER_USB_HUB_H

/*
 * Portable USB 2.0 hub protocol helpers (BH-USB-P1-007A).
 *
 * This module is freestanding C11. It performs no I/O, allocation, or
 * architecture-specific access. All multi-byte fields use explicit
 * little-endian decoding.
 */

#include "usb_transport.h"
#include "usb_descriptor.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BH_USB_HUB_DESCRIPTOR_TYPE 0x29u
#define BH_USB_HUB_DESC_MAX_BITMAP_BYTES 32u /* covers up to 255 ports */

/* Hub port feature selectors (USB 2.0 Table 11-17). */
#define BH_USB_HUB_PORT_FEATURE_CONNECTION 0u
#define BH_USB_HUB_PORT_FEATURE_ENABLE 1u
#define BH_USB_HUB_PORT_FEATURE_SUSPEND 2u
#define BH_USB_HUB_PORT_FEATURE_OVER_CURRENT 3u
#define BH_USB_HUB_PORT_FEATURE_RESET 4u
#define BH_USB_HUB_PORT_FEATURE_POWER 8u
#define BH_USB_HUB_PORT_FEATURE_LOW_SPEED 9u
#define BH_USB_HUB_PORT_FEATURE_C_CONNECTION 16u
#define BH_USB_HUB_PORT_FEATURE_C_ENABLE 17u
#define BH_USB_HUB_PORT_FEATURE_C_SUSPEND 18u
#define BH_USB_HUB_PORT_FEATURE_C_OVER_CURRENT 19u
#define BH_USB_HUB_PORT_FEATURE_C_RESET 20u
#define BH_USB_HUB_PORT_FEATURE_TEST 21u
#define BH_USB_HUB_PORT_FEATURE_INDICATOR 22u

/* Hub feature selectors. */
#define BH_USB_HUB_FEATURE_C_LOCAL_POWER 0u
#define BH_USB_HUB_FEATURE_C_OVER_CURRENT 1u

/* Hub characteristics helpers. */
#define BH_USB_HUB_CHAR_POWER_MASK 0x0003u
#define BH_USB_HUB_CHAR_COMPOUND 0x0004u
#define BH_USB_HUB_CHAR_OVERCURRENT_MASK 0x0018u
#define BH_USB_HUB_CHAR_TT_THINK_MASK 0x0060u
#define BH_USB_HUB_CHAR_PORT_INDICATORS 0x0080u

typedef enum {
    BH_USB_HUB_TT_NONE = 0,
    BH_USB_HUB_TT_SINGLE,
    BH_USB_HUB_TT_MULTI
} bh_usb_hub_tt_mode_t;

typedef struct {
    uint8_t bLength;
    uint8_t bDescriptorType;
    uint8_t bNbrPorts;
    uint16_t wHubCharacteristics;
    uint8_t bPwrOn2PwrGood;
    uint8_t bHubContrCurrent;
    uint8_t bitmap_bytes;
    uint8_t device_removable[BH_USB_HUB_DESC_MAX_BITMAP_BYTES];
    uint8_t port_pwr_ctrl_mask[BH_USB_HUB_DESC_MAX_BITMAP_BYTES];
} bh_usb_hub_descriptor_t;

typedef struct {
    uint16_t wHubStatus;
    uint16_t wHubChange;
    bool local_power_good;
    bool over_current;
    bool local_power_changed;
    bool over_current_changed;
} bh_usb_hub_status_t;

typedef struct {
    uint16_t wPortStatus;
    uint16_t wPortChange;
    bool connected;
    bool enabled;
    bool suspended;
    bool over_current;
    bool reset;
    bool powered;
    bool low_speed;
    bool connect_changed;
    bool enable_changed;
    bool suspend_changed;
    bool over_current_changed;
    bool reset_changed;
} bh_usb_hub_port_status_t;

/* Parsing / decoding. */
bh_usb_status_t bh_usb_hub_parse_descriptor(const uint8_t *buf, size_t len,
                                           bh_usb_hub_descriptor_t *out);

bh_usb_status_t bh_usb_hub_decode_hub_status(const uint8_t *buf, size_t len,
                                            bh_usb_hub_status_t *out);

bh_usb_status_t bh_usb_hub_decode_port_status(const uint8_t *buf, size_t len,
                                             bh_usb_hub_port_status_t *out);

/* Change bitmap parsing. out_changed must have at least port_count entries. */
bh_usb_status_t bh_usb_hub_parse_change_bitmap(const uint8_t *buf, size_t len,
                                               uint8_t port_count,
                                               bool *out_changed,
                                               size_t out_changed_size);

bh_usb_status_t bh_usb_hub_get_changed_ports(const uint8_t *buf, size_t len,
                                             uint8_t port_count,
                                             uint8_t *out_ports,
                                             size_t capacity,
                                             size_t *out_count);

/* Hub device protocol / transaction translator support reporting. */
bh_usb_status_t bh_usb_hub_validate_hub_device(const bh_usb_device_desc_t *dev,
                                              bh_usb_speed_t speed,
                                              bh_usb_hub_tt_mode_t *out_tt_mode);

/* Class request builders. */
bh_usb_status_t bh_usb_hub_make_get_hub_status_setup(bh_usb_setup_packet_t *out);

bh_usb_status_t bh_usb_hub_make_get_port_status_setup(uint8_t port,
                                                     bh_usb_setup_packet_t *out);

bh_usb_status_t bh_usb_hub_make_set_port_feature_setup(uint8_t port,
                                                      uint16_t feature,
                                                      bh_usb_setup_packet_t *out);

bh_usb_status_t bh_usb_hub_make_clear_port_feature_setup(uint8_t port,
                                                        uint16_t feature,
                                                        bh_usb_setup_packet_t *out);

bh_usb_status_t bh_usb_hub_make_clear_hub_feature_setup(uint16_t feature,
                                                       bh_usb_setup_packet_t *out);

/* Convenience request builders. */
bh_usb_status_t bh_usb_hub_make_port_power_on_setup(uint8_t port,
                                                   bh_usb_setup_packet_t *out);

bh_usb_status_t bh_usb_hub_make_port_power_off_setup(uint8_t port,
                                                    bh_usb_setup_packet_t *out);

bh_usb_status_t bh_usb_hub_make_port_reset_setup(uint8_t port,
                                                bh_usb_setup_packet_t *out);

bh_usb_status_t bh_usb_hub_make_port_suspend_setup(uint8_t port,
                                                  bh_usb_setup_packet_t *out);

bh_usb_status_t bh_usb_hub_make_port_resume_setup(uint8_t port,
                                                 bh_usb_setup_packet_t *out);

/* Characteristics helpers. */
uint8_t bh_usb_hub_power_switching_mode(const bh_usb_hub_descriptor_t *desc);
uint8_t bh_usb_hub_overcurrent_mode(const bh_usb_hub_descriptor_t *desc);
bool bh_usb_hub_is_compound(const bh_usb_hub_descriptor_t *desc);
bool bh_usb_hub_has_port_indicators(const bh_usb_hub_descriptor_t *desc);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_DRIVER_USB_HUB_H */
