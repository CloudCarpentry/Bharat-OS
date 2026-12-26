// SPDX-License-Identifier: MIT
/* HID class descriptor, report descriptor basics, usages and bitfields. */
#include <assert.h>
#include <stdio.h>
#include "hid_bitfield.h"
#include "hid_descriptor.h"
#include "hid_report.h"
#include "hid_test_fixtures.h"

static void test_class_descriptor_valid(void)
{
    hid_class_descriptor_t cd;
    assert(hid_parse_class_descriptor(hid_class_valid.data,
                                      hid_class_valid.len, &cd) == HID_OK);
    assert(cd.bLength == 9u);
    assert(cd.bDescriptorType == HID_DESC_TYPE_HID);
    assert(cd.bcdHID == HID_CLASS_BCD_1_11);
    assert(cd.bNumDescriptors == 1u);
    assert(cd.report_desc_index == 0u);
    assert(cd.report_desc_length == 0x0040u);
    assert(cd.sub_count == 1u);
    assert(cd.sub[0].type == HID_DESC_TYPE_REPORT);

    assert(hid_parse_class_descriptor(hid_class_valid_two_sub.data,
                                      hid_class_valid_two_sub.len, &cd) == HID_OK);
    assert(cd.bcdHID == HID_CLASS_BCD_1_10);
    assert(cd.bNumDescriptors == 2u);
    assert(cd.report_desc_index == 0u);
    assert(cd.report_desc_length == 0x0020u);
    assert(cd.sub_count == 2u);
    assert(cd.sub[1].type == HID_DESC_TYPE_PHYSICAL);
    assert(cd.sub[1].length == 0x0010u);
}

static void test_class_descriptor_negative(void)
{
    hid_class_descriptor_t cd;
    assert(hid_parse_class_descriptor(hid_class_wrong_type.data,
                                      hid_class_wrong_type.len, &cd) == HID_ERR_BAD_DESCRIPTOR);
    assert(hid_parse_class_descriptor(hid_class_truncated.data,
                                      hid_class_truncated.len, &cd) != HID_OK);
    assert(hid_parse_class_descriptor(hid_class_zero_subordinates.data,
                                      hid_class_zero_subordinates.len, &cd) != HID_OK);
    assert(hid_parse_class_descriptor(hid_class_length_mismatch.data,
                                      hid_class_length_mismatch.len, &cd) == HID_ERR_BAD_DESCRIPTOR);
    assert(hid_parse_class_descriptor(hid_class_unsupported_version.data,
                                      hid_class_unsupported_version.len, &cd) == HID_ERR_UNSUPPORTED);
    assert(hid_parse_class_descriptor(hid_class_duplicate_report.data,
                                      hid_class_duplicate_report.len, &cd) == HID_ERR_CONFLICT);
    assert(hid_parse_class_descriptor(hid_class_unknown_subordinate.data,
                                      hid_class_unknown_subordinate.len, &cd) == HID_ERR_UNSUPPORTED);
    assert(hid_parse_class_descriptor(hid_class_no_report.data,
                                      hid_class_no_report.len, &cd) == HID_ERR_BAD_DESCRIPTOR);
    assert(hid_parse_class_descriptor(hid_class_zero_sub_length.data,
                                      hid_class_zero_sub_length.len, &cd) == HID_ERR_BAD_DESCRIPTOR);
    assert(hid_parse_class_descriptor(NULL, 9u, &cd) == HID_ERR_INVALID_ARG);
    assert(hid_parse_class_descriptor(hid_class_valid.data, 9u, NULL) == HID_ERR_INVALID_ARG);
    assert(hid_parse_class_descriptor(hid_class_valid.data, 9u, &cd) == HID_OK);
    assert(hid_status_string(HID_ERR_NESTING) != NULL);
}

