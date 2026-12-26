// SPDX-License-Identifier: MIT
/* Mouse decoding: boot protocol, wheel, report IDs, cleanup. */
#include <assert.h>
#include <stdio.h>
#include "hid_mouse.h"
#include "hid_test_fixtures.h"

static void test_boot_mouse(void)
{
    hid_mouse_state_t state;
    hid_mouse_state_init(&state);
    hid_event_t events[16];
    size_t count = 0u;

    uint8_t report[3] = { 0x01, 0xFE, 0x03 }; /* button1, dx=-2, dy=3 */
    assert(hid_mouse_decode_boot(&state, report, sizeof(report),
                                 events, 16u, &count) == HID_OK);
    assert(count == 3u);
    assert(events[0].type == HID_EVENT_BUTTON_DOWN &&
           events[0].usage == 1u && events[0].value == 1);
    assert(events[1].type == HID_EVENT_REL_MOTION &&
           events[1].usage == HID_USAGE_GD_X && events[1].value == -2);
    assert(events[2].type == HID_EVENT_REL_MOTION &&
           events[2].usage == HID_USAGE_GD_Y && events[2].value == 3);
    assert(state.button_mask == 1u);

    /* Zero motion with same buttons produces no events. */
    uint8_t idle[3] = { 0x01, 0x00, 0x00 };
    assert(hid_mouse_decode_boot(&state, idle, sizeof(idle),
                                 events, 16u, &count) == HID_OK);
    assert(count == 0u);

    /* Button1 up, button2 down, dx=5, dy=-1. */
    uint8_t next[3] = { 0x02, 0x05, 0xFF };
    assert(hid_mouse_decode_boot(&state, next, sizeof(next),
                                 events, 16u, &count) == HID_OK);
    assert(count == 4u);
    assert(events[0].type == HID_EVENT_BUTTON_UP && events[0].usage == 1u);
    assert(events[1].type == HID_EVENT_BUTTON_DOWN && events[1].usage == 2u);
    assert(events[2].type == HID_EVENT_REL_MOTION && events[2].value == 5);
    assert(events[3].type == HID_EVENT_REL_MOTION && events[3].value == -1);
    assert(state.button_mask == 2u);

    assert(hid_mouse_decode_boot(&state, idle, 2u, events, 16u, &count) ==
           HID_ERR_TRUNCATED);
    uint8_t long_report[4] = { 0x00, 0x00, 0x00, 0x00 };
    assert(hid_mouse_decode_boot(&state, long_report, 4u, events, 16u, &count) ==
           HID_ERR_REPORT_LENGTH);
    assert(state.button_mask == 2u);

    assert(hid_mouse_release_all(&state, events, 0u, &count) == HID_ERR_NO_SPACE);
    assert(count == 1u && state.button_mask == 2u);
    assert(hid_mouse_release_all(&state, events, 16u, &count) == HID_OK);
    assert(count == 1u && events[0].type == HID_EVENT_BUTTON_UP &&
           events[0].usage == 2u && state.button_mask == 0u);
    hid_mouse_state_reset(&state);
    assert(state.initialized && state.button_mask == 0u);
}

static void test_boot_mouse_capacity(void)
{
    hid_mouse_state_t state;
    hid_mouse_state_init(&state);
    hid_event_t events[16];
    size_t count = 0u;
    uint8_t report[3] = { 0x03, 0x01, 0x01 };
    assert(hid_mouse_decode_boot(&state, report, sizeof(report),
                                 events, 2u, &count) == HID_ERR_NO_SPACE);
    assert(count == 4u && state.button_mask == 0u);
    assert(hid_mouse_decode_boot(&state, report, sizeof(report),
                                 events, 16u, &count) == HID_OK);
    assert(count == 4u && state.button_mask == 3u);
}

