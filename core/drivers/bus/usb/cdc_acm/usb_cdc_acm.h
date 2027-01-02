// SPDX-License-Identifier: MIT
#ifndef BHARAT_DRIVER_USB_CDC_ACM_H
#define BHARAT_DRIVER_USB_CDC_ACM_H

/*
 * Shared contracts for the portable USB CDC-ACM (Abstract Control Model)
 * serial communication class driver.
 *
 * Specifications baseline:
 *   - USB CDC 1.1: Communication Device Class
 *   - USB CDC 1.1: PSTN sub-class (ACM)
 *   - USB 2.0 Chapter 9 descriptors
 *
 * Design rules:
 *   - Freestanding C11, no heap allocation, no global mutable state.
 *   - Untrusted wire bytes decoded explicitly; no packed struct casts.
 *   - No hardware register access, scheduler or timer dependency.
 *   - All buffers and state objects are caller-owned and bounded.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "usb_descriptor.h"
#include "usb_transport.h"

#ifdef __cplusplus
extern "C" {
#endif

/* USB class triple for CDC control (communication) interface. */
#define BH_USB_CDC_ACM_CLASS_CDC 0x02u
#define BH_USB_CDC_ACM_SUBCLASS_ACM 0x02u
/* Data interface class (CDC Data). */
#define BH_USB_CDC_ACM_CLASS_DATA 0x0Au
#define BH_USB_CDC_ACM_SUBCLASS_DATA 0x00u
#define BH_USB_CDC_ACM_PROTOCOL_NONE 0x00u

/* Class-specific interface descriptor type (functional descriptors). */
#define BH_USB_CDC_ACM_DESC_TYPE_CS_INTERFACE 0x24u

/* Functional descriptor subtypes. */
#define BH_USB_CDC_ACM_FD_SUBTYPE_HEADER 0x00u
#define BH_USB_CDC_ACM_FD_SUBTYPE_CALL_MGMT 0x01u
#define BH_USB_CDC_ACM_FD_SUBTYPE_ACM 0x02u
#define BH_USB_CDC_ACM_FD_SUBTYPE_UNION 0x06u
#define BH_USB_CDC_ACM_FD_SUBTYPE_COUNTRY 0x07u

/* CDC bcd version. */
#define BH_USB_CDC_ACM_BCD_CDC 0x0110u

/* Class-specific control requests (CDC 1.1 section 6.2). */
#define BH_USB_CDC_ACM_REQ_SET_LINE_CODING 0x20u
#define BH_USB_CDC_ACM_REQ_GET_LINE_CODING 0x21u
#define BH_USB_CDC_ACM_REQ_SET_CONTROL_LINE_STATE 0x22u
#define BH_USB_CDC_ACM_REQ_SEND_BREAK 0x23u

/* bmRequestType for class requests to interface. */
#define BH_USB_CDC_ACM_REQ_TYPE_OUT 0x21u /* OUT | CLASS | INTERFACE */
#define BH_USB_CDC_ACM_REQ_TYPE_IN 0xA1u  /* IN  | CLASS | INTERFACE */

/* Line coding char format. */
#define BH_USB_CDC_ACM_STOP_1 0u
#define BH_USB_CDC_ACM_STOP_1_5 1u
#define BH_USB_CDC_ACM_STOP_2 2u

/* Line coding parity. */
#define BH_USB_CDC_ACM_PARITY_NONE 0u
#define BH_USB_CDC_ACM_PARITY_ODD 1u
#define BH_USB_CDC_ACM_PARITY_EVEN 2u
#define BH_USB_CDC_ACM_PARITY_MARK 3u
#define BH_USB_CDC_ACM_PARITY_SPACE 4u

/* Control line state bits (wValue for SET_CONTROL_LINE_STATE). */
#define BH_USB_CDC_ACM_CTRL_DTR 0x0001u
#define BH_USB_CDC_ACM_CTRL_RTS 0x0002u

