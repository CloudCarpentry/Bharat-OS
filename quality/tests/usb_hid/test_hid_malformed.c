// SPDX-License-Identifier: MIT
/* Malformed descriptors, malformed reports and deterministic random inputs. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "hid_keyboard.h"
#include "hid_mouse.h"
#include "hid_report.h"
#include "hid_test_fixtures.h"

typedef struct {
    const hid_fixture_t *fixture;
    hid_status_t expected;
} bad_fixture_t;

static void test_malformed_descriptors(void)
{
    static const bad_fixture_t bad[] = {
        { &hid_desc_empty, HID_ERR_TRUNCATED },
        { &hid_desc_truncated, HID_ERR_TRUNCATED },
        { &hid_desc_bad_size_zero, HID_ERR_BAD_ITEM },
        { &hid_desc_bad_size_33, HID_ERR_LIMIT },
        { &hid_desc_bad_count_zero, HID_ERR_BAD_ITEM },
        { &hid_desc_unknown_main, HID_ERR_UNSUPPORTED },
        { &hid_desc_unknown_global, HID_ERR_UNSUPPORTED },
        { &hid_desc_unknown_local, HID_ERR_UNSUPPORTED },
        { &hid_desc_long_item, HID_ERR_UNSUPPORTED },
        { &hid_desc_excessive_nesting, HID_ERR_NESTING },
        { &hid_desc_collection_underflow, HID_ERR_COLLECTION_UNDERFLOW },
        { &hid_desc_global_underflow, HID_ERR_GLOBAL_STACK },
        { &hid_desc_global_overflow, HID_ERR_GLOBAL_STACK },
        { &hid_desc_unbalanced_push, HID_ERR_GLOBAL_STACK },
        { &hid_desc_report_id_zero, HID_ERR_BAD_REPORT_ID },
        { &hid_desc_report_id_duplicate, HID_ERR_CONFLICT },
        { &hid_desc_report_count_huge, HID_ERR_LIMIT },
        { &hid_desc_invalid_usage_range, HID_ERR_INVALID_USAGE },
        { &hid_desc_usage_range_half, HID_ERR_INVALID_USAGE },
        { &hid_desc_usage_range_conflict, HID_ERR_CONFLICT },
        { &hid_desc_oversized_report, HID_ERR_LIMIT },
        { &hid_desc_mixed_report_id_zero, HID_ERR_CONFLICT },
        { &hid_desc_only_collection, HID_ERR_BAD_DESCRIPTOR }
    };
    hid_report_desc_t desc;
    for (size_t i = 0u; i < sizeof(bad) / sizeof(bad[0]); i++) {
        hid_status_t st = hid_report_parse(bad[i].fixture->data,
                                           bad[i].fixture->len, &desc);
        if (st != bad[i].expected) {
            fprintf(stderr, "fixture %zu expected %s got %s\n", i,
                    hid_status_string(bad[i].expected), hid_status_string(st));
        }
        assert(st == bad[i].expected);
    }

    /* Report ID 256 (two-byte item) is out of range. */
    const uint8_t id_256[] = { 0x86, 0x00, 0x01, 0xC0 };
    assert(hid_report_parse(id_256, sizeof(id_256), &desc) == HID_ERR_BAD_REPORT_ID);
    /* Descriptor larger than the configured limit is rejected before reading. */
    assert(hid_report_parse(hid_desc_boot_keyboard.data,
                            (size_t)HID_MAX_REPORT_DESC_LEN + 1u,
                            &desc) == HID_ERR_LIMIT);
    assert(hid_report_parse(NULL, 10u, &desc) == HID_ERR_INVALID_ARG);
    assert(hid_report_parse(hid_desc_boot_keyboard.data,
                            hid_desc_boot_keyboard.len, NULL) == HID_ERR_INVALID_ARG);
}

