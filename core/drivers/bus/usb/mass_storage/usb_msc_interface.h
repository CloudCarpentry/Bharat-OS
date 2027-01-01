// SPDX-License-Identifier: MIT
#ifndef BHARAT_DRIVER_USB_MSC_INTERFACE_H
#define BHARAT_DRIVER_USB_MSC_INTERFACE_H

/*
 * USB Mass Storage interface discovery (WP1).
 *
 * Reuses the existing USB descriptor parser and configuration validator.
 * Discovery is descriptive only: a match does not grant device authority or
 * bypass kernel capability checks.
 */

#include "usb_descriptor.h"
#include "usb_transport.h"
#include "usb_msc.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint8_t interface_number;
    uint8_t alternate_setting;
    uint8_t config_value;
    uint8_t interface_class;
    uint8_t interface_subclass;
    uint8_t interface_protocol;
    bh_usb_endpoint_desc_t bulk_in;
    bh_usb_endpoint_desc_t bulk_out;
    uint8_t max_lun;
} bh_usb_msc_interface_t;

/*
 * Find and validate the first SCSI-transparent Bulk-Only Transport interface
 * in a complete configuration descriptor bundle.
 *
 * Validation:
 *   - the whole configuration bundle is first validated by the existing
 *     descriptor validator;
 *   - interface class 0x08, subclass 0x06 and protocol 0x50 are required;
 *   - alternate setting 0 must exist, and extra alternate settings for a
 *     supported mass-storage interface are rejected;
 *   - exactly one bulk IN and one bulk OUT endpoint are required, with no
 *     interrupt, isochronous, control or extra endpoints.
 *
 * Returns specific errors for unsupported subclass, unsupported transport
 * protocol, invalid alternate settings and invalid endpoints.
 */
bh_usb_msc_status_t bh_usb_msc_find_interface(const uint8_t *config_buf, size_t len,
                                              bh_usb_msc_interface_t *out);

/* Build the BOT GET_MAX_LUN class request setup packet. */
bh_usb_msc_status_t bh_usb_msc_make_get_max_lun_setup(uint8_t interface_number,
                                                      bh_usb_setup_packet_t *out);

/* Build the BOT Bulk-Only Mass Storage Reset class request setup packet. */
bh_usb_msc_status_t bh_usb_msc_make_reset_setup(uint8_t interface_number,
                                                bh_usb_setup_packet_t *out);

/*
 * Parse the one-byte GET_MAX_LUN response. A device may stall this request;
 * callers map that stall to max_lun 0 as required by BOT 1.0 section 3.1.
 * Values above 15 are rejected.
 */
bh_usb_msc_status_t bh_usb_msc_parse_max_lun_response(const uint8_t *data, size_t len,
                                                      uint8_t *out_max_lun);

/* Validate a logical unit number against the discovered interface. */
bh_usb_msc_status_t bh_usb_msc_validate_lun(const bh_usb_msc_interface_t *iface,
                                            uint8_t lun);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_DRIVER_USB_MSC_INTERFACE_H */
