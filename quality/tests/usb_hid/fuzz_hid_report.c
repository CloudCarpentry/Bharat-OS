// SPDX-License-Identifier: MIT
/*
 * HID report parsing/decoding fuzz driver.
 *
 * Input format for both deterministic mutation and libFuzzer:
 *   uint16 little-endian descriptor length, descriptor bytes, report bytes.
 * Deterministic mode also feeds valid synthetic descriptor fixtures with
 * random and mutated report payloads using fixed seeds.
 */
#include <stddef.h>
#include <stdint.h>
#include "hid_keyboard.h"
#include "hid_mouse.h"
#include "hid_report.h"
#include "hid_test_fixtures.h"

#ifdef BH_USB_HID_FUZZ_LIBFUZZER
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size < 2u) {
        return 0;
    }
    size_t desc_len = (size_t)data[0] | ((size_t)data[1] << 8);
    if (desc_len > size - 2u) {
        return 0;
    }
    const uint8_t *desc_bytes = data + 2u;
    const uint8_t *report = desc_bytes + desc_len;
    size_t report_len = size - 2u - desc_len;

    hid_report_desc_t desc;
    if (hid_report_parse(desc_bytes, desc_len, &desc) != HID_OK) {
        return 0;
    }
    hid_decoded_value_t values[64];
    size_t count = 0u;
    (void)hid_report_decode_values(&desc, HID_FIELD_INPUT, report, report_len,
                                   values, 64u, &count);
    hid_generic_state_t gs;
    hid_generic_state_init(&gs);
    hid_event_t events[32];
    (void)hid_generic_decode_report(&desc, report, report_len, &gs,
                                    events, 32u, &count);
    hid_keyboard_state_t ks;
    hid_keyboard_state_init(&ks);
    (void)hid_keyboard_decode_report(&ks, &desc, report, report_len,
                                     events, 32u, &count);
    hid_mouse_state_t ms;
    hid_mouse_state_init(&ms);
    (void)hid_mouse_decode_report(&ms, &desc, report, report_len,
                                  events, 32u, &count);
    return 0;
}
#else
#include <stdio.h>

static uint32_t g_rng = 0xA5A5F00Du;

static uint32_t next_random(void)
{
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 17;
    g_rng ^= g_rng << 5;
    return g_rng;
}

static void decode_all(const hid_report_desc_t *desc,
                       const uint8_t *report, size_t report_len)
{
    hid_decoded_value_t values[64];
    size_t count = 0u;
    (void)hid_report_decode_values(desc, HID_FIELD_INPUT, report, report_len,
                                   values, 64u, &count);
    (void)hid_report_decode_values(desc, HID_FIELD_OUTPUT, report, report_len,
                                   values, 64u, &count);
    (void)hid_report_decode_values(desc, HID_FIELD_FEATURE, report, report_len,
                                   values, 64u, &count);

    hid_event_t events[32];
    hid_generic_state_t gs;
    hid_generic_state_init(&gs);
    (void)hid_generic_decode_report(desc, report, report_len, &gs,
                                    events, 32u, &count);
    hid_keyboard_state_t ks;
    hid_keyboard_state_init(&ks);
    (void)hid_keyboard_decode_report(&ks, desc, report, report_len,
                                     events, 32u, &count);
    hid_mouse_state_t ms;
    hid_mouse_state_init(&ms);
    (void)hid_mouse_decode_report(&ms, desc, report, report_len,
                                  events, 32u, &count);
}

int main(void)
{
    const hid_fixture_t *valid[] = {
        &hid_desc_boot_keyboard, &hid_desc_descriptor_keyboard,
        &hid_desc_boot_mouse, &hid_desc_wheel_mouse, &hid_desc_composite,
        &hid_desc_gamepad, &hid_desc_consumer, &hid_desc_non_byte_aligned,
        &hid_desc_led_report
    };
    const size_t valid_count = sizeof(valid) / sizeof(valid[0]);

    for (size_t i = 0u; i < valid_count; i++) {
        hid_report_desc_t desc;
        if (hid_report_parse(valid[i]->data, valid[i]->len, &desc) != HID_OK) {
            fprintf(stderr, "valid fixture %zu failed to parse\n", i);
            return 1;
        }
        uint8_t report[HID_MAX_REPORT_BYTES + 8u];
        for (uint32_t iter = 0u; iter < 300u; iter++) {
            size_t len = (size_t)(next_random() %
                                  (uint32_t)sizeof(report));
            for (size_t b = 0u; b < len; b++) {
                report[b] = (uint8_t)next_random();
            }
            /* Inject common report IDs and small values. */
            if (len > 0u) {
                report[0] = (uint8_t)(next_random() % 4u);
            }
            if (len > 1u) {
                report[1] = (uint8_t)(next_random() % 8u);
            }
            decode_all(&desc, report, len);
            /* Mutate one byte of a fixed-size payload and retry. */
            if (len > 0u) {
                size_t pos = (size_t)(next_random() % (uint32_t)len);
                report[pos] ^= (uint8_t)(1u << (next_random() & 7u));
                decode_all(&desc, report, len);
            }
        }
    }

    /* Descriptor-prefixed arbitrary inputs (same framing as libFuzzer). */
    uint8_t framed[2u + HID_MAX_REPORT_DESC_LEN + 32u];
    for (uint32_t iter = 0u; iter < 600u; iter++) {
        const hid_fixture_t *f = valid[next_random() % (uint32_t)valid_count];
        size_t len = f->len;
        uint8_t tmp[HID_MAX_REPORT_DESC_LEN];
        for (size_t i = 0u; i < len; i++) {
            tmp[i] = f->data[i];
        }
        uint32_t muts = next_random() % 3u;
        for (uint32_t m = 0u; m < muts; m++) {
            size_t pos = (size_t)(next_random() % (uint32_t)len);
            tmp[pos] ^= (uint8_t)(next_random() & 0xFFu);
        }
        if ((next_random() & 7u) == 0u) {
            len = (size_t)(next_random() % (uint32_t)len);
        }
        framed[0] = (uint8_t)(len & 0xFFu);
        framed[1] = (uint8_t)((len >> 8) & 0xFFu);
        for (size_t i = 0u; i < len; i++) {
            framed[2u + i] = tmp[i];
        }
        size_t rlen = (size_t)(next_random() % 33u);
        for (size_t i = 0u; i < rlen; i++) {
            framed[2u + len + i] = (uint8_t)next_random();
        }
        hid_report_desc_t desc;
        if (hid_report_parse(framed + 2u, len, &desc) == HID_OK) {
            decode_all(&desc, framed + 2u + len, rlen);
        }
    }
    printf("PASS: fuzz_hid_report deterministic\n");
    return 0;
}
#endif
