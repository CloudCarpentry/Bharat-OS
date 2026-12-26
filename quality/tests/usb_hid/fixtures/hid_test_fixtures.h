// SPDX-License-Identifier: MIT
#ifndef BHARAT_DRIVER_USB_HID_TEST_FIXTURES_H
#define BHARAT_DRIVER_USB_HID_TEST_FIXTURES_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    const uint8_t *data;
    size_t len;
} hid_fixture_t;

/* Valid synthetic fixtures. */
extern const hid_fixture_t hid_desc_boot_keyboard;
extern const hid_fixture_t hid_desc_descriptor_keyboard;
extern const hid_fixture_t hid_desc_boot_mouse;
extern const hid_fixture_t hid_desc_wheel_mouse;
extern const hid_fixture_t hid_desc_composite;
extern const hid_fixture_t hid_desc_gamepad;
extern const hid_fixture_t hid_desc_consumer;
extern const hid_fixture_t hid_desc_non_byte_aligned;
extern const hid_fixture_t hid_desc_led_report;

/* Malformed / limited report descriptor fixtures. */
extern const hid_fixture_t hid_desc_empty;
extern const hid_fixture_t hid_desc_truncated;
extern const hid_fixture_t hid_desc_bad_size_zero;
extern const hid_fixture_t hid_desc_bad_size_33;
extern const hid_fixture_t hid_desc_bad_count_zero;
extern const hid_fixture_t hid_desc_unknown_main;
extern const hid_fixture_t hid_desc_unknown_global;
extern const hid_fixture_t hid_desc_unknown_local;
extern const hid_fixture_t hid_desc_long_item;
extern const hid_fixture_t hid_desc_excessive_nesting;
extern const hid_fixture_t hid_desc_collection_underflow;
extern const hid_fixture_t hid_desc_global_underflow;
extern const hid_fixture_t hid_desc_global_overflow;
extern const hid_fixture_t hid_desc_unbalanced_push;
extern const hid_fixture_t hid_desc_report_id_zero;
extern const hid_fixture_t hid_desc_report_id_duplicate;
extern const hid_fixture_t hid_desc_report_count_huge;
extern const hid_fixture_t hid_desc_invalid_usage_range;
extern const hid_fixture_t hid_desc_usage_range_half;
extern const hid_fixture_t hid_desc_usage_range_conflict;
extern const hid_fixture_t hid_desc_oversized_report;
extern const hid_fixture_t hid_desc_mixed_report_id_zero;
extern const hid_fixture_t hid_desc_only_collection;

/* HID class descriptor fixtures. */
extern const hid_fixture_t hid_class_valid;
extern const hid_fixture_t hid_class_valid_two_sub;
extern const hid_fixture_t hid_class_wrong_type;
extern const hid_fixture_t hid_class_truncated;
extern const hid_fixture_t hid_class_zero_subordinates;
extern const hid_fixture_t hid_class_length_mismatch;
extern const hid_fixture_t hid_class_unsupported_version;
extern const hid_fixture_t hid_class_duplicate_report;
extern const hid_fixture_t hid_class_unknown_subordinate;
extern const hid_fixture_t hid_class_no_report;
extern const hid_fixture_t hid_class_zero_sub_length;

/* Deterministic random binary seeds for fuzzing. */
#define HID_FUZZ_SEED_COUNT 8u
extern const hid_fixture_t hid_fuzz_seeds[HID_FUZZ_SEED_COUNT];

/* Minimal report payload fixtures that are malformed. */
extern const hid_fixture_t hid_report_empty;
extern const hid_fixture_t hid_report_truncated_mouse;
extern const hid_fixture_t hid_report_oversized_mouse;

/* Test helper: pack little-endian bits into a caller buffer. */
void hid_test_pack_bits(uint8_t *buf, size_t buf_len, size_t bit_offset,
                        uint8_t width, uint32_t value);

#endif /* BHARAT_DRIVER_USB_HID_TEST_FIXTURES_H */
