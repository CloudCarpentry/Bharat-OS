// SPDX-License-Identifier: MIT
#include "hid_descriptor.h"

static uint16_t read_le16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | (uint16_t)((uint16_t)p[1] << 8));
}

const char *hid_status_string(hid_status_t status)
{
    switch (status) {
    case HID_OK:
        return "OK";
    case HID_ERR_INVALID_ARG:
        return "INVALID_ARG";
    case HID_ERR_TRUNCATED:
        return "TRUNCATED";
    case HID_ERR_BAD_DESCRIPTOR:
        return "BAD_DESCRIPTOR";
    case HID_ERR_BAD_ITEM:
        return "BAD_ITEM";
    case HID_ERR_UNSUPPORTED:
        return "UNSUPPORTED";
    case HID_ERR_LIMIT:
        return "LIMIT";
    case HID_ERR_NO_SPACE:
        return "NO_SPACE";
    case HID_ERR_BAD_REPORT_ID:
        return "BAD_REPORT_ID";
    case HID_ERR_REPORT_LENGTH:
        return "REPORT_LENGTH";
    case HID_ERR_OVERFLOW:
        return "OVERFLOW";
    case HID_ERR_NESTING:
        return "NESTING";
    case HID_ERR_COLLECTION_UNDERFLOW:
        return "COLLECTION_UNDERFLOW";
    case HID_ERR_GLOBAL_STACK:
        return "GLOBAL_STACK";
    case HID_ERR_CONFLICT:
        return "CONFLICT";
    case HID_ERR_INVALID_USAGE:
        return "INVALID_USAGE";
    case HID_ERR_BAD_STATE:
        return "BAD_STATE";
    }
    return "UNKNOWN";
}

hid_status_t hid_parse_class_descriptor(const uint8_t *buf, size_t len,
                                       hid_class_descriptor_t *out)
{
    if (!buf || !out || len < 9u) {
        return len < 9u ? HID_ERR_TRUNCATED : HID_ERR_INVALID_ARG;
    }
    uint8_t bLength = buf[0];
    uint8_t bDescriptorType = buf[1];
    if (bDescriptorType != HID_DESC_TYPE_HID) {
        return HID_ERR_BAD_DESCRIPTOR;
    }
    if (bLength < 9u || (size_t)bLength > len) {
        return (size_t)bLength > len ? HID_ERR_TRUNCATED : HID_ERR_BAD_DESCRIPTOR;
    }
    uint8_t bNumDescriptors = buf[5];
    if (bNumDescriptors == 0u || bNumDescriptors > HID_MAX_CLASS_SUB_DESCRIPTORS) {
        return bNumDescriptors == 0u ? HID_ERR_BAD_DESCRIPTOR : HID_ERR_LIMIT;
    }
    size_t expected_len = 6u + 3u * (size_t)bNumDescriptors;
    if (expected_len > 255u || (uint8_t)expected_len != bLength) {
        return HID_ERR_BAD_DESCRIPTOR;
    }

    uint16_t bcdHID = read_le16(&buf[2]);
    if (bcdHID < HID_CLASS_BCD_1_00 || bcdHID > HID_CLASS_BCD_1_11) {
        return HID_ERR_UNSUPPORTED;
    }

    hid_class_descriptor_t tmp;
    tmp.bLength = bLength;
    tmp.bDescriptorType = bDescriptorType;
    tmp.bcdHID = bcdHID;
    tmp.bCountryCode = buf[4];
    tmp.bNumDescriptors = bNumDescriptors;
    tmp.report_desc_index = 0xFFu;
    tmp.report_desc_length = 0u;
    tmp.sub_count = 0u;

    for (uint8_t i = 0u; i < bNumDescriptors; i++) {
        size_t off = 6u + 3u * (size_t)i;
        uint8_t type = buf[off];
        uint16_t dlen = read_le16(&buf[off + 1u]);
        if (type == 0u || dlen == 0u) {
            return HID_ERR_BAD_DESCRIPTOR;
        }
        if (type == HID_DESC_TYPE_REPORT) {
            if (tmp.report_desc_index != 0xFFu) {
                return HID_ERR_CONFLICT;
            }
            tmp.report_desc_index = i;
            tmp.report_desc_length = dlen;
        } else if (type != HID_DESC_TYPE_PHYSICAL) {
            /* Unknown class-specific subordinate descriptor type. */
            return HID_ERR_UNSUPPORTED;
        }
        tmp.sub[tmp.sub_count].type = type;
        tmp.sub[tmp.sub_count].length = dlen;
        tmp.sub_count++;
    }
    if (tmp.report_desc_index == 0xFFu) {
        return HID_ERR_BAD_DESCRIPTOR;
    }

    *out = tmp;
    return HID_OK;
}
