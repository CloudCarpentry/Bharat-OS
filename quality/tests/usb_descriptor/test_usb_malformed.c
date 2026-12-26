// SPDX-License-Identifier: MIT
#include <stdio.h>
#include <string.h>

#include "usb_descriptor.h"
#include "usb_descriptor_iterator.h"
#include "usb_classify.h"

static int g_failures;

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);               \
            g_failures++;                                                        \
        }                                                                        \
    } while (0)

#define CHECK_STATUS(expr, expected)                                             \
    do {                                                                         \
        bh_usb_desc_status_t s_ = (expr);                                        \
        if (s_ != (expected)) {                                                  \
            printf("FAIL %s:%d: %s returned %d (%s), expected %d (%s)\n",        \
                   __FILE__, __LINE__, #expr, (int)s_,                               \
                   bh_usb_desc_status_string(s_), (int)(expected),                  \
                   bh_usb_desc_status_string(expected));                            \
            g_failures++;                                                        \
        }                                                                        \
    } while (0)

#ifndef BH_USB_FIXTURE_DIR
#define BH_USB_FIXTURE_DIR "fixtures"
#endif

static size_t read_fixture(const char *relative_path, uint8_t *buf, size_t capacity)
{
    char path[1024];
    FILE *file;
    size_t n;

    if (snprintf(path, sizeof(path), "%s/%s", BH_USB_FIXTURE_DIR, relative_path) >=
        (int)sizeof(path)) {
        return (size_t)-1;
    }
    file = fopen(path, "rb");
    if (file == NULL) {
        printf("FAIL cannot open fixture %s\n", path);
        return (size_t)-1;
    }
    n = fread(buf, 1, capacity, file);
    if (ferror(file) != 0) {
        fclose(file);
        return (size_t)-1;
    }
    /* The fixture must fit; a larger file is an error. */
    if (n == capacity) {
        int extra = fgetc(file);
        if (extra != EOF) {
            fclose(file);
            return (size_t)-1;
        }
    }
    fclose(file);
    return n;
}

static int status_is_known(bh_usb_desc_status_t status)
{
    int value = (int)status;

    if (status == BH_USB_DESC_OK || status == BH_USB_DESC_END) {
        return 1;
    }
    return value >= -15 && value <= -1;
}

static void check_status_known(bh_usb_desc_status_t status, const char *what, int line)
{
    if (!status_is_known(status)) {
        printf("FAIL %s:%d: %s returned unknown status %d\n", __FILE__, line, what,
               (int)status);
        g_failures++;
    }
}

/*
 * Send one byte buffer through every public parser entry point.
 * Used for fixtures, unaligned inputs and pseudo-random data.
 */
