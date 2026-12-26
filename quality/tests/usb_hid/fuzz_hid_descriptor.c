// SPDX-License-Identifier: MIT
/*
 * HID descriptor fuzz driver.
 *
 * Deterministic mode (default, GCC and Clang) runs fixed-seed random inputs,
 * malformed fixture corpora and mutations of valid fixtures.
 * Optional libFuzzer mode: compile with -DBH_USB_HID_FUZZ_LIBFUZZER=1 and
 * -fsanitize=fuzzer,address,undefined (the library is instrumented with
 * -fsanitize=fuzzer-no-link,address,undefined by the CMake target).
 */
#include <stddef.h>
#include <stdint.h>
#include "hid_descriptor.h"
#include "hid_report.h"
#ifdef BH_USB_HID_FUZZ_LIBFUZZER
#include <stdint.h>
#endif
#include "hid_test_fixtures.h"

#ifndef BH_USB_HID_FUZZ_LIBFUZZER
#include <stdio.h>
#endif

static void exercise(const uint8_t *data, size_t len)
{
    hid_class_descriptor_t cd;
    (void)hid_parse_class_descriptor(data, len, &cd);

    hid_report_desc_t desc;
    if (hid_report_parse(data, len, &desc) != HID_OK) {
        return;
    }

    /* Exercise layout queries and report payload validation on parsed data. */
    uint8_t report[HID_MAX_REPORT_BYTES + 2u];
    for (size_t i = 0u; i < sizeof(report); i++) {
        report[i] = (uint8_t)(i * 37u + 11u);
    }
    hid_event_t events[16];
    size_t count = 0u;
    hid_generic_state_t state;
    hid_generic_state_init(&state);
    for (uint8_t rid = 0u; rid <= 16u; rid++) {
        for (uint8_t kind = 0u; kind < 3u; kind++) {
            uint16_t bits = 0u;
            uint8_t fields = 0u;
            if (hid_report_layout(&desc, (hid_field_kind_t)kind, rid,
                                  &bits, &fields) == HID_OK) {
                const uint8_t *payload = NULL;
                size_t payload_len = 0u;
                uint8_t out_id = 0u;
                (void)hid_report_payload_info(&desc, (hid_field_kind_t)kind,
                                              report, sizeof(report), &out_id,
                                              &payload, &payload_len, &bits);
            }
        }
    }
    (void)hid_generic_decode_report(&desc, report, sizeof(report), &state,
                                    events, 16u, &count);
}

#ifdef BH_USB_HID_FUZZ_LIBFUZZER
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    exercise(data, size);
    return 0;
}
#else
static uint32_t g_rng = 0x1234ABCDu;

static uint32_t next_random(void)
{
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 17;
    g_rng ^= g_rng << 5;
    return g_rng;
}

int main(void)
{
    for (size_t i = 0u; i < HID_FUZZ_SEED_COUNT; i++) {
        exercise(hid_fuzz_seeds[i].data, hid_fuzz_seeds[i].len);
    }
    /* Fixed malformed corpus. */
    const hid_fixture_t *corpus[] = {
        &hid_desc_empty, &hid_desc_truncated, &hid_desc_bad_size_zero,
        &hid_desc_bad_size_33, &hid_desc_bad_count_zero,
        &hid_desc_unknown_main, &hid_desc_unknown_global,
        &hid_desc_unknown_local, &hid_desc_long_item,
        &hid_desc_excessive_nesting, &hid_desc_collection_underflow,
        &hid_desc_global_underflow, &hid_desc_global_overflow,
        &hid_desc_unbalanced_push, &hid_desc_report_id_zero,
        &hid_desc_report_id_duplicate, &hid_desc_report_count_huge,
        &hid_desc_invalid_usage_range, &hid_desc_usage_range_half,
        &hid_desc_usage_range_conflict, &hid_desc_oversized_report,
        &hid_desc_mixed_report_id_zero, &hid_desc_only_collection
    };
    for (size_t i = 0u; i < sizeof(corpus) / sizeof(corpus[0]); i++) {
        exercise(corpus[i]->data, corpus[i]->len);
    }
    const hid_fixture_t *valid[] = {
        &hid_desc_boot_keyboard, &hid_desc_descriptor_keyboard,
        &hid_desc_boot_mouse, &hid_desc_wheel_mouse, &hid_desc_composite,
        &hid_desc_gamepad, &hid_desc_consumer, &hid_desc_non_byte_aligned,
        &hid_desc_led_report
    };
    uint8_t buf[HID_MAX_REPORT_DESC_LEN];
    for (uint32_t iter = 0u; iter < 2500u; iter++) {
        uint32_t r = next_random();
        if ((r & 3u) == 0u) {
            size_t len = (size_t)(next_random() % (uint32_t)sizeof(buf));
            for (size_t i = 0u; i < len; i++) {
                buf[i] = (uint8_t)next_random();
            }
            exercise(buf, len);
        } else {
            const hid_fixture_t *f = valid[next_random() %
                                           (uint32_t)(sizeof(valid) / sizeof(valid[0]))];
            size_t len = f->len;
            for (size_t i = 0u; i < len; i++) {
                buf[i] = f->data[i];
            }
            uint32_t mutations = next_random() % 4u;
            for (uint32_t m = 0u; m < mutations; m++) {
                size_t pos = (size_t)(next_random() % (uint32_t)len);
                buf[pos] ^= (uint8_t)(1u << (next_random() & 7u));
            }
            if ((next_random() & 7u) == 0u) {
                len = (size_t)(next_random() % (uint32_t)len);
            }
            exercise(buf, len);
        }
    }
    printf("PASS: fuzz_hid_descriptor deterministic\n");
    return 0;
}
#endif
