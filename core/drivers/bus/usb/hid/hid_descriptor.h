// SPDX-License-Identifier: MIT
#ifndef BHARAT_DRIVER_USB_HID_DESCRIPTOR_H
#define BHARAT_DRIVER_USB_HID_DESCRIPTOR_H

/*
 * Portable USB HID class descriptor parser (HID 1.11 section 6.2.1).
 *
 * Baseline: USB HID Specification 1.11, section 6.2.1 (HID class descriptor)
 * and section 6.2.2 (report descriptor). Freestanding C11, no heap, no global
 * mutable state, no floating point, no unaligned accesses.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    HID_OK = 0,
    HID_ERR_INVALID_ARG = -1,
    HID_ERR_TRUNCATED = -2,
    HID_ERR_BAD_DESCRIPTOR = -3,
    HID_ERR_BAD_ITEM = -4,
    HID_ERR_UNSUPPORTED = -5,
    HID_ERR_LIMIT = -6,
    HID_ERR_NO_SPACE = -7,
    HID_ERR_BAD_REPORT_ID = -8,
    HID_ERR_REPORT_LENGTH = -9,
    HID_ERR_OVERFLOW = -10,
    HID_ERR_NESTING = -11,
    HID_ERR_COLLECTION_UNDERFLOW = -12,
    HID_ERR_GLOBAL_STACK = -13,
    HID_ERR_CONFLICT = -14,
    HID_ERR_INVALID_USAGE = -15,
    HID_ERR_BAD_STATE = -16
} hid_status_t;

#define HID_DESC_TYPE_HID       0x21u
#define HID_DESC_TYPE_REPORT    0x22u
#define HID_DESC_TYPE_PHYSICAL  0x23u

#define HID_CLASS_BCD_1_00      0x0100u
#define HID_CLASS_BCD_1_01      0x0101u
#define HID_CLASS_BCD_1_10      0x0110u
#define HID_CLASS_BCD_1_11      0x0111u

#ifndef HID_MAX_CLASS_SUB_DESCRIPTORS
#define HID_MAX_CLASS_SUB_DESCRIPTORS 4u
#endif

typedef struct {
    uint8_t type;
    uint16_t length;
} hid_sub_descriptor_t;

typedef struct {
    uint8_t bLength;
    uint8_t bDescriptorType;
    uint16_t bcdHID;
    uint8_t bCountryCode;
    uint8_t bNumDescriptors;
    uint8_t report_desc_index;
    uint16_t report_desc_length;
    uint8_t sub_count;
    hid_sub_descriptor_t sub[HID_MAX_CLASS_SUB_DESCRIPTORS];
} hid_class_descriptor_t;

/*
 * Parse and validate one HID class descriptor from untrusted bytes.
 * One report descriptor (type 0x22) is required. Subordinate entries are
 * bounded to HID_MAX_CLASS_SUB_DESCRIPTORS; duplicate report descriptor
 * entries are rejected as conflicting. `out` is written only on success.
 */
hid_status_t hid_parse_class_descriptor(const uint8_t *buf, size_t len,
                                       hid_class_descriptor_t *out);

const char *hid_status_string(hid_status_t status);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_DRIVER_USB_HID_DESCRIPTOR_H */