static void test_truncated_descriptors(void)
{
    hid_report_desc_t desc;
    /* Every prefix of the boot keyboard fixture must fail safely. */
    for (size_t cut = 1u; cut < hid_desc_boot_keyboard.len; cut++) {
        assert(hid_report_parse(hid_desc_boot_keyboard.data, cut, &desc) != HID_OK);
    }
    for (size_t cut = 1u; cut < hid_desc_boot_mouse.len; cut++) {
        assert(hid_report_parse(hid_desc_boot_mouse.data, cut, &desc) != HID_OK);
    }
    /* All valid fixtures must tolerate arbitrary truncation without crashing. */
    const hid_fixture_t *valid[] = {
        &hid_desc_descriptor_keyboard, &hid_desc_wheel_mouse,
        &hid_desc_composite, &hid_desc_gamepad, &hid_desc_consumer,
        &hid_desc_non_byte_aligned, &hid_desc_led_report
    };
    for (size_t i = 0u; i < sizeof(valid) / sizeof(valid[0]); i++) {
        for (size_t cut = 0u; cut <= valid[i]->len; cut++) {
            (void)hid_report_parse(valid[i]->data, cut, &desc);
        }
    }
}

static void test_malformed_class_descriptors(void)
{
    const hid_fixture_t *bad[] = {
        &hid_class_wrong_type, &hid_class_truncated,
        &hid_class_zero_subordinates, &hid_class_length_mismatch,
        &hid_class_unsupported_version, &hid_class_duplicate_report,
        &hid_class_unknown_subordinate, &hid_class_no_report,
        &hid_class_zero_sub_length
    };
    hid_class_descriptor_t cd;
    for (size_t i = 0u; i < sizeof(bad) / sizeof(bad[0]); i++) {
        assert(hid_parse_class_descriptor(bad[i]->data, bad[i]->len, &cd) != HID_OK);
        for (size_t cut = 0u; cut < bad[i]->len; cut++) {
            (void)hid_parse_class_descriptor(bad[i]->data, cut, &cd);
        }
    }
    /* Class descriptors above the subordinate limit fail with LIMIT. */
    uint8_t too_many[6u + 3u * 5u];
    memset(too_many, 0, sizeof(too_many));
    too_many[0] = (uint8_t)sizeof(too_many);
    too_many[1] = HID_DESC_TYPE_HID;
    too_many[2] = 0x11u;
    too_many[3] = 0x01u;
    too_many[5] = 5u;
    for (uint8_t i = 0u; i < 5u; i++) {
        too_many[6u + 3u * i] = HID_DESC_TYPE_REPORT;
        too_many[7u + 3u * i] = 0x10u;
    }
    assert(hid_parse_class_descriptor(too_many, sizeof(too_many), &cd) == HID_ERR_LIMIT);
}

static void test_malformed_reports(void)
{
    hid_report_desc_t mouse_desc;
    assert(hid_report_parse(hid_desc_boot_mouse.data, hid_desc_boot_mouse.len,
                            &mouse_desc) == HID_OK);
    hid_report_desc_t wheel_desc;
    assert(hid_report_parse(hid_desc_wheel_mouse.data, hid_desc_wheel_mouse.len,
                            &wheel_desc) == HID_OK);

    hid_mouse_state_t mouse_state;
    hid_mouse_state_init(&mouse_state);
    hid_keyboard_state_t kbd_state;
    hid_keyboard_state_init(&kbd_state);
    hid_generic_state_t gen_state;
    hid_generic_state_init(&gen_state);
    hid_event_t events[8];
    size_t count = 0u;
    hid_decoded_value_t values[8];

    /* Truncated / oversized / empty payloads must never emit partial events. */
    assert(hid_generic_decode_report(&wheel_desc, hid_report_empty.data,
                                     hid_report_empty.len, &gen_state,
                                     events, 8u, &count) == HID_ERR_TRUNCATED);
    assert(hid_mouse_decode_report(&mouse_state, &mouse_desc,
                                   hid_report_truncated_mouse.data,
                                   hid_report_truncated_mouse.len, events, 8u,
                                   &count) == HID_ERR_TRUNCATED);
    assert(hid_mouse_decode_report(&mouse_state, &mouse_desc,
                                   hid_report_oversized_mouse.data,
                                   hid_report_oversized_mouse.len, events, 8u,
                                   &count) == HID_ERR_REPORT_LENGTH);
    assert(mouse_state.button_mask == 0u);
    assert(hid_report_decode_values(&mouse_desc, HID_FIELD_INPUT,
                                    hid_report_truncated_mouse.data,
                                    hid_report_truncated_mouse.len, values, 8u,
                                    &count) == HID_ERR_TRUNCATED);
    assert(hid_report_decode_values(&mouse_desc, HID_FIELD_INPUT,
                                    hid_report_oversized_mouse.data,
                                    hid_report_oversized_mouse.len, values, 8u,
                                    &count) == HID_ERR_REPORT_LENGTH);

    /* Boot decoders reject short and long payloads without changing state. */
    uint8_t boot_mouse[4] = { 0x01, 0x00, 0x00, 0x00 };
    assert(hid_mouse_decode_boot(&mouse_state, boot_mouse, 2u, events, 8u,
                                 &count) == HID_ERR_TRUNCATED);
    assert(hid_mouse_decode_boot(&mouse_state, boot_mouse, 4u, events, 8u,
                                 &count) == HID_ERR_REPORT_LENGTH);
    uint8_t boot_kbd[9] = { 0u };
    assert(hid_keyboard_decode_boot(&kbd_state, boot_kbd, 7u, events, 8u,
                                    &count) == HID_ERR_TRUNCATED);
    assert(hid_keyboard_decode_boot(&kbd_state, boot_kbd, 9u, events, 8u,
                                    &count) == HID_ERR_REPORT_LENGTH);
    assert(mouse_state.button_mask == 0u && kbd_state.held_count == 0u);
    assert(gen_state.button_mask == 0u && gen_state.held_consumer_count == 0u);
    assert(hid_report_decode_values(&mouse_desc, HID_FIELD_INPUT,
                                    boot_mouse, 3u, values, 8u, &count) == HID_OK);
}