static void test_bitfields(void)
{
    uint8_t buf[4] = { 0u, 0u, 0u, 0u };
    hid_test_pack_bits(buf, sizeof(buf), 0u, 3u, 0x06u); /* -2 */
    hid_test_pack_bits(buf, sizeof(buf), 3u, 3u, 0x03u); /*  3 */
    hid_test_pack_bits(buf, sizeof(buf), 6u, 3u, 0x04u); /* -4 */
    hid_test_pack_bits(buf, sizeof(buf), 9u, 3u, 0x01u); /*  1 */

    uint32_t u = 0u;
    int32_t s = 0;
    assert(hid_bits_extract(buf, sizeof(buf), 0u, 3u, &u) == HID_BIT_OK);
    assert(u == 6u);
    assert(hid_bits_extract_signed(buf, sizeof(buf), 0u, 3u, &s) == HID_BIT_OK);
    assert(s == -2);
    assert(hid_bits_extract_signed(buf, sizeof(buf), 3u, 3u, &s) == HID_BIT_OK);
    assert(s == 3);
    assert(hid_bits_extract_signed(buf, sizeof(buf), 6u, 3u, &s) == HID_BIT_OK);
    assert(s == -4);
    assert(hid_bits_extract_signed(buf, sizeof(buf), 9u, 3u, &s) == HID_BIT_OK);
    assert(s == 1);

    assert(hid_bits_extract(buf, sizeof(buf), 0u, 0u, &u) == HID_BIT_ERR_BAD_WIDTH);
    assert(hid_bits_extract(buf, sizeof(buf), 0u, 33u, &u) == HID_BIT_ERR_BAD_WIDTH);
    assert(hid_bits_extract(buf, sizeof(buf), 30u, 4u, &u) == HID_BIT_ERR_BOUNDS);
    assert(hid_bits_extract(buf, sizeof(buf), 40u, 1u, &u) == HID_BIT_ERR_BOUNDS);
    assert(hid_bits_extract(NULL, sizeof(buf), 0u, 1u, &u) == HID_BIT_ERR_INVALID_ARG);
    assert(hid_bits_extract(buf, sizeof(buf), 0u, 1u, NULL) == HID_BIT_ERR_INVALID_ARG);

    /* Signed 32-bit extraction has no shift-by-32 UB. */
    uint8_t full[4] = { 0x00, 0x00, 0x00, 0x80 };
    assert(hid_bits_extract_signed(full, sizeof(full), 0u, 32u, &s) == HID_BIT_OK);
    assert(s < 0);

    uint16_t bytes = 0u;
    assert(hid_bits_to_bytes(9u, &bytes) == HID_BIT_OK && bytes == 2u);
    assert(hid_bits_to_bytes(0u, &bytes) == HID_BIT_OK && bytes == 0u);
    uint32_t prod = 0u;
    assert(hid_mul_u32_checked(0xFFFFu, 0xFFFFu, &prod) == HID_BIT_OK);
    assert(hid_mul_u32_checked(0x10000u, 0x10000u, &prod) == HID_BIT_ERR_OVERFLOW);
    assert(!hid_report_length_valid(3u, 4u));
    assert(hid_report_length_valid(4u, 4u));
}

static void test_boot_keyboard_description(void)
{
    hid_report_desc_t desc;
    assert(hid_report_parse(hid_desc_boot_keyboard.data,
                            hid_desc_boot_keyboard.len, &desc) == HID_OK);
    assert(!desc.uses_report_ids);
    assert(desc.report_id_count == 1u);
    assert(desc.report_ids[0].id == 0u);
    assert(desc.field_count == 5u);
    assert(desc.collection_count == 1u);
    assert(desc.max_collection_depth == 1u);
    assert(desc.collections[0].type == 0x01u);
    assert(desc.collections[0].usage_page == HID_USAGE_PAGE_GENERIC_DESKTOP);
    assert(desc.collections[0].usage == HID_USAGE_GD_KEYBOARD);

    uint16_t bits = 0u;
    uint8_t fields = 0u;
    assert(hid_report_layout(&desc, HID_FIELD_INPUT, 0u, &bits, &fields) == HID_OK);
    assert(bits == 64u && fields == 3u);
    assert(hid_report_layout(&desc, HID_FIELD_OUTPUT, 0u, &bits, &fields) == HID_OK);
    assert(bits == 8u && fields == 2u);

    const hid_field_t *mods = &desc.fields[0];
    assert(mods->size_bits == 1u && mods->count == 8u && mods->bit_offset == 0u);
    assert((mods->flags & HID_FIELD_FLAG_VARIABLE) != 0u);
    uint32_t full = 0u;
    assert(hid_field_usage_at(mods, 0u, &full));
    assert(full == hid_usage_make(HID_USAGE_PAGE_KEYBOARD, HID_USAGE_KEY_LEFT_CTRL));
    assert(hid_field_usage_at(mods, 7u, &full));
    assert(full == hid_usage_make(HID_USAGE_PAGE_KEYBOARD, HID_USAGE_KEY_RIGHT_GUI));

    const hid_field_t *pad = &desc.fields[1];
    assert((pad->flags & HID_FIELD_FLAG_CONSTANT) != 0u);
    assert(pad->bit_offset == 8u && pad->size_bits == 8u && pad->count == 1u);

    const hid_field_t *keys = &desc.fields[2];
    assert((keys->flags & HID_FIELD_FLAG_VARIABLE) == 0u);
    assert(keys->bit_offset == 16u && keys->size_bits == 8u && keys->count == 6u);
    assert(keys->logical_min == 0 && keys->logical_max == 101);
    assert(keys->has_usage_range);
    assert(keys->usage_min == hid_usage_make(HID_USAGE_PAGE_KEYBOARD, 0u));
    assert(keys->usage_max == hid_usage_make(HID_USAGE_PAGE_KEYBOARD, 101u));

    const hid_field_t *leds = &desc.fields[3];
    assert(leds->kind == (uint8_t)HID_FIELD_OUTPUT);
    assert(leds->size_bits == 1u && leds->count == 5u);
    uint16_t led_bits = 0u;
    assert(hid_report_layout(&desc, HID_FIELD_OUTPUT, 0u, &led_bits, NULL) == HID_OK);
    assert(led_bits == 8u);

    assert(hid_report_get_id_index(&desc, 0u, &fields) == HID_OK);
    assert(fields == 0u);
    assert(hid_report_get_id_index(&desc, 5u, &fields) == HID_ERR_BAD_REPORT_ID);
}

