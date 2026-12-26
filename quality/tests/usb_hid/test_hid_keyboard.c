// SPDX-License-Identifier: MIT
/* Keyboard decoding: boot and descriptor-defined reports, rollover, cleanup. */
#include <assert.h>
#include <stdio.h>
#include "hid_keyboard.h"
#include "hid_test_fixtures.h"

static void test_boot_keyboard_sequence(void)
{
    hid_keyboard_state_t state;
    hid_keyboard_state_init(&state);
    hid_event_t events[16];
    size_t count = 0u;

    /* Modifiers: LeftShift; keys: A, B. */
    uint8_t report[8] = { 0x02, 0x00, 0x04, 0x05, 0x00, 0x00, 0x00, 0x00 };
    assert(hid_keyboard_decode_boot(&state, report, sizeof(report),
                                    events, 16u, &count) == HID_OK);
    assert(count == 3u);
    assert(events[0].type == HID_EVENT_KEY_DOWN);
    assert(events[0].usage_page == HID_USAGE_PAGE_KEYBOARD);
    assert(events[0].usage == HID_USAGE_KEY_LEFT_SHIFT);
    assert(events[1].usage == HID_USAGE_KEY_A);
    assert(events[2].usage == HID_USAGE_KEY_B);
    assert(state.held_count == 3u);

    /* Same report is idempotent: no key events. */
    assert(hid_keyboard_decode_boot(&state, report, sizeof(report),
                                    events, 16u, &count) == HID_OK);
    assert(count == 0u);

    /* Shift and A released, B held, C pressed. */
    uint8_t next[8] = { 0x00, 0x00, 0x05, 0x06, 0x00, 0x00, 0x00, 0x00 };
    assert(hid_keyboard_decode_boot(&state, next, sizeof(next),
                                    events, 16u, &count) == HID_OK);
    assert(count == 3u);
    assert(events[0].type == HID_EVENT_KEY_UP &&
           events[0].usage == HID_USAGE_KEY_LEFT_SHIFT);
    assert(events[1].type == HID_EVENT_KEY_UP &&
           events[1].usage == HID_USAGE_KEY_A);
    assert(events[2].type == HID_EVENT_KEY_DOWN &&
           events[2].usage == 0x06u);
    assert(state.held_count == 2u);

    /* Rollover error usage releases all held keys. */
    uint8_t rollover[8] = { 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00 };
    assert(hid_keyboard_decode_boot(&state, rollover, sizeof(rollover),
                                    events, 16u, &count) == HID_OK);
    assert(count == 2u);
    assert(events[0].type == HID_EVENT_KEY_UP && events[0].usage == 0x05u);
    assert(events[1].type == HID_EVENT_KEY_UP && events[1].usage == 0x06u);
    assert(state.held_count == 0u);
    assert(state.error_usage == HID_USAGE_KEY_ERROR_ROLLOVER);

    /* A normal report clears rollover state and accepts keys again. */
    uint8_t after[8] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };
    assert(hid_keyboard_decode_boot(&state, after, sizeof(after),
                                    events, 16u, &count) == HID_OK);
    assert(count == 0u && state.error_usage == 0u);

    /* Malformed lengths never modify state. */
    assert(hid_keyboard_decode_boot(&state, after, 7u, events, 16u, &count) ==
           HID_ERR_TRUNCATED);
    assert(hid_keyboard_decode_boot(&state, after, 9u, events, 16u, &count) ==
           HID_ERR_REPORT_LENGTH);
    assert(state.held_count == 0u);
}

static void test_capacity_and_release_all(void)
{
    hid_keyboard_state_t state;
    hid_keyboard_state_init(&state);
    hid_event_t events[16];
    size_t count = 0u;
    uint8_t report[8] = { 0x00, 0x00, 0x04, 0x05, 0x00, 0x00, 0x00, 0x00 };
    assert(hid_keyboard_decode_boot(&state, report, sizeof(report),
                                    events, 1u, &count) == HID_ERR_NO_SPACE);
    assert(count == 2u && state.held_count == 0u);
    assert(hid_keyboard_decode_boot(&state, report, sizeof(report),
                                    events, 16u, &count) == HID_OK);
    assert(count == 2u);

    assert(hid_keyboard_release_all(&state, events, 1u, &count) == HID_ERR_NO_SPACE);
    assert(count == 2u && state.held_count == 2u);
    assert(hid_keyboard_release_all(&state, events, 16u, &count) == HID_OK);
    assert(count == 2u && state.held_count == 0u);
    assert(events[0].type == HID_EVENT_KEY_UP && events[0].usage == 0x04u);
    assert(events[1].type == HID_EVENT_KEY_UP && events[1].usage == 0x05u);
    hid_keyboard_state_reset(&state);
    assert(state.held_count == 0u && state.initialized);
}

