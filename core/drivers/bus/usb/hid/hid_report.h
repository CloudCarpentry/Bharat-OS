// SPDX-License-Identifier: MIT
#ifndef BHARAT_DRIVER_USB_HID_REPORT_H
#define BHARAT_DRIVER_USB_HID_REPORT_H

/*
 * Bounded, allocation-free HID report descriptor parser and generic report
 * decoder (USB HID Specification 1.11, section 6.2.2).
 *
 * Supported item subset (documented in README.md):
 *   Main:    Input, Output, Feature, Collection, End Collection
 *   Global:  Usage Page, Logical Minimum/Maximum, Physical Minimum/Maximum,
 *            Unit, Unit Exponent, Report Size, Report ID, Report Count,
 *            PUSH, POP
 *   Local:   Usage, Usage Minimum, Usage Maximum
 * Unsupported main/global/local items and long items are rejected explicitly
 * with HID_ERR_UNSUPPORTED or HID_ERR_BAD_ITEM. This is a bounded subset, not
 * a claim of complete HID conformance.
 */

#include "hid_bitfield.h"
#include "hid_descriptor.h"
#include "hid_events.h"
#include "hid_usage.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Configurable limits (suggested defaults from BH-USB-003 Task 2.9). */
#ifndef HID_MAX_REPORT_DESC_LEN
#define HID_MAX_REPORT_DESC_LEN 1024u
#endif
#ifndef HID_MAX_COLLECTION_DEPTH
#define HID_MAX_COLLECTION_DEPTH 8u
#endif
#ifndef HID_MAX_GLOBAL_STACK
#define HID_MAX_GLOBAL_STACK 8u
#endif
#ifndef HID_MAX_FIELDS
#define HID_MAX_FIELDS 128u
#endif
#ifndef HID_MAX_REPORT_IDS
#define HID_MAX_REPORT_IDS 16u
#endif
#ifndef HID_MAX_REPORT_BYTES
#define HID_MAX_REPORT_BYTES 256u
#endif
#ifndef HID_MAX_FIELD_USAGES
#define HID_MAX_FIELD_USAGES 16u
#endif
#ifndef HID_MAX_COLLECTIONS
#define HID_MAX_COLLECTIONS 32u
#endif
#ifndef HID_MAX_HELD_CONSUMER_USAGES
#define HID_MAX_HELD_CONSUMER_USAGES 8u
#endif

#define HID_MAX_REPORT_BITS ((uint32_t)HID_MAX_REPORT_BYTES * 8u)

#if (HID_MAX_REPORT_DESC_LEN < 64) || (HID_MAX_REPORT_DESC_LEN > 65535)
#error "HID_MAX_REPORT_DESC_LEN must be in 64..65535"
#endif
#if (HID_MAX_COLLECTION_DEPTH < 1) || (HID_MAX_COLLECTION_DEPTH > 32)
#error "HID_MAX_COLLECTION_DEPTH must be in 1..32"
#endif
#if (HID_MAX_GLOBAL_STACK < 1) || (HID_MAX_GLOBAL_STACK > 32)
#error "HID_MAX_GLOBAL_STACK must be in 1..32"
#endif
#if (HID_MAX_FIELDS < 1) || (HID_MAX_FIELDS > 255)
#error "HID_MAX_FIELDS must be in 1..255"
#endif
#if (HID_MAX_REPORT_IDS < 2) || (HID_MAX_REPORT_IDS > 32)
#error "HID_MAX_REPORT_IDS must be in 2..32"
#endif
#if (HID_MAX_REPORT_BYTES < 8) || (HID_MAX_REPORT_BYTES > 1024)
#error "HID_MAX_REPORT_BYTES must be in 8..1024"
#endif
#if (HID_MAX_FIELD_USAGES < 1) || (HID_MAX_FIELD_USAGES > 64)
#error "HID_MAX_FIELD_USAGES must be in 1..64"
#endif
#if (HID_MAX_COLLECTIONS < 2) || (HID_MAX_COLLECTIONS > 128)
#error "HID_MAX_COLLECTIONS must be in 2..128"
#endif

typedef enum {
    HID_FIELD_INPUT = 0,
    HID_FIELD_OUTPUT = 1,
    HID_FIELD_FEATURE = 2
} hid_field_kind_t;

#define HID_FIELD_FLAG_CONSTANT       0x0001u
#define HID_FIELD_FLAG_VARIABLE       0x0002u
#define HID_FIELD_FLAG_RELATIVE       0x0004u
#define HID_FIELD_FLAG_WRAP           0x0008u
#define HID_FIELD_FLAG_NONLINEAR      0x0010u
#define HID_FIELD_FLAG_NO_PREFERRED   0x0020u
#define HID_FIELD_FLAG_NULL_STATE     0x0040u
#define HID_FIELD_FLAG_VOLATILE       0x0080u
#define HID_FIELD_FLAG_BUFFERED_BYTES 0x0100u