static void test_report_ids_and_limits(void)
{
    hid_report_desc_t desc;
    assert(hid_report_parse(hid_desc_descriptor_keyboard.data,
                            hid_desc_descriptor_keyboard.len, &desc) == HID_OK);
    assert(desc.uses_report_ids);
    assert(desc.report_id_count == 2u); /* implicit 0 + id 1 */
    assert(desc.report_ids[1].id == 1u && desc.report_ids[1].declared);
    uint16_t bits = 0u;
    assert(hid_report_layout(&desc, HID_FIELD_INPUT, 1u, &bits, NULL) == HID_OK);
    assert(bits == 32u);
    assert(hid_report_layout(&desc, HID_FIELD_INPUT, 0u, &bits, NULL) == HID_OK);
    assert(bits == 0u);

    assert(hid_report_parse(hid_desc_composite.data, hid_desc_composite.len,
                            &desc) == HID_OK);
    assert(desc.uses_report_ids);
    assert(desc.report_id_count == 3u);
    assert(hid_report_layout(&desc, HID_FIELD_INPUT, 1u, &bits, NULL) == HID_OK);
    assert(bits == 56u);
    assert(hid_report_layout(&desc, HID_FIELD_INPUT, 2u, &bits, NULL) == HID_OK);
    assert(bits == 32u);

    /* Report ID table exhaustion (implicit id 0 counts as one of 16). */
    uint8_t many[6u + 32u + 1u];
    size_t p = 0u;
    const uint8_t prefix[] = { 0x05, 0x01, 0x09, 0x02, 0xA1, 0x01 };
    for (size_t i = 0u; i < sizeof(prefix); i++) {
        many[p++] = prefix[i];
    }
    for (uint8_t id = 1u; id <= 16u; id++) {
        many[p++] = 0x85u;
        many[p++] = id;
    }
    many[p++] = 0xC0u;
    assert(hid_report_parse(many, p, &desc) == HID_ERR_LIMIT);
}

