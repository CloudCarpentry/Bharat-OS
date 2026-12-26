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

static bh_usb_desc_status_t validate_fixed_descriptor(const uint8_t *buf, size_t len,
                                                      uint8_t expected_type,
                                                      uint8_t expected_length)
{
    if (buf == NULL) {
        return BH_USB_DESC_ERR_INVALID_ARGUMENT;
    }
    if (len < BH_USB_DESC_HEADER_SIZE) {
        return BH_USB_DESC_ERR_TRUNCATED;
    }
    if (buf[0] == 0u) {
        return BH_USB_DESC_ERR_ZERO_LENGTH;
    }
    if (buf[0] < BH_USB_DESC_HEADER_SIZE) {
        return BH_USB_DESC_ERR_INVALID_LENGTH;
    }
    if ((size_t)buf[0] > len) {
        return BH_USB_DESC_ERR_TRUNCATED;
    }
    if (buf[1] != expected_type) {
        return BH_USB_DESC_ERR_INVALID_TYPE;
    }
    if (buf[0] != expected_length) {
        return BH_USB_DESC_ERR_INVALID_LENGTH;
    }
    return BH_USB_DESC_OK;
}

bh_usb_desc_status_t bh_usb_parse_device_desc(const uint8_t *buf, size_t len,
                                              bh_usb_device_desc_t *out)
{
    bh_usb_desc_status_t status;
    bh_usb_device_desc_t dev;

    if (out == NULL) {
        return BH_USB_DESC_ERR_INVALID_ARGUMENT;
    }
    status = validate_fixed_descriptor(buf, len, BH_USB_DESC_TYPE_DEVICE,
                                       BH_USB_DESC_DEVICE_SIZE);
    if (status != BH_USB_DESC_OK) {
        return status;
    }

    dev.bLength = buf[0];
    dev.bDescriptorType = buf[1];
    dev.bcdUSB = bh_usb_desc_read_le16(buf + 2);
    dev.bDeviceClass = buf[4];
    dev.bDeviceSubClass = buf[5];
    dev.bDeviceProtocol = buf[6];
    dev.bMaxPacketSize0 = buf[7];
    dev.idVendor = bh_usb_desc_read_le16(buf + 8);
    dev.idProduct = bh_usb_desc_read_le16(buf + 10);
    dev.bcdDevice = bh_usb_desc_read_le16(buf + 12);
    dev.iManufacturer = buf[14];
    dev.iProduct = buf[15];
    dev.iSerialNumber = buf[16];
    dev.bNumConfigurations = buf[17];

    /* USB 2.0 baseline: accept BCD 1.00 through 2.xx, reject 0 and 3.xx+. */
    if (dev.bcdUSB < BH_USB_BCD_MIN_SUPPORTED ||
        dev.bcdUSB > BH_USB_BCD_MAX_SUPPORTED) {
        return BH_USB_DESC_ERR_UNSUPPORTED;
    }

    /* USB 2.0 Table 9-8: endpoint 0 packet sizes are 8, 16, 32 or 64. */
    if (dev.bMaxPacketSize0 != 8u && dev.bMaxPacketSize0 != 16u &&
        dev.bMaxPacketSize0 != 32u && dev.bMaxPacketSize0 != 64u) {
        return BH_USB_DESC_ERR_INVALID_FIELD;
    }

    if (dev.bNumConfigurations == 0u) {
        return BH_USB_DESC_ERR_INVALID_FIELD;
    }
    if (dev.bNumConfigurations > BH_USB_DESC_MAX_CONFIGURATIONS) {
        return BH_USB_DESC_ERR_LIMIT_EXCEEDED;
    }

    *out = dev;
    return BH_USB_DESC_OK;
}

bh_usb_desc_status_t bh_usb_parse_config_desc(const uint8_t *buf, size_t len,
                                              bh_usb_config_desc_t *out)
{
    bh_usb_desc_status_t status;
    bh_usb_config_desc_t cfg;

    if (out == NULL) {
        return BH_USB_DESC_ERR_INVALID_ARGUMENT;
    }
    status = validate_fixed_descriptor(buf, len, BH_USB_DESC_TYPE_CONFIGURATION,
                                       BH_USB_DESC_CONFIGURATION_SIZE);
    if (status != BH_USB_DESC_OK) {
        return status;
    }

    cfg.bLength = buf[0];
    cfg.bDescriptorType = buf[1];
    cfg.wTotalLength = bh_usb_desc_read_le16(buf + 2);
    cfg.bNumInterfaces = buf[4];
    cfg.bConfigurationValue = buf[5];
    cfg.iConfiguration = buf[6];
    cfg.bmAttributes = buf[7];
    cfg.bMaxPower = buf[8];
    cfg.is_self_powered = (cfg.bmAttributes & 0x40u) != 0u;
    cfg.supports_remote_wakeup = (cfg.bmAttributes & 0x20u) != 0u;

    /* USB 2.0 9.6.3: wTotalLength includes the 9-byte header itself. */
    if (cfg.wTotalLength < BH_USB_DESC_CONFIGURATION_SIZE) {
        return BH_USB_DESC_ERR_INVALID_TOTAL_LENGTH;
    }
    if (cfg.wTotalLength > BH_USB_DESC_MAX_CONFIGURATION_BYTES) {
        return BH_USB_DESC_ERR_LIMIT_EXCEEDED;
    }
    if (cfg.bNumInterfaces == 0u) {
        return BH_USB_DESC_ERR_INVALID_FIELD;
    }
    if (cfg.bNumInterfaces > BH_USB_DESC_MAX_INTERFACES) {
        return BH_USB_DESC_ERR_LIMIT_EXCEEDED;
    }
    /* USB 2.0 9.6.3: bConfigurationValue 0 selects the unconfigured state. */
    if (cfg.bConfigurationValue == 0u) {
        return BH_USB_DESC_ERR_INVALID_FIELD;
    }
    /* USB 2.0 Table 9-10: bMaxPower is 2 mA units, maximum 500 mA (250). */
    if (cfg.bMaxPower > 250u) {
        return BH_USB_DESC_ERR_INVALID_FIELD;
    }

    *out = cfg;
    return BH_USB_DESC_OK;
}