typedef struct {
    uint8_t kind;
    uint8_t report_id;
    uint16_t flags;
    uint8_t size_bits;
    uint16_t count;
    uint16_t bit_offset;
    int32_t logical_min;
    int32_t logical_max;
    int32_t physical_min;
    int32_t physical_max;
    uint32_t unit;
    int8_t unit_exponent;
    uint32_t usage_page;
    uint32_t usage_min;
    uint32_t usage_max;
    uint8_t has_usage_range;
    uint8_t usage_count;
    uint32_t usages[HID_MAX_FIELD_USAGES];
} hid_field_t;

typedef struct {
    uint8_t type;
    uint8_t depth;
    uint32_t usage_page;
    uint32_t usage;
} hid_collection_t;

typedef struct {
    uint8_t id;
    bool declared;
    uint16_t bit_length[3];
    uint8_t field_count[3];
} hid_report_id_info_t;

typedef struct {
    bool uses_report_ids;
    uint8_t report_id_count;
    uint8_t field_count;
    uint8_t collection_count;
    uint8_t max_collection_depth;
    hid_report_id_info_t report_ids[HID_MAX_REPORT_IDS];
    hid_collection_t collections[HID_MAX_COLLECTIONS];
    hid_field_t fields[HID_MAX_FIELDS];
} hid_report_desc_t;

typedef struct {
    uint8_t field_index;
    uint16_t instance;
    uint8_t kind;
    uint8_t report_id;
    uint16_t usage_page;
    uint16_t usage;
    int32_t value;
    bool is_signed;
    bool is_array;
    bool is_constant;
} hid_decoded_value_t;

/* Parse a report descriptor into caller-owned storage. */
hid_status_t hid_report_parse(const uint8_t *desc, size_t len,
                              hid_report_desc_t *out);

/* Field helpers. */
bool hid_field_is_signed(const hid_field_t *field);
bool hid_field_usage_at(const hid_field_t *field, uint16_t instance,
                        uint32_t *out_full_usage);

/* Report layout and payload validation. */
hid_status_t hid_report_get_id_index(const hid_report_desc_t *desc,
                                     uint8_t report_id, uint8_t *out_index);
hid_status_t hid_report_layout(const hid_report_desc_t *desc,
                               hid_field_kind_t kind, uint8_t report_id,
                               uint16_t *out_bits, uint8_t *out_fields);
hid_status_t hid_report_payload_info(const hid_report_desc_t *desc,
                                     hid_field_kind_t kind,
                                     const uint8_t *report, size_t report_len,
                                     uint8_t *out_report_id,
                                     const uint8_t **out_payload,
                                     size_t *out_payload_len,
                                     uint16_t *out_bits);

/* Decode all fields of a report into values (validated before writing). */
hid_status_t hid_report_decode_values(const hid_report_desc_t *desc,
                                      hid_field_kind_t kind,
                                      const uint8_t *report, size_t report_len,
                                      hid_decoded_value_t *values,
                                      size_t capacity, size_t *out_count);

/* Generic stateful decoder: buttons, axes, hat, wheel, consumer controls. */
typedef struct {
    bool initialized;
    uint32_t button_mask;
    uint32_t held_consumer[HID_MAX_HELD_CONSUMER_USAGES];
    uint8_t held_consumer_count;
} hid_generic_state_t;

void hid_generic_state_init(hid_generic_state_t *state);
void hid_generic_state_reset(hid_generic_state_t *state);

hid_status_t hid_generic_decode_report(const hid_report_desc_t *desc,
                                       const uint8_t *report, size_t report_len,
                                       hid_generic_state_t *state,
                                       hid_event_t *events, size_t capacity,
                                       size_t *out_count);

/* Keyboard LED output-report layout (usage page LED, usages 1..5). */
#define HID_LED_USAGE_COUNT 5u
typedef struct {
    bool valid;
    uint8_t report_id;
    uint16_t bit_length;
    uint16_t length_bytes;
    uint8_t led_count;
    int16_t bit_offset[HID_LED_USAGE_COUNT];
} hid_keyboard_led_layout_t;

hid_status_t hid_keyboard_parse_led_layout(const hid_report_desc_t *desc,
                                           hid_keyboard_led_layout_t *out_layout);
hid_status_t hid_keyboard_build_led_report(const hid_report_desc_t *desc,
                                           uint8_t led_mask,
                                           uint8_t *out, size_t out_capacity,
                                           uint16_t *out_length);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_DRIVER_USB_HID_REPORT_H */