static void exercise_all(const uint8_t *data, size_t len, int line)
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

    status = bh_usb_parse_descriptor_header(data, len, &view);
    check_status_known(status, "parse_descriptor_header", line);

    status = bh_usb_parse_device_desc(data, len, &dev);
    check_status_known(status, "parse_device_desc", line);
    if (status == BH_USB_DESC_OK) {
        status = bh_usb_classify_device(&dev, &class_info);
        check_status_known(status, "classify_device", line);
    }

    status = bh_usb_parse_config_desc(data, len, &cfg);
    check_status_known(status, "parse_config_desc", line);

    status = bh_usb_parse_interface_desc(data, len, &intf);
    check_status_known(status, "parse_interface_desc", line);
    if (status == BH_USB_DESC_OK) {
        status = bh_usb_classify_interface(&intf, &class_info);
        check_status_known(status, "classify_interface", line);
    }

    status = bh_usb_parse_endpoint_desc(data, len, &ep);
    check_status_known(status, "parse_endpoint_desc", line);

    status = bh_usb_parse_iad_desc(data, len, &iad);
    check_status_known(status, "parse_iad_desc", line);

    status = bh_usb_parse_string_desc(data, len, &str);
    check_status_known(status, "parse_string_desc", line);

    status = bh_usb_string_validate(data, len, &out_len);
    check_status_known(status, "string_validate", line);
    if (status == BH_USB_DESC_OK && out_len > BH_USB_DESC_MAX_STRING_UNITS) {
        printf("FAIL %s:%d: string unit count out of range\n", __FILE__, line);
        g_failures++;
    }

    memset(utf8, 0x55, sizeof(utf8));
    out_len = 0u;
    status = bh_usb_string_decode_utf8(data, len, utf8, sizeof(utf8), &out_len);
    check_status_known(status, "string_decode_utf8", line);
    if (status == BH_USB_DESC_OK) {
        if (out_len >= sizeof(utf8) || utf8[out_len] != '\0') {
            printf("FAIL %s:%d: invalid UTF-8 termination\n", __FILE__, line);
            g_failures++;
        }
    }

    status = bh_usb_string_decode_utf8(data, len, utf8, 3, &out_len);
    check_status_known(status, "string_decode_utf8_small", line);

    lang_count = 0u;
    status = bh_usb_string_parse_langids(data, len, langids,
                                         BH_USB_DESC_MAX_STRING_UNITS, &lang_count);
    check_status_known(status, "string_parse_langids", line);
    if (status == BH_USB_DESC_OK && (lang_count == 0u ||
                                     lang_count > BH_USB_DESC_MAX_STRING_UNITS)) {
        printf("FAIL %s:%d: language ID count out of range\n", __FILE__, line);
        g_failures++;
    }

    status = bh_usb_string_parse_langids(data, len, langids, 1, &lang_count);
    check_status_known(status, "string_parse_langids_small", line);

    status = bh_usb_validate_configuration(data, len, &summary);
    check_status_known(status, "validate_configuration", line);
    if (status == BH_USB_DESC_OK) {
        if (summary.total_descriptors >
                BH_USB_DESC_MAX_DESCRIPTORS_PER_CONFIGURATION ||
            summary.distinct_interfaces > BH_USB_DESC_MAX_INTERFACES ||
            summary.declared_interfaces > BH_USB_DESC_MAX_INTERFACES) {
            printf("FAIL %s:%d: configuration summary exceeds limits\n", __FILE__, line);
            g_failures++;
        }
    }

    status = bh_usb_descriptor_iter_init(&iter, data, len);
    check_status_known(status, "iter_init", line);
    if (status == BH_USB_DESC_OK) {
        unsigned int steps = 0u;
        for (;;) {
            status = bh_usb_descriptor_iter_next(&iter, &view);
            check_status_known(status, "iter_next", line);
            if (status != BH_USB_DESC_OK) {
                break;
            }
            steps++;
            if (steps > BH_USB_DESC_MAX_DESCRIPTORS_PER_CONFIGURATION + 2u) {
                printf("FAIL %s:%d: iterator did not terminate\n", __FILE__, line);
                g_failures++;
                break;
            }
        }
        if (iter.offset > len) {
            printf("FAIL %s:%d: iterator offset out of bounds\n", __FILE__, line);
            g_failures++;
        }
    }

    {
        uint8_t c = len > 0u ? data[0] : 0u;
        uint8_t s = len > 1u ? data[1] : 0u;
        uint8_t p = len > 2u ? data[2] : 0u;
        status = bh_usb_classify(c, s, p, &class_info);
        check_status_known(status, "classify", line);
    }
}

