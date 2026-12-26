// SPDX-License-Identifier: MIT
#ifndef BHARAT_DRIVER_USB_DESCRIPTOR_H
#define BHARAT_DRIVER_USB_DESCRIPTOR_H

/*
 * Portable USB descriptor contracts (USB 2.0, Chapter 9).
 *
 * Baseline specification:
 *   USB 2.0 Specification, Chapter 9 "USB Device Framework":
 *   section 9.5 (descriptor types), 9.6.1 (device descriptor),
 *   9.6.3 (configuration descriptor), 9.6.5 (interface descriptor),
 *   9.6.6 (endpoint descriptor), 9.6.7 (string descriptor), plus the
 *   Interface Association Descriptor ECN (descriptor type 0x0B,
 *   bLength 0x08).
 *
 * Design rules:
 *   - Freestanding C11. Only <stdint.h>, <stddef.h>, <stdbool.h>.
 *   - Input bytes are untrusted. No input byte is ever cast to a packed
 *     structure; fields are decoded explicitly, little-endian first.
 *   - No heap allocation, no global mutable state, no I/O, no hardware
 *     access, no scheduler calls, no floating point.
 *   - Caller provides every output buffer and every storage object.
 *   - All parsing functions are reentrant and thread-safe.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------------- */
/* Status codes (USB descriptor parser)                                      */
/* ------------------------------------------------------------------------- */

typedef enum {
    BH_USB_DESC_OK = 0,
    /* Iterator helper: no more descriptors in the buffer. */
    BH_USB_DESC_END = 1,

    BH_USB_DESC_ERR_INVALID_ARGUMENT = -1,
    BH_USB_DESC_ERR_TRUNCATED = -2,
    BH_USB_DESC_ERR_ZERO_LENGTH = -3,
    BH_USB_DESC_ERR_INVALID_LENGTH = -4,
    BH_USB_DESC_ERR_INVALID_TYPE = -5,
    BH_USB_DESC_ERR_INVALID_FIELD = -6,
    BH_USB_DESC_ERR_INVALID_TOTAL_LENGTH = -7,
    BH_USB_DESC_ERR_INVALID_CONFIGURATION = -8,
    BH_USB_DESC_ERR_INVALID_STRING = -9,
    BH_USB_DESC_ERR_UNSUPPORTED = -10,
    BH_USB_DESC_ERR_LIMIT_EXCEEDED = -11,
    BH_USB_DESC_ERR_DUPLICATE = -12,
    BH_USB_DESC_ERR_NO_SPACE = -13,
    BH_USB_DESC_ERR_OVERFLOW = -14,
    BH_USB_DESC_ERR_NOT_FOUND = -15
} bh_usb_desc_status_t;

/* ------------------------------------------------------------------------- */
/* Standard descriptor types (USB 2.0 Table 9-5, plus IAD ECN)               */
/* ------------------------------------------------------------------------- */

#define BH_USB_DESC_TYPE_DEVICE 0x01u
#define BH_USB_DESC_TYPE_CONFIGURATION 0x02u
#define BH_USB_DESC_TYPE_STRING 0x03u
#define BH_USB_DESC_TYPE_INTERFACE 0x04u
#define BH_USB_DESC_TYPE_ENDPOINT 0x05u
#define BH_USB_DESC_TYPE_DEVICE_QUALIFIER 0x06u
#define BH_USB_DESC_TYPE_OTHER_SPEED_CONFIGURATION 0x07u
#define BH_USB_DESC_TYPE_INTERFACE_POWER 0x08u
#define BH_USB_DESC_TYPE_OTG 0x09u
#define BH_USB_DESC_TYPE_DEBUG 0x0Au
#define BH_USB_DESC_TYPE_INTERFACE_ASSOCIATION 0x0Bu

/* Fixed standard descriptor sizes (USB 2.0 Table 9-4, IAD ECN). */
#define BH_USB_DESC_HEADER_SIZE 2u
#define BH_USB_DESC_DEVICE_SIZE 18u
#define BH_USB_DESC_CONFIGURATION_SIZE 9u
#define BH_USB_DESC_INTERFACE_SIZE 9u
#define BH_USB_DESC_ENDPOINT_SIZE 7u
#define BH_USB_DESC_INTERFACE_ASSOCIATION_SIZE 8u

