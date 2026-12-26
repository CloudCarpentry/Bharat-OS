// SPDX-License-Identifier: MIT
#include <stdio.h>
#include <string.h>

#include "usb_descriptor.h"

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

static size_t build_string(uint8_t *buf, const uint16_t *units, size_t count)
{
    size_t i;

    buf[0] = (uint8_t)(2u + (count * 2u));
    buf[1] = BH_USB_DESC_TYPE_STRING;
    for (i = 0; i < count; i++) {
        buf[2u + (i * 2u)] = (uint8_t)(units[i] & 0xFFu);
        buf[3u + (i * 2u)] = (uint8_t)((units[i] >> 8) & 0xFFu);
    }
    return 2u + (count * 2u);
}

static void test_ascii_decode(void)
{
    const uint16_t units[] = {'B', 'h', 'a', 'r', 'a', 't', '-', 'O', 'S'};
    uint8_t raw[32];
    size_t len = build_string(raw, units, 9);
    char out[32];
    size_t out_len = 999u;
    bh_usb_string_desc_t desc;

    memset(out, 0xAA, sizeof(out));
    CHECK_STATUS(bh_usb_string_decode_utf8(raw, len, out, sizeof(out), &out_len),
                 BH_USB_DESC_OK);
    CHECK(out_len == 9u);
    CHECK(strcmp(out, "Bharat-OS") == 0);
    CHECK(out[9] == '\0');

    memset(&desc, 0xAA, sizeof(desc));
    CHECK_STATUS(bh_usb_parse_string_desc(raw, len, &desc), BH_USB_DESC_OK);
    CHECK(desc.bLength == len);
    CHECK(desc.bDescriptorType == BH_USB_DESC_TYPE_STRING);
    CHECK(desc.utf16_units == 9u);
    CHECK(desc.utf16le == raw + 2);

    CHECK_STATUS(bh_usb_string_validate(raw, len, &out_len), BH_USB_DESC_OK);
    CHECK(out_len == 9u);
    CHECK_STATUS(bh_usb_string_validate(raw, len, NULL), BH_USB_DESC_OK);
}

static void test_unicode_decode(void)
{
    /* "A" + U+00E9 (e-acute) + U+20AC (euro) */
    const uint16_t units[] = {0x0041u, 0x00E9u, 0x20ACu};
    uint8_t raw[32];
    size_t len = build_string(raw, units, 3);
    char out[32];
    size_t out_len = 0;

    CHECK_STATUS(bh_usb_string_decode_utf8(raw, len, out, sizeof(out), &out_len),
                 BH_USB_DESC_OK);
    CHECK(out_len == 6u);
    CHECK((uint8_t)out[0] == 0x41u);
    CHECK((uint8_t)out[1] == 0xC3u);
    CHECK((uint8_t)out[2] == 0xA9u);
    CHECK((uint8_t)out[3] == 0xE2u);
    CHECK((uint8_t)out[4] == 0x82u);
    CHECK((uint8_t)out[5] == 0xACu);
    CHECK(out[6] == '\0');

    /* Surrogate pair U+1F600 (D83D DE00) -> F0 9F 98 80 */
    {
        const uint16_t emoji[] = {0xD83Du, 0xDE00u};
        len = build_string(raw, emoji, 2);
        CHECK_STATUS(bh_usb_string_validate(raw, len, NULL), BH_USB_DESC_OK);
        CHECK_STATUS(bh_usb_string_decode_utf8(raw, len, out, sizeof(out), &out_len),
                     BH_USB_DESC_OK);
        CHECK(out_len == 4u);
        CHECK((uint8_t)out[0] == 0xF0u);
        CHECK((uint8_t)out[1] == 0x9Fu);
        CHECK((uint8_t)out[2] == 0x98u);
        CHECK((uint8_t)out[3] == 0x80u);
    }

    /* Empty string: bLength 2, no code units. */
    {
        uint8_t empty[4] = {2, BH_USB_DESC_TYPE_STRING, 0xAA, 0xAA};
        CHECK_STATUS(bh_usb_string_decode_utf8(empty, 2, out, sizeof(out), &out_len),
                     BH_USB_DESC_OK);
        CHECK(out_len == 0u);
        CHECK(out[0] == '\0');
        CHECK_STATUS(bh_usb_string_validate(empty, 2, &out_len), BH_USB_DESC_OK);
        CHECK(out_len == 0u);
    }

    /* Maximum length: 126 code units (bLength 254). */
    {
        uint16_t max_units[BH_USB_DESC_MAX_STRING_UNITS];
        uint8_t max_raw[256];
        char max_out[BH_USB_DESC_MAX_STRING_UTF8_BYTES];
        size_t i;
        size_t max_len;

        for (i = 0; i < BH_USB_DESC_MAX_STRING_UNITS; i++) {
            max_units[i] = 0x0041u; /* 'A' */
        }
        max_len = build_string(max_raw, max_units, BH_USB_DESC_MAX_STRING_UNITS);
        CHECK(max_len == 254u);
        CHECK_STATUS(bh_usb_string_decode_utf8(max_raw, max_len, max_out,
                                               sizeof(max_out), &out_len),
                     BH_USB_DESC_OK);
        CHECK(out_len == BH_USB_DESC_MAX_STRING_UNITS);
        CHECK(max_out[BH_USB_DESC_MAX_STRING_UNITS] == '\0');
    }
}