/* Serial state notification bits (2-byte payload). */
#define BH_USB_CDC_ACM_SS_RX_CARRIER 0x0001u /* DCD */
#define BH_USB_CDC_ACM_SS_TX_CARRIER 0x0002u /* DSR */
#define BH_USB_CDC_ACM_SS_BREAK 0x0004u
#define BH_USB_CDC_ACM_SS_RING 0x0008u
#define BH_USB_CDC_ACM_SS_FRAMING 0x0010u
#define BH_USB_CDC_ACM_SS_PARITY 0x0020u
#define BH_USB_CDC_ACM_SS_OVERRUN 0x0040u

/* Notification header constants. */
#define BH_USB_CDC_ACM_NOTIFY_SERIAL_STATE 0x20u
#define BH_USB_CDC_ACM_NOTIFY_HEADER_SIZE 8u
#define BH_USB_CDC_ACM_SERIAL_STATE_DATA_SIZE 2u
#define BH_USB_CDC_ACM_SERIAL_STATE_TOTAL_SIZE 10u

/* Line coding wire size. */
#define BH_USB_CDC_ACM_LINE_CODING_SIZE 7u

/* Explicit compile-time resource limits. */
#ifndef BH_USB_CDC_ACM_MAX_TRANSFER_BYTES
#define BH_USB_CDC_ACM_MAX_TRANSFER_BYTES 65536u
#endif
#ifndef BH_USB_CDC_ACM_TX_BUFFER_SIZE
#define BH_USB_CDC_ACM_TX_BUFFER_SIZE 4096u
#endif
#ifndef BH_USB_CDC_ACM_RX_BUFFER_SIZE
#define BH_USB_CDC_ACM_RX_BUFFER_SIZE 4096u
#endif
#ifndef BH_USB_CDC_ACM_MAX_DEVICES
#define BH_USB_CDC_ACM_MAX_DEVICES 8u
#endif
#ifndef BH_USB_CDC_ACM_MAX_UNION_SUBORDINATES
#define BH_USB_CDC_ACM_MAX_UNION_SUBORDINATES 4u
#endif

typedef enum {
    BH_USB_CDC_ACM_STATUS_OK = 0,
    BH_USB_CDC_ACM_STATUS_IN_PROGRESS = 1,

    BH_USB_CDC_ACM_ERR_INVALID_ARG = -1,
    BH_USB_CDC_ACM_ERR_DESCRIPTOR = -2,
    BH_USB_CDC_ACM_ERR_NO_INTERFACE = -3,
    BH_USB_CDC_ACM_ERR_UNSUPPORTED_CLASS = -4,
    BH_USB_CDC_ACM_ERR_UNSUPPORTED_SUBCLASS = -5,
    BH_USB_CDC_ACM_ERR_UNSUPPORTED_PROTOCOL = -6,
    BH_USB_CDC_ACM_ERR_INVALID_ALT_SETTING = -7,
    BH_USB_CDC_ACM_ERR_INVALID_ENDPOINT = -8,
    BH_USB_CDC_ACM_ERR_INVALID_FUNCTIONAL_DESC = -9,
    BH_USB_CDC_ACM_ERR_NO_ASSOCIATION = -10,
    BH_USB_CDC_ACM_ERR_NO_SPACE = -11,
    BH_USB_CDC_ACM_ERR_OVERFLOW = -12,
    BH_USB_CDC_ACM_ERR_BAD_STATE = -13,
    BH_USB_CDC_ACM_ERR_PROTOCOL = -14,
    BH_USB_CDC_ACM_ERR_BAD_NOTIFICATION = -15,
    BH_USB_CDC_ACM_ERR_TIMEOUT = -16,
    BH_USB_CDC_ACM_ERR_CANCELLED = -17,
    BH_USB_CDC_ACM_ERR_STALLED = -18,
    BH_USB_CDC_ACM_ERR_DISCONNECTED = -19,
    BH_USB_CDC_ACM_ERR_RESET = -20,
    BH_USB_CDC_ACM_ERR_IO = -21,
    BH_USB_CDC_ACM_ERR_NO_DEVICE = -22,
    BH_USB_CDC_ACM_ERR_STALE = -23,
    BH_USB_CDC_ACM_ERR_UNSUPPORTED = -24,
    BH_USB_CDC_ACM_ERR_INCOMPLETE = -25,
    BH_USB_CDC_ACM_ERR_LINE_CODING = -26,
    BH_USB_CDC_ACM_ERR_BUSY = -27
} bh_usb_cdc_acm_status_t;