static void test_valid_fixtures(void)
{
    uint8_t buf[4096];
    size_t n;

    n = read_fixture("valid_device.desc", buf, sizeof(buf));
    CHECK(n == 18u);
    if (n == 18u) {
        bh_usb_device_desc_t dev;
        CHECK_STATUS(bh_usb_parse_device_desc(buf, n, &dev), BH_USB_DESC_OK);
        CHECK(dev.idVendor == 0x1234u);
        CHECK(dev.idProduct == 0x5678u);
        CHECK(dev.bNumConfigurations == 1u);
    }

    n = read_fixture("valid_config_composite.desc", buf, sizeof(buf));
    CHECK(n == 81u);
    if (n == 81u) {
        bh_usb_config_summary_t sum;
        bh_usb_descriptor_iter_t iter;
        bh_usb_descriptor_view_t view;
        bh_usb_class_category_t categories[3];
        unsigned int cat_count = 0u;

        CHECK_STATUS(bh_usb_validate_configuration(buf, n, &sum), BH_USB_DESC_OK);
        CHECK(sum.declared_interfaces == 2u);
        CHECK(sum.interface_descriptors == 3u);
        CHECK(sum.endpoints == 4u);
        CHECK(sum.interface_associations == 1u);

        CHECK_STATUS(bh_usb_descriptor_iter_init(&iter, buf, n), BH_USB_DESC_OK);
        while (bh_usb_descriptor_iter_next(&iter, &view) == BH_USB_DESC_OK) {
            if (view.bDescriptorType == BH_USB_DESC_TYPE_INTERFACE) {
                bh_usb_interface_desc_t intf;
                bh_usb_class_info_t info;
                CHECK_STATUS(bh_usb_parse_interface_desc(view.raw, view.raw_length, &intf),
                             BH_USB_DESC_OK);
                CHECK_STATUS(bh_usb_classify_interface(&intf, &info), BH_USB_DESC_OK);
                CHECK(!info.class_driver_implemented);
                if (cat_count < 3u) {
                    categories[cat_count] = info.category;
                }
                cat_count++;
            }
        }
        CHECK(cat_count == 3u);
        CHECK(categories[0] == BH_USB_CLASS_CATEGORY_HID);
        CHECK(categories[1] == BH_USB_CLASS_CATEGORY_HID);
        CHECK(categories[2] == BH_USB_CLASS_CATEGORY_MASS_STORAGE);
    }

    n = read_fixture("string_ascii.desc", buf, sizeof(buf));
    CHECK(n > 2u);
    if (n > 2u) {
        char out[64];
        size_t out_len = 0u;
        CHECK_STATUS(bh_usb_string_decode_utf8(buf, n, out, sizeof(out), &out_len),
                     BH_USB_DESC_OK);
        CHECK(strcmp(out, "Bharat-OS") == 0);
        CHECK(out_len == 9u);
    }

    n = read_fixture("string_unicode.desc", buf, sizeof(buf));
    CHECK(n > 2u);
    if (n > 2u) {
        char out[64];
        size_t out_len = 0u;
        static const uint8_t expected[] = {
            0x41u,
            0xC3u, 0xA9u,
            0xE2u, 0x82u, 0xACu,
            0xF0u, 0x9Fu, 0x98u, 0x80u
        };
        CHECK_STATUS(bh_usb_string_decode_utf8(buf, n, out, sizeof(out), &out_len),
                     BH_USB_DESC_OK);
        CHECK(out_len == sizeof(expected));
        CHECK(memcmp(out, expected, sizeof(expected)) == 0);
        CHECK(out[out_len] == '\0');
    }

    n = read_fixture("langids.desc", buf, sizeof(buf));
    CHECK(n == 6u);
    if (n == 6u) {
        uint16_t ids[4];
        size_t count = 0u;
        CHECK_STATUS(bh_usb_string_parse_langids(buf, n, ids, 4, &count),
                     BH_USB_DESC_OK);
        CHECK(count == 2u);
        CHECK(ids[0] == 0x0409u);
        CHECK(ids[1] == 0x0407u);
    }
}

static void check_malformed_fixture(const char *name, bh_usb_desc_status_t expected,
                                    unsigned int parser_kind)
{
    uint8_t buf[4096];
    uint8_t shifted[4098];
    size_t n = read_fixture(name, buf, sizeof(buf));
    bh_usb_desc_status_t status;
    bh_usb_desc_status_t shifted_status;

    CHECK(n != (size_t)-1);
    if (n == (size_t)-1) {
        return;
    }

    switch (parser_kind) {
    case 0: /* configuration bundle */
        status = bh_usb_validate_configuration(buf, n, NULL);
        CHECK_STATUS(status, expected);
        if (n + 1u <= sizeof(shifted)) {
            memcpy(shifted + 1, buf, n);
            shifted_status = bh_usb_validate_configuration(shifted + 1, n, NULL);
            CHECK_STATUS(shifted_status, expected);
        }
        break;
    case 1: /* device descriptor */
        status = bh_usb_parse_device_desc(buf, n, &(bh_usb_device_desc_t){0});
        CHECK_STATUS(status, expected);
        if (n + 1u <= sizeof(shifted)) {
            memcpy(shifted + 1, buf, n);
            shifted_status = bh_usb_parse_device_desc(shifted + 1, n,
                                                      &(bh_usb_device_desc_t){0});
            CHECK_STATUS(shifted_status, expected);
        }
        break;
    case 2: /* configuration descriptor */
        status = bh_usb_parse_config_desc(buf, n, &(bh_usb_config_desc_t){0});
        CHECK_STATUS(status, expected);
        if (n + 1u <= sizeof(shifted)) {
            memcpy(shifted + 1, buf, n);
            shifted_status = bh_usb_parse_config_desc(shifted + 1, n,
                                                      &(bh_usb_config_desc_t){0});
            CHECK_STATUS(shifted_status, expected);
        }
        break;
    case 3: /* string descriptor */
        status = bh_usb_string_validate(buf, n, NULL);
        CHECK_STATUS(status, expected);
        if (n + 1u <= sizeof(shifted)) {
            memcpy(shifted + 1, buf, n);
            shifted_status = bh_usb_string_validate(shifted + 1, n, NULL);
            CHECK_STATUS(shifted_status, expected);
        }
        break;
    case 4: /* iterator: first descriptor valid, then malformed */
    {
        bh_usb_descriptor_iter_t iter;
        bh_usb_descriptor_view_t view;
        CHECK_STATUS(bh_usb_descriptor_iter_init(&iter, buf, n), BH_USB_DESC_OK);
        CHECK_STATUS(bh_usb_descriptor_iter_next(&iter, &view), BH_USB_DESC_OK);
        status = bh_usb_descriptor_iter_next(&iter, &view);
        CHECK_STATUS(status, expected);
        /* The iterator must stay put on error. */
        CHECK(iter.offset == 2u);
        CHECK_STATUS(bh_usb_descriptor_iter_next(&iter, &view), expected);
        CHECK(iter.offset == 2u);
        break;
    }
    default:
        CHECK(0);
        break;
    }
}