static void test_descriptor_keyboard(void)
{
    hid_report_desc_t desc;
    assert(hid_report_parse(hid_desc_descriptor_keyboard.data,
                            hid_desc_descriptor_keyboard.len, &desc) == HID_OK);
    hid_keyboard_state_t state;
    hid_keyboard_state_init(&state);
    hid_event_t events[16];
    size_t count = 0u;

    /* Report ID 1, payload: modifier byte, 3 key slots. */
    uint8_t report[5] = { 0x01, 0x01, 0x04, 0x1E, 0x00 };
    assert(hid_keyboard_decode_report(&state, &desc, report, sizeof(report),
                                      events, 16u, &count) == HID_OK);
    assert(count == 3u);
    assert(events[0].type == HID_EVENT_KEY_DOWN &&
           events[0].usage == HID_USAGE_KEY_LEFT_CTRL &&
           events[0].report_id == 0u); /* keyboard events carry report_id 0 */
    assert(events[1].usage == HID_USAGE_KEY_A);
    assert(events[2].usage == HID_USAGE_KEY_1);
    assert(state.held_count == 3u);

    /* Invalid report ID and malformed payload do not touch state. */
    uint8_t wrong_id[5] = { 0x02, 0x00, 0x04, 0x00, 0x00 };
    assert(hid_keyboard_decode_report(&state, &desc, wrong_id, sizeof(wrong_id),
                                      events, 16u, &count) == HID_ERR_BAD_REPORT_ID);
    assert(state.held_count == 3u);
    uint8_t short_report[4] = { 0x01, 0x00, 0x04, 0x00 };
    assert(hid_keyboard_decode_report(&state, &desc, short_report,
                                      sizeof(short_report), events, 16u,
                                      &count) == HID_ERR_TRUNCATED);
    assert(state.held_count == 3u);
    uint8_t long_report[6] = { 0x01, 0x00, 0x00, 0x00, 0x00, 0x00 };
    assert(hid_keyboard_decode_report(&state, &desc, long_report,
                                      sizeof(long_report), events, 16u,
                                      &count) == HID_ERR_REPORT_LENGTH);
    assert(state.held_count == 3u);

    /* Release and cleanup. */
    assert(hid_keyboard_release_all(&state, events, 16u, &count) == HID_OK);
    assert(count == 3u && state.held_count == 0u);
}

static void test_composite_keyboard(void)
{
    hid_report_desc_t desc;
    assert(hid_report_parse(hid_desc_composite.data, hid_desc_composite.len,
                            &desc) == HID_OK);
    hid_keyboard_state_t state;
    hid_keyboard_state_init(&state);
    hid_event_t events[16];
    size_t count = 0u;
    /* Report ID 1: modifiers Ctrl+Alt, keys A and B in 6 slots. */
    uint8_t report[8] = { 0x01, 0x05, 0x00, 0x04, 0x05, 0x00, 0x00, 0x00 };
    assert(hid_keyboard_decode_report(&state, &desc, report, sizeof(report),
                                      events, 16u, &count) == HID_OK);
    assert(count == 4u);
    assert(events[0].usage == HID_USAGE_KEY_LEFT_CTRL);
    assert(events[1].usage == HID_USAGE_KEY_LEFT_ALT);
    assert(events[2].usage == HID_USAGE_KEY_A);
    assert(events[3].usage == HID_USAGE_KEY_B);
    assert(state.held_count == 4u);
}

int main(void)
{
    test_boot_keyboard_sequence();
    test_capacity_and_release_all();
    test_descriptor_keyboard();
    test_composite_keyboard();
    printf("PASS: test_hid_keyboard\n");
    return 0;
}