const char *bh_usb_cdc_acm_status_string(bh_usb_cdc_acm_status_t status);

/* Line coding structure (host-endian). */
typedef struct {
    uint32_t dwDTERate;
    uint8_t bCharFormat;
    uint8_t bParityType;
    uint8_t bDataBits;
} bh_usb_cdc_acm_line_coding_t;

/* Explicit little-endian wire helpers. */
static inline uint16_t bh_usb_cdc_acm_read_le16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | (uint16_t)((uint16_t)p[1] << 8));
}

static inline uint32_t bh_usb_cdc_acm_read_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline void bh_usb_cdc_acm_write_le16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static inline void bh_usb_cdc_acm_write_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

/* Encode/decode line coding to/from 7 bytes. */
bh_usb_cdc_acm_status_t bh_usb_cdc_acm_line_coding_encode(
    const bh_usb_cdc_acm_line_coding_t *lc, uint8_t *out, size_t len);

bh_usb_cdc_acm_status_t bh_usb_cdc_acm_line_coding_decode(
    const uint8_t *data, size_t len, bh_usb_cdc_acm_line_coding_t *out);

/* Validate line coding fields. */
bh_usb_cdc_acm_status_t bh_usb_cdc_acm_line_coding_validate(
    const bh_usb_cdc_acm_line_coding_t *lc);


/* Functional descriptor parsing. */
bh_usb_desc_status_t bh_usb_cdc_acm_parse_functional_desc(
    const uint8_t *buf, size_t len, uint8_t *out_type, uint8_t *out_subtype,
    uint8_t **out_payload, size_t *out_payload_len);

/* Control request setup builders. */
bh_usb_cdc_acm_status_t bh_usb_cdc_acm_make_set_line_coding_setup(
    uint8_t interface_number, bh_usb_setup_packet_t *out);
bh_usb_cdc_acm_status_t bh_usb_cdc_acm_make_get_line_coding_setup(
    uint8_t interface_number, bh_usb_setup_packet_t *out);
bh_usb_cdc_acm_status_t bh_usb_cdc_acm_make_set_control_line_state_setup(
    uint8_t interface_number, uint16_t control_line_state, bh_usb_setup_packet_t *out);
bh_usb_cdc_acm_status_t bh_usb_cdc_acm_make_send_break_setup(
    uint8_t interface_number, uint16_t duration_ms, bh_usb_setup_packet_t *out);

/* Endpoint validation. */
bh_usb_cdc_acm_status_t bh_usb_cdc_acm_validate_bulk_endpoint(
    const bh_usb_endpoint_desc_t *ep);
bh_usb_cdc_acm_status_t bh_usb_cdc_acm_validate_interrupt_endpoint(
    const bh_usb_endpoint_desc_t *ep);

/* Serial state notification parsing. */
bh_usb_cdc_acm_status_t bh_usb_cdc_acm_parse_serial_state_notification(
    const uint8_t *data, size_t len, uint8_t interface_number,
    uint16_t *out_state);

/* Interface discovery. */
bh_usb_cdc_acm_status_t bh_usb_cdc_acm_find_interface(
    const uint8_t *config_buf, size_t len,
    uint8_t *out_control_iface, uint8_t *out_data_iface,
    bh_usb_endpoint_desc_t *out_bulk_in,
    bh_usb_endpoint_desc_t *out_bulk_out,
    bh_usb_endpoint_desc_t *out_interrupt_in);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_DRIVER_USB_CDC_ACM_H */