static void test_malformed_fixtures(void)
{
    check_malformed_fixture("malformed/zero_length_config.desc",
                            BH_USB_DESC_ERR_ZERO_LENGTH, 0);
    check_malformed_fixture("malformed/one_byte_descriptor.desc",
                            BH_USB_DESC_ERR_INVALID_LENGTH, 4);
    check_malformed_fixture("malformed/truncated_device.desc",
                            BH_USB_DESC_ERR_TRUNCATED, 1);
    check_malformed_fixture("malformed/bad_total_length.desc",
                            BH_USB_DESC_ERR_LIMIT_EXCEEDED, 2);
    check_malformed_fixture("malformed/bad_total_small.desc",
                            BH_USB_DESC_ERR_INVALID_TOTAL_LENGTH, 2);
    check_malformed_fixture("malformed/duplicate_endpoint.desc",
                            BH_USB_DESC_ERR_DUPLICATE, 0);
    check_malformed_fixture("malformed/missing_alt_zero.desc",
                            BH_USB_DESC_ERR_INVALID_CONFIGURATION, 0);
    check_malformed_fixture("malformed/bad_endpoint.desc",
                            BH_USB_DESC_ERR_INVALID_FIELD, 0);
    check_malformed_fixture("malformed/odd_string.desc",
                            BH_USB_DESC_ERR_INVALID_STRING, 3);
    check_malformed_fixture("malformed/lone_surrogate.desc",
                            BH_USB_DESC_ERR_INVALID_STRING, 3);
    check_malformed_fixture("malformed/embedded_nul.desc",
                            BH_USB_DESC_ERR_INVALID_STRING, 3);
}

static void test_random_fixtures(void)
{
    static const char *const files[] = {
        "random/seed_0000.desc",
        "random/seed_0001.desc",
        "random/seed_0002.desc",
        "random/seed_0003.desc"
    };
    uint8_t buf[4096];
    size_t i;

    for (i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
        size_t n = read_fixture(files[i], buf, sizeof(buf));
        CHECK(n != (size_t)-1);
        if (n == (size_t)-1) {
            continue;
        }
        exercise_all(buf, n, __LINE__);
        if (n > 0u) {
            exercise_all(buf + 1, n - 1u, __LINE__);
        }
    }
}

static uint64_t rng_state = 0x9E3779B97F4A7C15ull;

static uint64_t rng_next(void)
{
    uint64_t x = rng_state;

    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    rng_state = x;
    return x;
}

static void test_deterministic_random(void)
{
    uint8_t buf[512];
    unsigned int iteration;

    /* Structured edge buffers: all zero, all ones, incrementing lengths. */
    for (iteration = 0; iteration <= sizeof(buf); iteration++) {
        memset(buf, 0x00, sizeof(buf));
        exercise_all(buf, iteration, __LINE__);
        memset(buf, 0xFF, sizeof(buf));
        exercise_all(buf, iteration, __LINE__);
        memset(buf, 0x00, sizeof(buf));
        if (iteration > 0u) {
            buf[0] = (uint8_t)(iteration & 0xFFu);
        }
        exercise_all(buf, iteration, __LINE__);
        if (iteration > 1u) {
            buf[0] = 2;
            buf[1] = (uint8_t)(iteration & 0xFFu);
        }
        exercise_all(buf, iteration, __LINE__);
    }

    /* Fixed-seed pseudo-random input: no crash, bounded statuses. */
    for (iteration = 0; iteration < 20000u; iteration++) {
        size_t len = (size_t)(rng_next() % (sizeof(buf) + 1u));
        size_t i;

        for (i = 0; i < len; i++) {
            buf[i] = (uint8_t)(rng_next() & 0xFFu);
        }
        exercise_all(buf, len, __LINE__);
    }

    /* Unaligned random input. */
    for (iteration = 0; iteration < 4000u; iteration++) {
        size_t len = (size_t)(rng_next() % (sizeof(buf) - 1u));
        size_t i;

        for (i = 0; i < len + 1u; i++) {
            buf[i] = (uint8_t)(rng_next() & 0xFFu);
        }
        exercise_all(buf + 1, len, __LINE__);
    }
}

