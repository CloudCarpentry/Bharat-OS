// SPDX-License-Identifier: MIT
/* Generic report decoding: gamepad, hat, consumer, capacity/atomicity. */
#include <assert.h>
#include <stdio.h>
#include "hid_report.h"
#include "hid_test_fixtures.h"

static void test_gamepad_decode(void)
{
    hid_report_desc_t desc;
    assert(hid_report_parse(hid_desc_gamepad.data, hid_desc_gamepad.len,
                            &desc) == HID_OK);
    /* Build a 5-byte report: buttons 1 and 12, hat=5, X=-10, Y=25. */
    uint8_t report[5] = { 0u, 0u, 0u, 0u, 0u };
    hid_test_pack_bits(report, sizeof(report), 0u, 1u, 1u);
    hid_test_pack_bits(report, sizeof(report), 11u, 1u, 1u);
    hid_test_pack_bits(report, sizeof(report), 16u, 4u, 5u);
    hid_test_pack_bits(report, sizeof(report), 20u, 8u, (uint32_t)(-10 & 0xFF));
    hid_test_pack_bits(report, sizeof(report), 28u, 8u, 25u);

    hid_generic_state_t state;
    hid_generic_state_init(&state);
    hid_event_t events[16];
    size_t count = 0u;
    assert(hid_generic_decode_report(&desc, report, sizeof(report), &state,
                                     events, 16u, &count) == HID_OK);
    assert(count == 5u);
    assert(state.button_mask == (((uint32_t)1u << 0) | ((uint32_t)1u << 11)));
    assert(events[0].type == HID_EVENT_BUTTON_DOWN && events[0].usage == 1u);
    assert(events[1].type == HID_EVENT_BUTTON_DOWN && events[1].usage == 12u);
    assert(events[2].type == HID_EVENT_ABS_AXIS &&
           events[2].usage_page == HID_USAGE_PAGE_GENERIC_DESKTOP &&
           events[2].usage == HID_USAGE_GD_HAT_SWITCH && events[2].value == 5);
    assert(events[3].type == HID_EVENT_ABS_AXIS &&
           events[3].usage == HID_USAGE_GD_X && events[3].value == -10);
    assert(events[4].type == HID_EVENT_ABS_AXIS &&
           events[4].usage == HID_USAGE_GD_Y && events[4].value == 25);

    /* Neutral report with hat null-state value 15 skips the hat event. */
    uint8_t neutral[5] = { 0u, 0u, 0u, 0u, 0u };
    hid_test_pack_bits(neutral, sizeof(neutral), 16u, 4u, 15u);
    count = 0u;
    assert(hid_generic_decode_report(&desc, neutral, sizeof(neutral), &state,
                                     events, 16u, &count) == HID_OK);
    assert(count == 4u); /* button ups (2) + X=0 abs + Y=0 abs */
    assert(state.button_mask == 0u);
    assert(events[0].type == HID_EVENT_BUTTON_UP && events[0].usage == 1u);
    assert(events[1].type == HID_EVENT_BUTTON_UP && events[1].usage == 12u);
    assert(events[2].type == HID_EVENT_ABS_AXIS && events[2].value == 0);
    assert(events[3].type == HID_EVENT_ABS_AXIS && events[3].value == 0);
}

