// SPDX-License-Identifier: MIT
/*
 * Fuzzing harness for the portable USB descriptor parser.
 *
 * Two modes:
 *   1. Default: standalone deterministic driver. It runs the fixture corpus
 *      and fixed-seed pseudo-random inputs. Used by CTest on any compiler.
 *   2. BH_USB_FUZZ_LIBFUZZER defined: provides LLVMFuzzerTestOneInput for
 *      libFuzzer (build with Clang and -fsanitize=fuzzer).
 */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "usb_descriptor.h"
#include "usb_descriptor_iterator.h"
#include "usb_classify.h"

#ifndef BH_USB_FIXTURE_DIR
#define BH_USB_FIXTURE_DIR "fixtures"
#endif

static void exercise_core(const uint8_t *data, size_t size)
{
    bh_usb_descriptor_view_t view;
    bh_usb_device_desc_t dev;
    bh_usb_config_desc_t cfg;
    bh_usb_interface_desc_t intf;
    bh_usb_endpoint_desc_t ep;
    bh_usb_interface_association_desc_t iad;
    bh_usb_string_desc_t str;
    bh_usb_config_summary_t summary;
    bh_usb_descriptor_iter_t iter;
    bh_usb_class_info_t class_info;
    char utf8[BH_USB_DESC_MAX_STRING_UTF8_BYTES];
    uint16_t langids[BH_USB_DESC_MAX_STRING_UNITS];
    size_t out_len = 0u;
    size_t lang_count = 0u;
    bh_usb_desc_status_t status;

    (void)bh_usb_parse_descriptor_header(data, size, &view);

    if (bh_usb_parse_device_desc(data, size, &dev) == BH_USB_DESC_OK) {
        (void)bh_usb_classify_device(&dev, &class_info);
    }
    (void)bh_usb_parse_config_desc(data, size, &cfg);

    if (bh_usb_parse_interface_desc(data, size, &intf) == BH_USB_DESC_OK) {
        (void)bh_usb_classify_interface(&intf, &class_info);
    }
    (void)bh_usb_parse_endpoint_desc(data, size, &ep);
    (void)bh_usb_parse_iad_desc(data, size, &iad);
    (void)bh_usb_parse_string_desc(data, size, &str);

    (void)bh_usb_string_validate(data, size, NULL);
    status = bh_usb_string_decode_utf8(data, size, utf8, sizeof(utf8), &out_len);
    if (status == BH_USB_DESC_OK && out_len < sizeof(utf8)) {
        /* Touch the terminator so sanitizers verify the write. */
        volatile char terminator = utf8[out_len];
        (void)terminator;
    }
    (void)bh_usb_string_decode_utf8(data, size, utf8, 4, NULL);

    (void)bh_usb_string_parse_langids(data, size, langids,
                                      BH_USB_DESC_MAX_STRING_UNITS, &lang_count);
    (void)bh_usb_string_parse_langids(data, size, langids, 2, &lang_count);

    (void)bh_usb_validate_configuration(data, size, &summary);

    if (bh_usb_descriptor_iter_init(&iter, data, size) == BH_USB_DESC_OK) {
        unsigned int steps = 0u;
        for (;;) {
            status = bh_usb_descriptor_iter_next(&iter, &view);
            if (status != BH_USB_DESC_OK) {
                break;
            }
            steps++;
            if (steps > BH_USB_DESC_MAX_DESCRIPTORS_PER_CONFIGURATION + 1u) {
                break;
            }
        }
    }

    {
        uint8_t c = size > 0u ? data[0] : 0u;
        uint8_t s = size > 1u ? data[1] : 0u;
        uint8_t p = size > 2u ? data[2] : 0u;
        (void)bh_usb_classify(c, s, p, &class_info);
    }
}

static void exercise(const uint8_t *data, size_t size)
{
    exercise_core(data, size);
    if (size > 1u) {
        exercise_core(data + 1, size - 1u);
    }
}

#if defined(BH_USB_FUZZ_LIBFUZZER)

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    exercise(data, size);
    return 0;
}

#else /* deterministic driver */

static uint64_t g_rng = 0xD1B54A32D192ED03ull;

static uint64_t rng_next(void)
{
    uint64_t x = g_rng;

    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    g_rng = x;
    return x;
}

static int run_fixture(const char *relative_path)
{
    static uint8_t buf[4096];
    static uint8_t shifted[4098];
    char path[1024];
    FILE *file;
    size_t n;

    if (snprintf(path, sizeof(path), "%s/%s", BH_USB_FIXTURE_DIR, relative_path) >=
        (int)sizeof(path)) {
        return 1;
    }
    file = fopen(path, "rb");
    if (file == NULL) {
        printf("FAIL cannot open fixture %s\n", path);
        return 1;
    }
    n = fread(buf, 1, sizeof(buf), file);
    fclose(file);
    exercise(buf, n);
    if (n + 1u <= sizeof(shifted)) {
        memcpy(shifted + 1, buf, n);
        exercise(shifted + 1, n);
    }
    return 0;
}

int main(void)
{
    static const char *const fixtures[] = {
        "valid_device.desc",
        "valid_config_composite.desc",
        "string_ascii.desc",
        "string_unicode.desc",
        "langids.desc",
        "malformed/zero_length_config.desc",
        "malformed/one_byte_descriptor.desc",
        "malformed/truncated_device.desc",
        "malformed/bad_total_length.desc",
        "malformed/bad_total_small.desc",
        "malformed/duplicate_endpoint.desc",
        "malformed/missing_alt_zero.desc",
        "malformed/bad_endpoint.desc",
        "malformed/odd_string.desc",
        "malformed/lone_surrogate.desc",
        "malformed/embedded_nul.desc",
        "random/seed_0000.desc",
        "random/seed_0001.desc",
        "random/seed_0002.desc",
        "random/seed_0003.desc"
    };
    static uint8_t buf[1024];
    size_t i;
    unsigned int iterations = 30000u;
    unsigned int failures = 0u;

    for (i = 0; i < sizeof(fixtures) / sizeof(fixtures[0]); i++) {
        failures += (unsigned int)run_fixture(fixtures[i]);
    }

    for (i = 0; i < iterations; i++) {
        size_t len = (size_t)(rng_next() % (sizeof(buf) + 1u));
        size_t j;

        for (j = 0; j < len; j++) {
            buf[j] = (uint8_t)(rng_next() & 0xFFu);
        }
        exercise(buf, len);
    }

    if (failures != 0u) {
        printf("fuzz_usb_descriptor: %u fixture failure(s)\n", failures);
        return 1;
    }
    printf("fuzz_usb_descriptor: PASS (%u deterministic inputs)\n", iterations);
    return 0;
}

#endif /* BH_USB_FUZZ_LIBFUZZER */