/* ------------------------------------------------------------------------- */
/* USB version baseline (bcdUSB, BCD 0xMMmm)                                 */
/* ------------------------------------------------------------------------- */

#define BH_USB_BCD_1_0 0x0100u
#define BH_USB_BCD_1_1 0x0110u
#define BH_USB_BCD_2_0 0x0200u
#define BH_USB_BCD_MIN_SUPPORTED 0x0100u
#define BH_USB_BCD_MAX_SUPPORTED 0x02FFu

/* ------------------------------------------------------------------------- */
/* Endpoint attributes (USB 2.0 Table 9-13)                                  */
/* ------------------------------------------------------------------------- */

typedef enum {
    BH_USB_TRANSFER_CONTROL = 0,
    BH_USB_TRANSFER_ISOCHRONOUS = 1,
    BH_USB_TRANSFER_BULK = 2,
    BH_USB_TRANSFER_INTERRUPT = 3
} bh_usb_transfer_type_t;

#define BH_USB_ENDPOINT_DIR_OUT 0x00u
#define BH_USB_ENDPOINT_DIR_IN 0x80u
#define BH_USB_ENDPOINT_NUMBER_MASK 0x0Fu
#define BH_USB_ENDPOINT_ADDRESS_MASK 0x8Fu

#define BH_USB_EP_MAX_PACKET_MASK 0x07FFu
#define BH_USB_EP_MAX_PACKET_LIMIT 1024u
#define BH_USB_EP_MULT_MASK 0x1800u
#define BH_USB_EP_MULT_SHIFT 11u
#define BH_USB_EP_RESERVED_MASK 0xE000u

#define BH_USB_ISO_SYNC_TYPE_MASK 0x0Cu
#define BH_USB_ISO_SYNC_TYPE_SHIFT 2u
#define BH_USB_ISO_USAGE_TYPE_MASK 0x30u
#define BH_USB_ISO_USAGE_TYPE_SHIFT 4u
#define BH_USB_EP_ATTR_RESERVED_MASK 0xC0u

/* ------------------------------------------------------------------------- */
/* USB class codes (USB 2.0 Table 9-7 and class specifications)              */
/* ------------------------------------------------------------------------- */

#define BH_USB_CLASS_INTERFACE_DEFINED 0x00u
#define BH_USB_CLASS_AUDIO 0x01u
#define BH_USB_CLASS_CDC 0x02u
#define BH_USB_CLASS_HID 0x03u
#define BH_USB_CLASS_MASS_STORAGE 0x08u
#define BH_USB_CLASS_HUB 0x09u
#define BH_USB_CLASS_VIDEO 0x0Eu
#define BH_USB_CLASS_VENDOR_SPECIFIC 0xFFu

/* ------------------------------------------------------------------------- */
/* Explicit resource limits (documented in README.md)                        */
/*                                                                           */
/* Every limit can be overridden at compile time, but the parser never       */
/* allocates and always fails closed with BH_USB_DESC_ERR_LIMIT_EXCEEDED.    */
/* ------------------------------------------------------------------------- */

#ifndef BH_USB_DESC_MAX_CONFIGURATION_BYTES
#define BH_USB_DESC_MAX_CONFIGURATION_BYTES 4096u
#endif
#ifndef BH_USB_DESC_MAX_CONFIGURATIONS
#define BH_USB_DESC_MAX_CONFIGURATIONS 8u
#endif
#ifndef BH_USB_DESC_MAX_INTERFACES
#define BH_USB_DESC_MAX_INTERFACES 32u
#endif
#ifndef BH_USB_DESC_MAX_ALT_SETTINGS
#define BH_USB_DESC_MAX_ALT_SETTINGS 8u
#endif
#ifndef BH_USB_DESC_MAX_ENDPOINTS_PER_SETTING
#define BH_USB_DESC_MAX_ENDPOINTS_PER_SETTING 16u
#endif
#ifndef BH_USB_DESC_MAX_INTERFACE_ASSOCIATIONS
#define BH_USB_DESC_MAX_INTERFACE_ASSOCIATIONS 8u
#endif
#ifndef BH_USB_DESC_MAX_DESCRIPTORS_PER_CONFIGURATION
#define BH_USB_DESC_MAX_DESCRIPTORS_PER_CONFIGURATION 128u
#endif
#ifndef BH_USB_DESC_MAX_STRING_BYTES
#define BH_USB_DESC_MAX_STRING_BYTES 255u
#endif