static void test_growth_and_bounds(void)
{
    uint8_t raw[300];
    bh_usb_device_desc_t dev;
    bh_usb_config_desc_t cfg;
    bh_usb_endpoint_desc_t ep;
    bh_usb_descriptor_iter_t iter;
    bh_usb_descriptor_view_t view;

    /* A 255-byte bLength inside a short buffer is always truncated. */
    memset(raw, 0xFF, sizeof(raw));
    raw[0] = 255;
    raw[1] = 0x24;
    CHECK_STATUS(bh_usb_parse_descriptor_header(raw, 10, &view),
                 BH_USB_DESC_ERR_TRUNCATED);
    CHECK_STATUS(bh_usb_descriptor_iter_init(&iter, raw, 10), BH_USB_DESC_OK);
    CHECK_STATUS(bh_usb_descriptor_iter_next(&iter, &view),
                 BH_USB_DESC_ERR_TRUNCATED);

    /* Endpoint field values at the boundaries. */
    memset(raw, 0, sizeof(raw));
    raw[0] = 7;
    raw[1] = BH_USB_DESC_TYPE_ENDPOINT;
    raw[2] = 0x8F;
    raw[3] = 0x03;
    raw[4] = 0x00;
    raw[5] = 0x04; /* 1024 */
    raw[6] = 1;
    CHECK_STATUS(bh_usb_parse_endpoint_desc(raw, 7, &ep), BH_USB_DESC_OK);
    raw[5] = 0x04;
    raw[4] = 0x01; /* 1025 */
    CHECK_STATUS(bh_usb_parse_endpoint_desc(raw, 7, &ep),
                 BH_USB_DESC_ERR_INVALID_FIELD);

    /* Device descriptor with all fields 0xFF but valid framing. */
    memset(raw, 0xFF, 18);
    raw[0] = 18;
    raw[1] = BH_USB_DESC_TYPE_DEVICE;
    CHECK_STATUS(bh_usb_parse_device_desc(raw, 18, &dev),
                 BH_USB_DESC_ERR_UNSUPPORTED);

    /* Config descriptor with all fields 0xFF but valid framing. */
    memset(raw, 0xFF, 9);
    raw[0] = 9;
    raw[1] = BH_USB_DESC_TYPE_CONFIGURATION;
    CHECK_STATUS(bh_usb_parse_config_desc(raw, 9, &cfg),
                 BH_USB_DESC_ERR_LIMIT_EXCEEDED);
}

static void test_zero_length_no_loop(void)
{
    uint8_t zeroes[8] = {0};
    bh_usb_descriptor_iter_t iter;
    bh_usb_descriptor_view_t view;
    unsigned int round;

    CHECK_STATUS(bh_usb_descriptor_iter_init(&iter, zeroes, sizeof(zeroes)), BH_USB_DESC_OK);
    for (round = 0; round < 4u; round++) {
        CHECK_STATUS(bh_usb_descriptor_iter_next(&iter, &view),
                     BH_USB_DESC_ERR_ZERO_LENGTH);
        CHECK(iter.offset == 0u);
        CHECK(iter.count == 0u);
    }
    CHECK_STATUS(bh_usb_validate_configuration(zeroes, sizeof(zeroes), NULL),
                 BH_USB_DESC_ERR_ZERO_LENGTH);
}

int main(void)
{
    test_valid_fixtures();
    test_malformed_fixtures();
    test_random_fixtures();
    test_deterministic_random();
    test_growth_and_bounds();
    test_zero_length_no_loop();

    if (g_failures != 0) {
        printf("test_usb_malformed: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("test_usb_malformed: PASS\n");
    return 0;
}
