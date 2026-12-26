// SPDX-License-Identifier: MIT
/* HID collections, nesting, PUSH/POP and multiple report layouts. */
#include <assert.h>
#include <stdio.h>
#include "hid_report.h"
#include "hid_test_fixtures.h"

static void test_nested_collections(void)
{
    hid_report_desc_t desc;
    assert(hid_report_parse(hid_desc_boot_mouse.data,
                            hid_desc_boot_mouse.len, &desc) == HID_OK);
    assert(desc.collection_count == 2u);
    assert(desc.max_collection_depth == 2u);
    assert(desc.collections[0].depth == 1u);
    assert(desc.collections[0].type == 0x01u);
    assert(desc.collections[0].usage_page == HID_USAGE_PAGE_GENERIC_DESKTOP);
    assert(desc.collections[0].usage == HID_USAGE_GD_MOUSE);
    assert(desc.collections[1].depth == 2u);
    assert(desc.collections[1].type == 0x00u);
    assert(desc.collections[1].usage == HID_USAGE_GD_POINTER);
}

static void test_collection_errors(void)
{
    hid_report_desc_t desc;
    assert(hid_report_parse(hid_desc_excessive_nesting.data,
                            hid_desc_excessive_nesting.len, &desc) == HID_ERR_NESTING);
    assert(hid_report_parse(hid_desc_collection_underflow.data,
                            hid_desc_collection_underflow.len, &desc) == HID_ERR_COLLECTION_UNDERFLOW);
    assert(hid_report_parse(hid_desc_unknown_main.data,
                            hid_desc_unknown_main.len, &desc) == HID_ERR_UNSUPPORTED);
    assert(hid_report_parse(hid_desc_only_collection.data,
                            hid_desc_only_collection.len, &desc) == HID_ERR_BAD_DESCRIPTOR);
}

static void test_global_push_pop(void)
{
    hid_report_desc_t desc;
    assert(hid_report_parse(hid_desc_gamepad.data, hid_desc_gamepad.len,
                            &desc) == HID_OK);
    /* After POP, report size/count must be restored to 4 bits / 1. */
    const hid_field_t *pad = &desc.fields[4];
    assert(pad->size_bits == 4u && pad->count == 1u);
    assert(pad->bit_offset == 36u);
    uint16_t bits = 0u;
    assert(hid_report_layout(&desc, HID_FIELD_INPUT, 0u, &bits, NULL) == HID_OK);
    assert(bits == 40u);

    assert(hid_report_parse(hid_desc_global_underflow.data,
                            hid_desc_global_underflow.len, &desc) == HID_ERR_GLOBAL_STACK);
    assert(hid_report_parse(hid_desc_global_overflow.data,
                            hid_desc_global_overflow.len, &desc) == HID_ERR_GLOBAL_STACK);
    assert(hid_report_parse(hid_desc_unbalanced_push.data,
                            hid_desc_unbalanced_push.len, &desc) == HID_ERR_GLOBAL_STACK);
}

static void test_composite_and_consumer_layouts(void)
{
    hid_report_desc_t desc;
    assert(hid_report_parse(hid_desc_composite.data, hid_desc_composite.len,
                            &desc) == HID_OK);
    assert(desc.uses_report_ids);
    assert(desc.report_id_count == 3u);
    uint16_t bits1 = 0u;
    uint16_t bits2 = 0u;
    uint8_t fields1 = 0u;
    uint8_t fields2 = 0u;
    assert(hid_report_layout(&desc, HID_FIELD_INPUT, 1u, &bits1, &fields1) == HID_OK);
    assert(hid_report_layout(&desc, HID_FIELD_INPUT, 2u, &bits2, &fields2) == HID_OK);
    assert(bits1 == 56u && fields1 == 2u);
    assert(bits2 == 32u && fields2 == 3u);
    assert(hid_report_layout(&desc, HID_FIELD_INPUT, 9u, &bits1, NULL) == HID_ERR_BAD_REPORT_ID);

    /* Keyboard-only fields and mouse-only fields stay separated by report ID. */
    hid_decoded_value_t values[16];
    size_t count = 0u;
    uint8_t kbd_report[8] = { 0x01, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00 };
    assert(hid_report_decode_values(&desc, HID_FIELD_INPUT, kbd_report,
                                    sizeof(kbd_report), values, 8u, &count) == HID_ERR_NO_SPACE);
    assert(count == 14u); /* 8 modifier bits + 6 key slots */
    assert(hid_report_decode_values(&desc, HID_FIELD_INPUT, kbd_report,
                                    sizeof(kbd_report), values, 16u, &count) == HID_OK);
    assert(count == 14u);
    assert(values[0].usage_page == HID_USAGE_PAGE_KEYBOARD && values[0].usage == 0xE0u);
    assert(values[2].value == 0 && values[6].value == 0);
    assert(values[8].is_array && values[8].usage == 0u);
    assert(values[9].is_array && values[9].usage == HID_USAGE_KEY_A);
}

static void test_consumer_descriptor(void)
{
    hid_report_desc_t desc;
    assert(hid_report_parse(hid_desc_consumer.data, hid_desc_consumer.len,
                            &desc) == HID_OK);
    assert(desc.collection_count == 1u);
    assert(desc.collections[0].usage_page == HID_USAGE_PAGE_CONSUMER);
    assert(desc.field_count == 2u);
    uint16_t bits = 0u;
    uint8_t fields = 0u;
    assert(hid_report_layout(&desc, HID_FIELD_INPUT, 0u, &bits, &fields) == HID_OK);
    assert(bits == 8u && fields == 2u);
    const hid_field_t *f = &desc.fields[0];
    assert(f->count == 2u && f->size_bits == 1u);
    uint32_t full = 0u;
    assert(hid_field_usage_at(f, 0u, &full) &&
           full == hid_usage_make(HID_USAGE_PAGE_CONSUMER, HID_USAGE_CONSUMER_MUTE));
    assert(hid_field_usage_at(f, 1u, &full) &&
           full == hid_usage_make(HID_USAGE_PAGE_CONSUMER, HID_USAGE_CONSUMER_VOL_UP));
}

int main(void)
{
    test_nested_collections();
    test_collection_errors();
    test_global_push_pop();
    test_composite_and_consumer_layouts();
    test_consumer_descriptor();
    printf("PASS: test_hid_collections\n");
    return 0;
}