static void test_invalid_utf16(void)
{
    uint8_t raw[256];
    uint16_t units[8];

    /* Truncated / zero / one-byte descriptors. */
    memset(raw, 0, sizeof(raw));
    raw[0] = 4;
    raw[1] = BH_USB_DESC_TYPE_STRING;
    CHECK_STATUS(bh_usb_string_validate(NULL, 4, NULL), BH_USB_DESC_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(bh_usb_string_validate(raw, 0, NULL), BH_USB_DESC_ERR_TRUNCATED);
    CHECK_STATUS(bh_usb_string_validate(raw, 1, NULL), BH_USB_DESC_ERR_TRUNCATED);
    CHECK_STATUS(bh_usb_string_validate(raw, 3, NULL), BH_USB_DESC_ERR_TRUNCATED);
    raw[0] = 0;
    CHECK_STATUS(bh_usb_string_validate(raw, sizeof(raw), NULL),
                 BH_USB_DESC_ERR_ZERO_LENGTH);
    raw[0] = 1;
    CHECK_STATUS(bh_usb_string_validate(raw, sizeof(raw), NULL),
                 BH_USB_DESC_ERR_INVALID_LENGTH);

    /* Wrong descriptor type. */
    raw[0] = 4;
    raw[1] = BH_USB_DESC_TYPE_DEVICE;
    CHECK_STATUS(bh_usb_string_validate(raw, 4, NULL), BH_USB_DESC_ERR_INVALID_TYPE);

    /* Odd bLength (3 and 5) is invalid for UTF-16LE. */
    raw[0] = 3;
    raw[1] = BH_USB_DESC_TYPE_STRING;
    CHECK_STATUS(bh_usb_string_validate(raw, 3, NULL),
                 BH_USB_DESC_ERR_INVALID_STRING);
    units[0] = 0x0041u;
    units[1] = 0x0042u;
    {
        size_t len = build_string(raw, units, 2);
        raw[0] = 5; /* odd */
        CHECK_STATUS(bh_usb_string_validate(raw, len, NULL),
                     BH_USB_DESC_ERR_INVALID_STRING);
    }

    /* Lone high surrogate at end. */
    units[0] = 0xD83Du;
    {
        size_t len = build_string(raw, units, 1);
        char junk[16];
        memset(junk, 0x11, sizeof(junk));
        CHECK_STATUS(bh_usb_string_validate(raw, len, NULL),
                     BH_USB_DESC_ERR_INVALID_STRING);
        CHECK_STATUS(bh_usb_string_decode_utf8(raw, len, junk, sizeof(junk), NULL),
                     BH_USB_DESC_ERR_INVALID_STRING);
        CHECK((uint8_t)junk[0] == 0x11u);
    }

    /* Lone low surrogate. */
    units[0] = 0xDC00u;
    {
        size_t len = build_string(raw, units, 1);
        CHECK_STATUS(bh_usb_string_validate(raw, len, NULL),
                     BH_USB_DESC_ERR_INVALID_STRING);
    }

    /* High surrogate followed by a non-low-surrogate unit. */
    units[0] = 0xD83Du;
    units[1] = 0x0041u;
    {
        size_t len = build_string(raw, units, 2);
        CHECK_STATUS(bh_usb_string_validate(raw, len, NULL),
                     BH_USB_DESC_ERR_INVALID_STRING);
    }

    /* High surrogate followed by another high surrogate. */
    units[0] = 0xD83Du;
    units[1] = 0xD83Du;
    {
        size_t len = build_string(raw, units, 2);
        CHECK_STATUS(bh_usb_string_validate(raw, len, NULL),
                     BH_USB_DESC_ERR_INVALID_STRING);
    }

    /* Embedded NUL code unit. */
    units[0] = 0x0041u;
    units[1] = 0x0000u;
    {
        size_t len = build_string(raw, units, 2);
        CHECK_STATUS(bh_usb_string_validate(raw, len, NULL),
                     BH_USB_DESC_ERR_INVALID_STRING);
    }

    /* bLength odd 255 (max byte value, odd). */
    raw[0] = 255;
    raw[1] = BH_USB_DESC_TYPE_STRING;
    CHECK_STATUS(bh_usb_string_validate(raw, 255, NULL),
                 BH_USB_DESC_ERR_INVALID_STRING);
}

static void test_output_capacity(void)
{
    const uint16_t units[] = {'A', 'B', 'C'};
    uint8_t raw[16];
    size_t len = build_string(raw, units, 3);
    char out[8];
    size_t out_len;

    /* Exact fit: 3 bytes + NUL == 4. */
    memset(out, 0x55, sizeof(out));
    CHECK_STATUS(bh_usb_string_decode_utf8(raw, len, out, 4, &out_len), BH_USB_DESC_OK);
    CHECK(out_len == 3u);
    CHECK(strcmp(out, "ABC") == 0);
    CHECK((uint8_t)out[4] == 0x55u); /* guard byte untouched */

    /* One byte too small: fails and does not write. */
    memset(out, 0x55, sizeof(out));
    out_len = 123u;
    CHECK_STATUS(bh_usb_string_decode_utf8(raw, len, out, 3, &out_len),
                 BH_USB_DESC_ERR_NO_SPACE);
    CHECK(out_len == 123u);
    CHECK((uint8_t)out[0] == 0x55u);
    CHECK((uint8_t)out[3] == 0x55u);

    /* Zero capacity. */
    CHECK_STATUS(bh_usb_string_decode_utf8(raw, len, out, 0, &out_len),
                 BH_USB_DESC_ERR_NO_SPACE);

    /* NULL output buffer. */
    CHECK_STATUS(bh_usb_string_decode_utf8(raw, len, NULL, 8, NULL),
                 BH_USB_DESC_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(bh_usb_string_validate(raw, len, NULL), BH_USB_DESC_OK);
    CHECK_STATUS(bh_usb_parse_string_desc(raw, len, NULL),
                 BH_USB_DESC_ERR_INVALID_ARGUMENT);
}

static void test_language_ids(void)
{
    uint8_t raw[256];
    uint16_t ids[4];
    size_t count = 0u;

    /* 0x0409 English (US), 0x0407 German */
    raw[0] = 6;
    raw[1] = BH_USB_DESC_TYPE_STRING;
    raw[2] = 0x09;
    raw[3] = 0x04;
    raw[4] = 0x07;
    raw[5] = 0x04;
    CHECK_STATUS(bh_usb_string_parse_langids(raw, 6, ids, 4, &count), BH_USB_DESC_OK);
    CHECK(count == 2u);
    CHECK(ids[0] == 0x0409u);
    CHECK(ids[1] == 0x0407u);

    /* Capacity query: one slot is not enough. */
    memset(ids, 0xAA, sizeof(ids));
    count = 0u;
    CHECK_STATUS(bh_usb_string_parse_langids(raw, 6, ids, 1, &count),
                 BH_USB_DESC_ERR_NO_SPACE);
    CHECK(count == 2u);
    CHECK(ids[0] == 0xAAAAu);

    /* NULL buffer with zero capacity reports NO_SPACE after validation. */
    count = 0u;
    CHECK_STATUS(bh_usb_string_parse_langids(raw, 6, NULL, 0, &count),
                 BH_USB_DESC_ERR_NO_SPACE);
    CHECK(count == 2u);

    /* No LANGIDs in string index 0. */
    raw[0] = 2;
    CHECK_STATUS(bh_usb_string_parse_langids(raw, 2, ids, 4, &count),
                 BH_USB_DESC_ERR_INVALID_STRING);

    /* Odd length. */
    raw[0] = 5;
    CHECK_STATUS(bh_usb_string_parse_langids(raw, 5, ids, 4, &count),
                 BH_USB_DESC_ERR_INVALID_STRING);

    /* Zero LANGID entry. */
    raw[0] = 4;
    raw[2] = 0x00;
    raw[3] = 0x00;
    CHECK_STATUS(bh_usb_string_parse_langids(raw, 4, ids, 4, &count),
                 BH_USB_DESC_ERR_INVALID_STRING);

    /* Wrong descriptor type and truncation. */
    raw[0] = 4;
    raw[1] = BH_USB_DESC_TYPE_DEVICE;
    raw[2] = 0x09;
    raw[3] = 0x04;
    CHECK_STATUS(bh_usb_string_parse_langids(raw, 4, ids, 4, &count),
                 BH_USB_DESC_ERR_INVALID_TYPE);
    raw[1] = BH_USB_DESC_TYPE_STRING;
    CHECK_STATUS(bh_usb_string_parse_langids(raw, 3, ids, 4, &count),
                 BH_USB_DESC_ERR_TRUNCATED);

    CHECK_STATUS(bh_usb_string_parse_langids(raw, 4, ids, 4, NULL),
                 BH_USB_DESC_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(bh_usb_string_parse_langids(raw, 4, NULL, 2, &count),
                 BH_USB_DESC_ERR_INVALID_ARGUMENT);

    /* Maximum number of language IDs: 126 (bLength 254). */
    {
        uint16_t many[BH_USB_DESC_MAX_STRING_UNITS];
        size_t i;
        size_t lens;

        raw[0] = 254;
        raw[1] = BH_USB_DESC_TYPE_STRING;
        for (i = 0; i < BH_USB_DESC_MAX_STRING_UNITS; i++) {
            raw[2u + (i * 2u)] = 0x09;
            raw[3u + (i * 2u)] = 0x04;
            many[i] = 0;
        }
        lens = 254u;
        CHECK_STATUS(bh_usb_string_parse_langids(raw, lens, many,
                                                 BH_USB_DESC_MAX_STRING_UNITS, &count),
                     BH_USB_DESC_OK);
        CHECK(count == BH_USB_DESC_MAX_STRING_UNITS);
        CHECK(many[0] == 0x0409u);
        CHECK(many[BH_USB_DESC_MAX_STRING_UNITS - 1u] == 0x0409u);
    }
}

static void test_unaligned_string(void)
{
    const uint16_t units[] = {'O', 'K'};
    uint8_t raw[16];
    uint8_t shifted[17];
    char out[8];
    size_t len = build_string(raw, units, 2);

    memset(shifted, 0xCC, sizeof(shifted));
    memcpy(shifted + 1, raw, len);
    CHECK_STATUS(bh_usb_string_decode_utf8(shifted + 1, len, out, sizeof(out), NULL),
                 BH_USB_DESC_OK);
    CHECK(strcmp(out, "OK") == 0);
}

int main(void)
{
    test_ascii_decode();
    test_unicode_decode();
    test_invalid_utf16();
    test_output_capacity();
    test_language_ids();
    test_unaligned_string();

    if (g_failures != 0) {
        printf("test_usb_string: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("test_usb_string: PASS\n");
    return 0;
}