static void test_gamepad_and_non_aligned_descriptors(void)
{
    hid_report_desc_t desc;
    assert(hid_report_parse(hid_desc_gamepad.data, hid_desc_gamepad.len,
                            &desc) == HID_OK);
    assert(desc.field_count == 5u);
    uint16_t bits = 0u;
    assert(hid_report_layout(&desc, HID_FIELD_INPUT, 0u, &bits, NULL) == HID_OK);
    /* 12 buttons + 4 padding + 4 hat + 16 axes + 4 padding = 40 bits */
    assert(bits == 40u);
    const hid_field_t *hat = &desc.fields[2];
    assert(hat->bit_offset == 16u && hat->size_bits == 4u && hat->count == 1u);
    assert(hat->logical_min == 0 && hat->logical_max == 7);
    assert(hat->physical_min == 0 && hat->physical_max == 7);
    assert(hat->unit == 0x14u && hat->unit_exponent == 0);
    assert((hat->flags & HID_FIELD_FLAG_NULL_STATE) != 0u);
    const hid_field_t *axis = &desc.fields[3];
    assert(axis->bit_offset == 20u && axis->size_bits == 8u && axis->count == 2u);
    assert(axis->logical_min == -127 && axis->logical_max == 127);
    uint32_t full = 0u;
    assert(hid_field_usage_at(axis, 0u, &full) &&
           full == hid_usage_make(HID_USAGE_PAGE_GENERIC_DESKTOP, HID_USAGE_GD_X));
    assert(hid_field_usage_at(axis, 1u, &full) &&
           full == hid_usage_make(HID_USAGE_PAGE_GENERIC_DESKTOP, HID_USAGE_GD_Y));
    const hid_field_t *last = &desc.fields[4];
    assert(last->bit_offset == 36u && last->size_bits == 4u && last->count == 1u);
    assert((last->flags & HID_FIELD_FLAG_CONSTANT) != 0u);

    assert(hid_report_parse(hid_desc_non_byte_aligned.data,
                            hid_desc_non_byte_aligned.len, &desc) == HID_OK);
    assert(desc.field_count == 2u);
    assert(hid_report_layout(&desc, HID_FIELD_INPUT, 0u, &bits, NULL) == HID_OK);
    assert(bits == 16u);
    const hid_field_t *f = &desc.fields[0];
    assert(f->size_bits == 3u && f->count == 4u && f->bit_offset == 0u);
    assert(f->logical_min == -4 && f->logical_max == 3);
    assert(hid_field_is_signed(f));

    /* Decode signed non-byte-aligned values and constant padding. */
    uint8_t report[2] = { 0u, 0u };
    hid_test_pack_bits(report, sizeof(report), 0u, 3u, 0x06u); /* -2 */
    hid_test_pack_bits(report, sizeof(report), 3u, 3u, 0x03u); /*  3 */
    hid_test_pack_bits(report, sizeof(report), 6u, 3u, 0x04u); /* -4 */
    hid_test_pack_bits(report, sizeof(report), 9u, 3u, 0x01u); /*  1 */
    hid_decoded_value_t values[8];
    size_t count = 0u;
    assert(hid_report_decode_values(&desc, HID_FIELD_INPUT, report,
                                    sizeof(report), values, 8u, &count) == HID_OK);
    assert(count == 5u);
    assert(values[0].value == -2 && values[0].is_signed && !values[0].is_constant);
    assert(values[0].usage_page == HID_USAGE_PAGE_GENERIC_DESKTOP);
    assert(values[0].usage == HID_USAGE_GD_X);
    assert(values[1].value == 3 && values[1].usage == HID_USAGE_GD_Y);
    assert(values[2].value == -4 && values[2].usage == HID_USAGE_GD_Z);
    assert(values[3].value == 1 && values[3].usage == 0x35u);
    assert(values[4].is_constant && values[4].value == 0);

    hid_decoded_value_t small[1];
    assert(hid_report_decode_values(&desc, HID_FIELD_INPUT, report,
                                    sizeof(report), small, 1u, &count) == HID_ERR_NO_SPACE);
    assert(count == 5u);
}

static void test_led_layout_and_build(void)
{
    hid_report_desc_t desc;
    assert(hid_report_parse(hid_desc_boot_keyboard.data,
                            hid_desc_boot_keyboard.len, &desc) == HID_OK);
    hid_keyboard_led_layout_t layout;
    assert(hid_keyboard_parse_led_layout(&desc, &layout) == HID_OK);
    assert(layout.valid);
    assert(layout.report_id == 0u);
    assert(layout.bit_length == 8u && layout.length_bytes == 1u);
    assert(layout.led_count == 5u);
    for (uint8_t i = 0u; i < 5u; i++) {
        assert(layout.bit_offset[i] == (int16_t)i);
    }
    uint8_t out[4];
    uint16_t out_len = 0u;
    assert(hid_keyboard_build_led_report(&desc, 0x07u, out, sizeof(out),
                                         &out_len) == HID_OK);
    assert(out_len == 1u && out[0] == 0x07u);
    assert(hid_keyboard_build_led_report(&desc, 0x07u, out, 0u,
                                         &out_len) == HID_ERR_NO_SPACE);

    assert(hid_report_parse(hid_desc_led_report.data, hid_desc_led_report.len,
                            &desc) == HID_OK);
    assert(hid_keyboard_parse_led_layout(&desc, &layout) == HID_OK);
    assert(layout.valid && layout.report_id == 3u && layout.length_bytes == 1u);
    assert(hid_keyboard_build_led_report(&desc, 0x03u, out, sizeof(out),
                                         &out_len) == HID_OK);
    assert(out_len == 2u && out[0] == 0x03u && out[1] == 0x03u);

    /* A descriptor without LED output has no usable LED layout. */
    assert(hid_report_parse(hid_desc_wheel_mouse.data,
                            hid_desc_wheel_mouse.len, &desc) == HID_OK);
    assert(hid_keyboard_parse_led_layout(&desc, &layout) == HID_OK);
    assert(!layout.valid);
    assert(hid_keyboard_build_led_report(&desc, 0x01u, out, sizeof(out),
                                         &out_len) == HID_ERR_UNSUPPORTED);
}

int main(void)
{
    test_class_descriptor_valid();
    test_class_descriptor_negative();
    test_bitfields();
    test_boot_keyboard_description();
    test_report_ids_and_limits();
    test_gamepad_and_non_aligned_descriptors();
    test_led_layout_and_build();
    printf("PASS: test_hid_descriptor\n");
    return 0;
}