/* A 255-byte string descriptor holds at most (255 - 2) / 2 code units. */
#define BH_USB_DESC_MAX_STRING_UNITS 126u
/* Worst case UTF-8 expansion of 126 BMP code units is 378 bytes. */
#define BH_USB_DESC_MAX_STRING_UTF8_BYTES 512u

/* ------------------------------------------------------------------------- */
/* Explicit little-endian decoding helpers (safe for unaligned pointers)     */
/* Caller must guarantee 2 bytes are readable.                               */
/* ------------------------------------------------------------------------- */

static inline uint16_t bh_usb_desc_read_le16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | (uint16_t)((uint16_t)p[1] << 8));
}

/* ------------------------------------------------------------------------- */
/* Descriptor views and kinds                                                */
/* ------------------------------------------------------------------------- */

typedef enum {
    BH_USB_DESC_KIND_STANDARD = 0,
    BH_USB_DESC_KIND_CLASS_SPECIFIC,
    BH_USB_DESC_KIND_VENDOR_SPECIFIC,
    BH_USB_DESC_KIND_UNKNOWN
} bh_usb_desc_kind_t;

/*
 * Bounded view of one descriptor inside a caller-owned buffer.
 * `raw` points at bLength and stays valid while the caller's buffer is valid.
 * `payload` points after the two-byte header; `payload_length == bLength - 2`.
 */
typedef struct {
    const uint8_t *raw;
    size_t raw_length;
    const uint8_t *payload;
    size_t payload_length;
    uint8_t bLength;
    uint8_t bDescriptorType;
} bh_usb_descriptor_view_t;

/* ------------------------------------------------------------------------- */
/* Decoded descriptors (host-endian plain structs, never packed)             */
/* ------------------------------------------------------------------------- */

typedef struct {
    uint8_t bLength;
    uint8_t bDescriptorType;
    uint16_t bcdUSB;
    uint8_t bDeviceClass;
    uint8_t bDeviceSubClass;
    uint8_t bDeviceProtocol;
    uint8_t bMaxPacketSize0;
    uint16_t idVendor;
    uint16_t idProduct;
    uint16_t bcdDevice;
    uint8_t iManufacturer;
    uint8_t iProduct;
    uint8_t iSerialNumber;
    uint8_t bNumConfigurations;
} bh_usb_device_desc_t;

typedef struct {
    uint8_t bLength;
    uint8_t bDescriptorType;
    uint16_t wTotalLength;
    uint8_t bNumInterfaces;
    uint8_t bConfigurationValue;
    uint8_t iConfiguration;
    uint8_t bmAttributes;
    uint8_t bMaxPower;
    bool is_self_powered;
    bool supports_remote_wakeup;
} bh_usb_config_desc_t;

typedef struct {
    uint8_t bLength;
    uint8_t bDescriptorType;
    uint8_t bInterfaceNumber;
    uint8_t bAlternateSetting;
    uint8_t bNumEndpoints;
    uint8_t bInterfaceClass;
    uint8_t bInterfaceSubClass;
    uint8_t bInterfaceProtocol;
    uint8_t iInterface;
} bh_usb_interface_desc_t;

typedef struct {
    uint8_t bLength;
    uint8_t bDescriptorType;
    uint8_t bEndpointAddress;
    uint8_t bmAttributes;
    uint16_t wMaxPacketSize;
    uint8_t bInterval;
    bool is_in;
    uint8_t endpoint_number;
    bh_usb_transfer_type_t transfer_type;
    uint16_t max_packet_size;
    uint8_t additional_transactions;
    uint8_t sync_type;
    uint8_t usage_type;
} bh_usb_endpoint_desc_t;

typedef struct {
    uint8_t bLength;
    uint8_t bDescriptorType;
    uint8_t bFirstInterface;
    uint8_t bInterfaceCount;
    uint8_t bFunctionClass;
    uint8_t bFunctionSubClass;
    uint8_t bFunctionProtocol;
    uint8_t iFunction;
} bh_usb_interface_association_desc_t;

