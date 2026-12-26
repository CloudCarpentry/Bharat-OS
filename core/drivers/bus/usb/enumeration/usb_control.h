// SPDX-License-Identifier: MIT
#ifndef BHARAT_DRIVER_USB_CONTROL_H
#define BHARAT_DRIVER_USB_CONTROL_H

/*
 * Standard USB 2.0 Chapter 9 control request builders and setup packet codec.
 *
 * All wire encoding/decoding uses explicit little-endian byte accesses.
 * No input or output buffer is cast to a packed struct.
 */

#include "usb_transport.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BH_USB_SETUP_PACKET_SIZE 8u

/* bmRequestType masks (USB 2.0 Table 9-2). */
#define BH_USB_REQTYPE_DIR_MASK       0x80u
#define BH_USB_REQTYPE_DIR_OUT        0x00u
#define BH_USB_REQTYPE_DIR_IN         0x80u
#define BH_USB_REQTYPE_TYPE_MASK      0x60u
#define BH_USB_REQTYPE_TYPE_STANDARD  0x00u
#define BH_USB_REQTYPE_TYPE_CLASS     0x20u
#define BH_USB_REQTYPE_TYPE_VENDOR    0x40u
#define BH_USB_REQTYPE_RECIP_MASK     0x1Fu
#define BH_USB_REQTYPE_RECIP_DEVICE   0x00u
#define BH_USB_REQTYPE_RECIP_IFACE    0x01u
#define BH_USB_REQTYPE_RECIP_ENDPOINT 0x02u
#define BH_USB_REQTYPE_RECIP_OTHER    0x03u

/* Standard bRequest codes (USB 2.0 Table 9-4). */
#define BH_USB_REQ_GET_STATUS        0x00u
#define BH_USB_REQ_CLEAR_FEATURE     0x01u
#define BH_USB_REQ_SET_FEATURE       0x03u
#define BH_USB_REQ_SET_ADDRESS       0x05u
#define BH_USB_REQ_GET_DESCRIPTOR    0x06u
#define BH_USB_REQ_SET_DESCRIPTOR    0x07u
#define BH_USB_REQ_GET_CONFIGURATION 0x08u
#define BH_USB_REQ_SET_CONFIGURATION 0x09u
#define BH_USB_REQ_GET_INTERFACE     0x0Au
#define BH_USB_REQ_SET_INTERFACE     0x0Bu

/* Encode a host-endian setup packet into 8 little-endian wire bytes. */
bh_usb_status_t bh_usb_setup_encode(const bh_usb_setup_packet_t *pkt, uint8_t wire[8]);

/* Decode 8 little-endian wire bytes into a host-endian setup packet. */
bh_usb_status_t bh_usb_setup_decode(const uint8_t wire[8], bh_usb_setup_packet_t *out);

/* Standard GET_DESCRIPTOR request (device-to-host). */
bh_usb_status_t bh_usb_make_get_descriptor_setup(uint8_t desc_type, uint8_t desc_index,
                                                 uint16_t lang_id, uint16_t length,
                                                 bh_usb_setup_packet_t *out);

/* Standard SET_ADDRESS request (host-to-device, no data stage, addr 1..127). */
bh_usb_status_t bh_usb_make_set_address_setup(uint8_t address,
                                              bh_usb_setup_packet_t *out);

/* Standard SET_CONFIGURATION request (host-to-device, no data stage). */
bh_usb_status_t bh_usb_make_set_config_setup(uint8_t config_value,
                                             bh_usb_setup_packet_t *out);

/* Standard GET_CONFIGURATION request (device-to-host, 1 byte). */
bh_usb_status_t bh_usb_make_get_config_setup(bh_usb_setup_packet_t *out);

/* Standard SET_INTERFACE request (host-to-device, no data stage). */
bh_usb_status_t bh_usb_make_set_interface_setup(uint8_t interface_number,
                                                uint8_t alt_setting,
                                                bh_usb_setup_packet_t *out);

/*
 * Populate and validate a control transfer request.
 * Checks direction matches bmRequestType, address <= 127, ep0 MPS is valid
 * (8/16/32/64), length matches setup.wLength, and data != NULL when length > 0.
 */
bh_usb_status_t bh_usb_control_prepare(uint32_t port, uint8_t device_address,
                                       uint8_t ep0_max_packet_size,
                                       bh_usb_speed_t speed,
                                       const bh_usb_setup_packet_t *setup,
                                       uint8_t *data, uint16_t length,
                                       uint64_t timeout_ns,
                                       bh_usb_control_request_t *out);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_DRIVER_USB_CONTROL_H */