static void test_atomicity_and_capacity(void)
{
    hid_report_desc_t desc;
    assert(hid_report_parse(hid_desc_consumer.data, hid_desc_consumer.len,
                            &desc) == HID_OK);
    hid_generic_state_t state;
    hid_generic_state_init(&state);
    hid_event_t events[4];
    size_t count = 0u;
    uint8_t press_mute[1] = { 0x01 };
    assert(hid_generic_decode_report(&desc, press_mute, 1u, &state,
                                     events, 0u, &count) == HID_ERR_NO_SPACE);
    assert(count == 1u);
    assert(state.button_mask == 0u && state.held_consumer_count == 0u);

    assert(hid_generic_decode_report(&desc, press_mute, 1u, &state,
                                     events, 4u, &count) == HID_OK);
    assert(count == 1u);
    assert(events[0].type == HID_EVENT_CONSUMER);
    assert(events[0].usage_page == HID_USAGE_PAGE_CONSUMER);
    assert(events[0].usage == HID_USAGE_CONSUMER_MUTE);
    assert(events[0].value == 1);

    /* Truncated / oversized reports fail without changing state or events. */
    uint8_t bad[2] = { 0x01, 0x00 };
    assert(hid_generic_decode_report(&desc, bad, 2u, &state,
                                     events, 4u, &count) == HID_ERR_REPORT_LENGTH);
    assert(state.held_consumer_count == 1u);
    uint8_t zero[1] = { 0x00 };
    assert(hid_generic_decode_report(&desc, zero, 0u, &state,
                                     events, 4u, &count) == HID_ERR_TRUNCATED);
    assert(state.held_consumer_count == 1u);

    /* Release mute. */
    assert(hid_generic_decode_report(&desc, zero, 1u, &state,
                                     events, 4u, &count) == HID_OK);
    assert(count == 1u);
    assert(events[0].type == HID_EVENT_CONSUMER && events[0].value == 0);
    assert(state.held_consumer_count == 0u);

    hid_generic_state_reset(&state);
    assert(state.initialized && state.button_mask == 0u &&
           state.held_consumer_count == 0u);
}

static void test_consumer_sequence(void)
{
    hid_report_desc_t desc;
    assert(hid_report_parse(hid_desc_consumer.data, hid_desc_consumer.len,
                            &desc) == HID_OK);
    hid_generic_state_t state;
    hid_generic_state_init(&state);
    hid_event_t events[8];
    size_t count = 0u;
    uint8_t both[1] = { 0x03 };
    assert(hid_generic_decode_report(&desc, both, 1u, &state,
                                     events, 8u, &count) == HID_OK);
    assert(count == 2u);
    assert(events[0].usage == HID_USAGE_CONSUMER_MUTE &&
           events[0].value == 1);
    assert(events[1].usage == HID_USAGE_CONSUMER_VOL_UP &&
           events[1].value == 1);
    uint8_t vol_only[1] = { 0x02 };
    assert(hid_generic_decode_report(&desc, vol_only, 1u, &state,
                                     events, 8u, &count) == HID_OK);
    assert(count == 1u);
    assert(events[0].usage == HID_USAGE_CONSUMER_MUTE && events[0].value == 0);
    assert(state.held_consumer_count == 1u);
}

static void test_wheel_mouse_generic_axes_and_report_id(void)
{
    hid_report_desc_t desc;
    assert(hid_report_parse(hid_desc_composite.data, hid_desc_composite.len,
                            &desc) == HID_OK);
    /* Composite report ID 2: mouse buttons 1, X=7, Y=-1, wheel=0. */
    uint8_t report[5] = { 0x02, 0x01, 0x07, 0xFF, 0x00 };
    hid_generic_state_t state;
    hid_generic_state_init(&state);
    hid_event_t events[8];
    size_t count = 0u;
    assert(hid_generic_decode_report(&desc, report, sizeof(report), &state,
                                     events, 8u, &count) == HID_OK);
    assert(count == 3u);
    assert(events[0].type == HID_EVENT_BUTTON_DOWN && events[0].usage == 1u);
    assert(events[0].report_id == 2u);
    assert(events[1].type == HID_EVENT_REL_MOTION && events[1].usage == HID_USAGE_GD_X &&
           events[1].value == 7);
    assert(events[2].type == HID_EVENT_REL_MOTION && events[2].usage == HID_USAGE_GD_Y &&
           events[2].value == -1);
    /* Unknown report ID rejected without changing state. */
    uint8_t bad[5] = { 0x09, 0x00, 0x00, 0x00, 0x00 };
    assert(hid_generic_decode_report(&desc, bad, sizeof(bad), &state,
                                     events, 8u, &count) == HID_ERR_BAD_REPORT_ID);
    assert(state.button_mask == 1u);
    /* Truncated payload rejected. */
    assert(hid_generic_decode_report(&desc, report, 4u, &state,
                                     events, 8u, &count) == HID_ERR_TRUNCATED);
    assert(state.button_mask == 1u);
    (void)hid_event_type_string(HID_EVENT_WHEEL);
}

int main(void)
{
    test_gamepad_decode();
    test_atomicity_and_capacity();
    test_consumer_sequence();
    test_wheel_mouse_generic_axes_and_report_id();
    printf("PASS: test_hid_reports\n");
    return 0;
}