static void test_random_and_mutated_inputs(void)
{
    uint32_t rng = 0xC0FFEE01u;
    uint8_t buf[HID_MAX_REPORT_DESC_LEN];
    hid_report_desc_t desc;
    hid_class_descriptor_t cd;
    hid_report_desc_t valid_desc;
    assert(hid_report_parse(hid_desc_gamepad.data, hid_desc_gamepad.len,
                            &valid_desc) == HID_OK);
    hid_generic_state_t gen_state;
    hid_generic_state_init(&gen_state);
    hid_event_t events[16];
    size_t count = 0u;

    for (uint32_t iter = 0u; iter < 600u; iter++) {
        rng ^= rng << 13;
        rng ^= rng >> 17;
        rng ^= rng << 5;
        size_t len = (size_t)(rng % 65u);
        for (size_t i = 0u; i < len; i++) {
            rng ^= rng << 13;
            rng ^= rng >> 17;
            rng ^= rng << 5;
            buf[i] = (uint8_t)rng;
        }
        (void)hid_report_parse(buf, len, &desc);
        (void)hid_parse_class_descriptor(buf, len, &cd);
        if (hid_report_parse(buf, len, &desc) == HID_OK) {
            /* Parsed random descriptor: decoders must stay memory-safe. */
            uint8_t report[32];
            for (size_t i = 0u; i < sizeof(report); i++) {
                report[i] = (uint8_t)(rng >> (i & 7u));
            }
            (void)hid_generic_decode_report(&desc, report, sizeof(report),
                                            &gen_state, events, 16u, &count);
            (void)hid_report_decode_values(&desc, HID_FIELD_INPUT, report,
                                           sizeof(report), NULL, 0u, &count);
        }
        /* Single-byte mutations of a valid descriptor must never crash. */
        uint8_t mutated[HID_MAX_REPORT_DESC_LEN];
        memcpy(mutated, hid_desc_gamepad.data, hid_desc_gamepad.len);
        size_t idx = (size_t)(rng % hid_desc_gamepad.len);
        rng ^= rng << 13;
        rng ^= rng >> 17;
        rng ^= rng << 5;
        mutated[idx] ^= (uint8_t)(rng & 0xFFu);
        (void)hid_report_parse(mutated, hid_desc_gamepad.len, &desc);
    }
}

int main(void)
{
    test_malformed_descriptors();
    test_truncated_descriptors();
    test_malformed_class_descriptors();
    test_malformed_reports();
    test_random_and_mutated_inputs();
    printf("PASS: test_hid_malformed\n");
    return 0;
}
