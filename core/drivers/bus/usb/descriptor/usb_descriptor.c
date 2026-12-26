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

bh_usb_desc_status_t bh_usb_parse_interface_desc(const uint8_t *buf, size_t len,
                                                 bh_usb_interface_desc_t *out)
{
    bh_usb_desc_status_t status;
    bh_usb_interface_desc_t intf;

    if (out == NULL) {
        return BH_USB_DESC_ERR_INVALID_ARGUMENT;
    }
    status = validate_fixed_descriptor(buf, len, BH_USB_DESC_TYPE_INTERFACE,
                                       BH_USB_DESC_INTERFACE_SIZE);
    if (status != BH_USB_DESC_OK) {
        return status;
    }

    intf.bLength = buf[0];
    intf.bDescriptorType = buf[1];
    intf.bInterfaceNumber = buf[2];
    intf.bAlternateSetting = buf[3];
    intf.bNumEndpoints = buf[4];
    intf.bInterfaceClass = buf[5];
    intf.bInterfaceSubClass = buf[6];
    intf.bInterfaceProtocol = buf[7];
    intf.iInterface = buf[8];

    if (intf.bNumEndpoints > BH_USB_DESC_MAX_ENDPOINTS_PER_SETTING) {
        return BH_USB_DESC_ERR_LIMIT_EXCEEDED;
    }

    *out = intf;
    return BH_USB_DESC_OK;
}

bh_usb_desc_status_t bh_usb_parse_endpoint_desc(const uint8_t *buf, size_t len,
                                                bh_usb_endpoint_desc_t *out)
{
    bh_usb_desc_status_t status;
    bh_usb_endpoint_desc_t ep;
    uint8_t transfer_type;
    uint16_t max_packet_raw;
    uint16_t base_size;

    if (out == NULL) {
        return BH_USB_DESC_ERR_INVALID_ARGUMENT;
    }
    status = validate_fixed_descriptor(buf, len, BH_USB_DESC_TYPE_ENDPOINT,
                                       BH_USB_DESC_ENDPOINT_SIZE);
    if (status != BH_USB_DESC_OK) {
        return status;
    }

    ep.bLength = buf[0];
    ep.bDescriptorType = buf[1];
    ep.bEndpointAddress = buf[2];
    ep.bmAttributes = buf[3];
    ep.wMaxPacketSize = bh_usb_desc_read_le16(buf + 4);
    ep.bInterval = buf[6];

    /* USB 2.0 Table 9-13: endpoint address bits 6..4 are reserved. */
    if ((ep.bEndpointAddress & 0x70u) != 0u) {
        return BH_USB_DESC_ERR_INVALID_FIELD;
    }
    ep.endpoint_number = ep.bEndpointAddress & BH_USB_ENDPOINT_NUMBER_MASK;
    if (ep.endpoint_number == 0u) {
        /* Endpoint 0 is not described by an endpoint descriptor. */
        return BH_USB_DESC_ERR_INVALID_FIELD;
    }
    ep.is_in = (ep.bEndpointAddress & BH_USB_ENDPOINT_DIR_IN) != 0u;

    if ((ep.bmAttributes & BH_USB_EP_ATTR_RESERVED_MASK) != 0u) {
        return BH_USB_DESC_ERR_INVALID_FIELD;
    }
    transfer_type = (uint8_t)(ep.bmAttributes & 0x03u);
    ep.transfer_type = (bh_usb_transfer_type_t)transfer_type;
    ep.sync_type = 0u;
    ep.usage_type = 0u;

    if (ep.transfer_type == BH_USB_TRANSFER_CONTROL) {
        return BH_USB_DESC_ERR_INVALID_FIELD;
    }
    if (ep.transfer_type == BH_USB_TRANSFER_ISOCHRONOUS) {
        ep.sync_type = (uint8_t)((ep.bmAttributes & BH_USB_ISO_SYNC_TYPE_MASK) >>
                                 BH_USB_ISO_SYNC_TYPE_SHIFT);
        ep.usage_type = (uint8_t)((ep.bmAttributes & BH_USB_ISO_USAGE_TYPE_MASK) >>
                                  BH_USB_ISO_USAGE_TYPE_SHIFT);
        if (ep.sync_type == 0x03u || ep.usage_type == 0x03u) {
            return BH_USB_DESC_ERR_INVALID_FIELD;
        }
    } else if ((ep.bmAttributes & 0x3Cu) != 0u) {
        /* Non-isochronous endpoints must clear sync/usage reserved bits. */
        return BH_USB_DESC_ERR_INVALID_FIELD;
    }

    max_packet_raw = ep.wMaxPacketSize;
    if ((max_packet_raw & BH_USB_EP_RESERVED_MASK) != 0u) {
        return BH_USB_DESC_ERR_INVALID_FIELD;
    }
    ep.additional_transactions = (uint8_t)((max_packet_raw & BH_USB_EP_MULT_MASK) >>
                                           BH_USB_EP_MULT_SHIFT);
    if (ep.additional_transactions == 0x03u) {
        return BH_USB_DESC_ERR_INVALID_FIELD;
    }
    base_size = (uint16_t)(max_packet_raw & BH_USB_EP_MAX_PACKET_MASK);
    if (base_size == 0u || base_size > BH_USB_EP_MAX_PACKET_LIMIT) {
        return BH_USB_DESC_ERR_INVALID_FIELD;
    }
    ep.max_packet_size = base_size;
    if (ep.transfer_type == BH_USB_TRANSFER_BULK) {
        if (ep.additional_transactions != 0u) {
            return BH_USB_DESC_ERR_INVALID_FIELD;
        }
        /* USB 2.0 high-speed bulk wMaxPacketSize maximum is 512. */
        if (ep.max_packet_size > 512u) {
            return BH_USB_DESC_ERR_INVALID_FIELD;
        }
        if (ep.bInterval != 0u) {
            return BH_USB_DESC_ERR_INVALID_FIELD;
        }
    } else if (ep.bInterval == 0u) {
        return BH_USB_DESC_ERR_INVALID_FIELD;
    }

    *out = ep;
    return BH_USB_DESC_OK;
}

bh_usb_desc_status_t bh_usb_parse_iad_desc(const uint8_t *buf, size_t len,
                                           bh_usb_interface_association_desc_t *out)
{
    bh_usb_desc_status_t status;
    bh_usb_interface_association_desc_t iad;
    uint32_t end_interface;

    if (out == NULL) {
        return BH_USB_DESC_ERR_INVALID_ARGUMENT;
    }
    status = validate_fixed_descriptor(buf, len,
                                       BH_USB_DESC_TYPE_INTERFACE_ASSOCIATION,
                                       BH_USB_DESC_INTERFACE_ASSOCIATION_SIZE);
    if (status != BH_USB_DESC_OK) {
        return status;
    }

    iad.bLength = buf[0];
    iad.bDescriptorType = buf[1];
    iad.bFirstInterface = buf[2];
    iad.bInterfaceCount = buf[3];
    iad.bFunctionClass = buf[4];
    iad.bFunctionSubClass = buf[5];
    iad.bFunctionProtocol = buf[6];
    iad.iFunction = buf[7];

    if (iad.bInterfaceCount == 0u) {
        return BH_USB_DESC_ERR_INVALID_FIELD;
    }
    /* Highest interface number covered must stay within 0..255. */
    end_interface = (uint32_t)iad.bFirstInterface + (uint32_t)iad.bInterfaceCount;
    if (end_interface > 256u) {
        return BH_USB_DESC_ERR_INVALID_FIELD;
    }

    *out = iad;
    return BH_USB_DESC_OK;
}