typedef struct {
    uint8_t bLength;
    uint8_t bDescriptorType;
    const uint8_t *utf16le;
    size_t utf16_units;
} bh_usb_string_desc_t;

typedef struct {
    uint16_t wTotalLength;
    uint8_t declared_interfaces;
    uint8_t distinct_interfaces;
    uint8_t interface_descriptors;
    uint8_t endpoints;
    uint8_t interface_associations;
    uint8_t unknown_descriptors;
    uint8_t total_descriptors;
} bh_usb_config_summary_t;

/* ------------------------------------------------------------------------- */
/* Descriptor parsing and validation                                         */
/* ------------------------------------------------------------------------- */

const char *bh_usb_desc_status_string(bh_usb_desc_status_t status);

bh_usb_desc_kind_t bh_usb_descriptor_kind(uint8_t bDescriptorType);

/*
 * Parse and bounds-check a generic descriptor header at the start of `buf`.
 * Accepts standard, class-specific, vendor-specific and unknown types.
 * Rejects zero-length, one-byte, and truncated descriptors.
 */
bh_usb_desc_status_t bh_usb_parse_descriptor_header(const uint8_t *buf, size_t len,
                                                    bh_usb_descriptor_view_t *out);

/* Standard device descriptor: bLength 18, bDescriptorType 1. */
bh_usb_desc_status_t bh_usb_parse_device_desc(const uint8_t *buf, size_t len,
                                              bh_usb_device_desc_t *out);

/*
 * Standard configuration descriptor: bLength 9, bDescriptorType 2.
 * Validates wTotalLength range, interface count limit, bConfigurationValue
 * and bMaxPower. Full bundle validation is bh_usb_validate_configuration().
 */
bh_usb_desc_status_t bh_usb_parse_config_desc(const uint8_t *buf, size_t len,
                                              bh_usb_config_desc_t *out);

/* Standard interface descriptor: bLength 9, bDescriptorType 4. */
bh_usb_desc_status_t bh_usb_parse_interface_desc(const uint8_t *buf, size_t len,
                                                 bh_usb_interface_desc_t *out);

/* Standard endpoint descriptor: bLength 7, bDescriptorType 5. */
bh_usb_desc_status_t bh_usb_parse_endpoint_desc(const uint8_t *buf, size_t len,
                                                bh_usb_endpoint_desc_t *out);

/* Interface association descriptor: bLength 8, bDescriptorType 0x0B. */
bh_usb_desc_status_t bh_usb_parse_iad_desc(const uint8_t *buf, size_t len,
                                           bh_usb_interface_association_desc_t *out);

/* ------------------------------------------------------------------------- */
/* String descriptor API (implemented in usb_string.c)                       */
/* ------------------------------------------------------------------------- */

/*
 * Parse and validate a string descriptor header and its UTF-16LE payload.
 * Rejects odd lengths, lone surrogates, embedded U+0000 and truncated input.
 */
bh_usb_desc_status_t bh_usb_parse_string_desc(const uint8_t *buf, size_t len,
                                              bh_usb_string_desc_t *out);

/*
 * Validate a string descriptor without producing output.
 * On success `out_utf16_units` (optional) receives the code unit count.
 */
bh_usb_desc_status_t bh_usb_string_validate(const uint8_t *buf, size_t len,
                                            size_t *out_utf16_units);

/*
 * Decode a string descriptor to NUL-terminated UTF-8 in caller storage.
 * `out_len` (optional) receives the byte count excluding the terminator.
 * Returns BH_USB_DESC_ERR_NO_SPACE when `out_capacity` is too small.
 */
bh_usb_desc_status_t bh_usb_string_decode_utf8(const uint8_t *buf, size_t len, char *out,
                                               size_t out_capacity, size_t *out_len);

/*
 * Parse a language ID string descriptor (string index 0): bLength >= 4,
 * even, payload is a list of little-endian LANGID values (USB 2.0 9.6.7).
 * If `out_capacity` is too small, returns BH_USB_DESC_ERR_NO_SPACE and still
 * writes the required count to `out_count`.
 */
bh_usb_desc_status_t bh_usb_string_parse_langids(const uint8_t *buf, size_t len,
                                                 uint16_t *out_ids, size_t out_capacity,
                                                 size_t *out_count);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_DRIVER_USB_DESCRIPTOR_H */
