// SPDX-License-Identifier: MIT
#include "usb_descriptor.h"

const char *bh_usb_desc_status_string(bh_usb_desc_status_t status)
{
    switch (status) {
    case BH_USB_DESC_OK:
        return "ok";
    case BH_USB_DESC_END:
        return "end";
    case BH_USB_DESC_ERR_INVALID_ARGUMENT:
        return "invalid argument";
    case BH_USB_DESC_ERR_TRUNCATED:
        return "truncated descriptor";
    case BH_USB_DESC_ERR_ZERO_LENGTH:
        return "zero-length descriptor";
    case BH_USB_DESC_ERR_INVALID_LENGTH:
        return "invalid descriptor length";
    case BH_USB_DESC_ERR_INVALID_TYPE:
        return "invalid descriptor type";
    case BH_USB_DESC_ERR_INVALID_FIELD:
        return "invalid field value";
    case BH_USB_DESC_ERR_INVALID_TOTAL_LENGTH:
        return "invalid configuration total length";
    case BH_USB_DESC_ERR_INVALID_CONFIGURATION:
        return "invalid configuration structure";
    case BH_USB_DESC_ERR_INVALID_STRING:
        return "invalid string descriptor";
    case BH_USB_DESC_ERR_UNSUPPORTED:
        return "unsupported USB version or feature";
    case BH_USB_DESC_ERR_LIMIT_EXCEEDED:
        return "descriptor limit exceeded";
    case BH_USB_DESC_ERR_DUPLICATE:
        return "duplicate descriptor entry";
    case BH_USB_DESC_ERR_NO_SPACE:
        return "output buffer too small";
    case BH_USB_DESC_ERR_OVERFLOW:
        return "integer overflow";
    case BH_USB_DESC_ERR_NOT_FOUND:
        return "not found";
    default:
        return "unknown status";
    }
}

bh_usb_desc_kind_t bh_usb_descriptor_kind(uint8_t bDescriptorType)
{
    /* USB 2.0 Table 9-5: types 0x01..0x0F are standard descriptors. */
    if (bDescriptorType >= 0x01u && bDescriptorType <= 0x0Fu) {
        return BH_USB_DESC_KIND_STANDARD;
    }
    /* Class specifications use the 0x20..0x3F range (HID, hub, audio...). */
    if (bDescriptorType >= 0x20u && bDescriptorType <= 0x3Fu) {
        return BH_USB_DESC_KIND_CLASS_SPECIFIC;
    }
    /* Vendor-specific descriptors use 0x80..0xFF. */
    if (bDescriptorType >= 0x80u) {
        return BH_USB_DESC_KIND_VENDOR_SPECIFIC;
    }
    return BH_USB_DESC_KIND_UNKNOWN;
}

bh_usb_desc_status_t bh_usb_parse_descriptor_header(const uint8_t *buf, size_t len,
                                                    bh_usb_descriptor_view_t *out)
{
    uint8_t bLength;

    if (buf == NULL || out == NULL) {
        return BH_USB_DESC_ERR_INVALID_ARGUMENT;
    }
    if (len < BH_USB_DESC_HEADER_SIZE) {
        return BH_USB_DESC_ERR_TRUNCATED;
    }

    bLength = buf[0];
    if (bLength == 0u) {
        return BH_USB_DESC_ERR_ZERO_LENGTH;
    }
    if (bLength < BH_USB_DESC_HEADER_SIZE) {
        return BH_USB_DESC_ERR_INVALID_LENGTH;
    }
    if ((size_t)bLength > len) {
        return BH_USB_DESC_ERR_TRUNCATED;
    }

    out->raw = buf;
    out->raw_length = (size_t)bLength;
    out->payload = buf + BH_USB_DESC_HEADER_SIZE;
    out->payload_length = (size_t)bLength - BH_USB_DESC_HEADER_SIZE;
    out->bLength = bLength;
    out->bDescriptorType = buf[1];
    return BH_USB_DESC_OK;
}