static void test_descriptor_wheel_mouse(void)
{
    hid_report_desc_t desc;
    assert(hid_report_parse(hid_desc_wheel_mouse.data, hid_desc_wheel_mouse.len,
                            &desc) == HID_OK);
    hid_mouse_state_t state;
    hid_mouse_state_init(&state);
    hid_event_t events[16];
    size_t count = 0u;

    /* payload: buttons 0x05 (1 and 3), X=10, Y=-20, wheel=1. */
    uint8_t report[4] = { 0x05, 0x0A, 0xEC, 0x01 };
    assert(hid_mouse_decode_report(&state, &desc, report, sizeof(report),
                                   events, 16u, &count) == HID_OK);
    assert(count == 5u);
    assert(events[0].type == HID_EVENT_BUTTON_DOWN && events[0].usage == 1u);
    assert(events[1].type == HID_EVENT_BUTTON_DOWN && events[1].usage == 3u);
    assert(events[2].type == HID_EVENT_REL_MOTION && events[2].usage == HID_USAGE_GD_X &&
           events[2].value == 10);
    assert(events[3].type == HID_EVENT_REL_MOTION && events[3].usage == HID_USAGE_GD_Y &&
           events[3].value == -20);
    assert(events[4].type == HID_EVENT_WHEEL && events[4].usage == HID_USAGE_GD_WHEEL &&
           events[4].value == 1);
    assert(state.button_mask == 0x05u);

    /* Buttons released, only wheel -1. */
    uint8_t wheel_only[4] = { 0x00, 0x00, 0x00, 0xFF };
    assert(hid_mouse_decode_report(&state, &desc, wheel_only, sizeof(wheel_only),
                                   events, 16u, &count) == HID_OK);
    assert(count == 3u);
    assert(events[0].type == HID_EVENT_BUTTON_UP && events[0].usage == 1u);
    assert(events[1].type == HID_EVENT_BUTTON_UP && events[1].usage == 3u);
    assert(events[2].type == HID_EVENT_WHEEL && events[2].value == -1);
    assert(state.button_mask == 0u);

    /* Truncated / oversized / capacity failures keep state intact. */
    assert(hid_mouse_decode_report(&state, &desc, report, 3u,
                                   events, 16u, &count) == HID_ERR_TRUNCATED);
    assert(state.button_mask == 0u);
    uint8_t five[5] = { 0x01, 0x00, 0x00, 0x00, 0x00 };
    assert(hid_mouse_decode_report(&state, &desc, five, 5u,
                                   events, 16u, &count) == HID_ERR_REPORT_LENGTH);
    uint8_t down_again[4] = { 0x01, 0x01, 0x01, 0x00 };
    assert(hid_mouse_decode_report(&state, &desc, down_again, sizeof(down_again),
                                   events, 1u, &count) == HID_ERR_NO_SPACE);
    assert(count == 3u && state.button_mask == 0u);
}

static void test_composite_mouse_report_id(void)
{
    hid_report_desc_t desc;
    assert(hid_report_parse(hid_desc_composite.data, hid_desc_composite.len,
                            &desc) == HID_OK);
    hid_mouse_state_t state;
    hid_mouse_state_init(&state);
    hid_event_t events[16];
    size_t count = 0u;

    uint8_t report[5] = { 0x02, 0x01, 0x05, 0xFD, 0x02 }; /* ID2: btn1, 5, -3, wheel 2 */
    assert(hid_mouse_decode_report(&state, &desc, report, sizeof(report),
                                   events, 16u, &count) == HID_OK);
    assert(count == 4u);
    assert(events[0].type == HID_EVENT_BUTTON_DOWN && events[0].usage == 1u &&
           events[0].report_id == 2u);
    assert(events[1].type == HID_EVENT_REL_MOTION && events[1].value == 5 &&
           events[1].report_id == 2u);
    assert(events[2].type == HID_EVENT_REL_MOTION && events[2].value == -3);
    assert(events[3].type == HID_EVENT_WHEEL && events[3].value == 2);
    assert(state.button_mask == 1u);

    /* Unknown report ID and wrong layout (keyboard ID 1) never mutate state. */
    uint8_t unknown[5] = { 0x09, 0x00, 0x00, 0x00, 0x00 };
    assert(hid_mouse_decode_report(&state, &desc, unknown, sizeof(unknown),
                                   events, 16u, &count) == HID_ERR_BAD_REPORT_ID);
    assert(state.button_mask == 1u);
    uint8_t kbd_layout[5] = { 0x01, 0x00, 0x00, 0x00, 0x00 };
    assert(hid_mouse_decode_report(&state, &desc, kbd_layout, sizeof(kbd_layout),
                                   events, 16u, &count) == HID_ERR_TRUNCATED);
    assert(state.button_mask == 1u);
}

int main(void)
{
    test_boot_mouse();
    test_boot_mouse_capacity();
    test_descriptor_wheel_mouse();
    test_composite_mouse_report_id();
    printf("PASS: test_hid_mouse\n");
    return 0;
}
