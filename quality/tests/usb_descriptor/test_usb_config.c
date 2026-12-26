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

static void build_valid_config(uint8_t d[9])
{
    d[0] = 9;      /* bLength */
    d[1] = 0x02;   /* CONFIGURATION */
    d[2] = 0x20;   /* wTotalLength 0x0020 */
    d[3] = 0x00;
    d[4] = 1;      /* bNumInterfaces */
    d[5] = 1;      /* bConfigurationValue */
    d[6] = 0;      /* iConfiguration */
    d[7] = 0x80;   /* bus powered, no remote wakeup */
    d[8] = 50;     /* 100 mA */
}

static void test_valid_config(void)
{
    uint8_t raw[9];
    bh_usb_config_desc_t cfg;

    build_valid_config(raw);
    memset(&cfg, 0xAA, sizeof(cfg));
    CHECK_STATUS(bh_usb_parse_config_desc(raw, sizeof(raw), &cfg), BH_USB_DESC_OK);
    CHECK(cfg.bLength == 9);
    CHECK(cfg.bDescriptorType == BH_USB_DESC_TYPE_CONFIGURATION);
    CHECK(cfg.wTotalLength == 0x0020);
    CHECK(cfg.bNumInterfaces == 1);
    CHECK(cfg.bConfigurationValue == 1);
    CHECK(cfg.iConfiguration == 0);
    CHECK(cfg.bmAttributes == 0x80);
    CHECK(cfg.bMaxPower == 50);
    CHECK(!cfg.is_self_powered);
    CHECK(!cfg.supports_remote_wakeup);

    /* Self-powered with remote wakeup. */
    raw[7] = 0xE0;
    raw[8] = 250;
    CHECK_STATUS(bh_usb_parse_config_desc(raw, sizeof(raw), &cfg), BH_USB_DESC_OK);
    CHECK(cfg.is_self_powered);
    CHECK(cfg.supports_remote_wakeup);
    CHECK(cfg.bMaxPower == 250);

    /* Remote wakeup only. */
    raw[7] = 0xA0;
    CHECK_STATUS(bh_usb_parse_config_desc(raw, sizeof(raw), &cfg), BH_USB_DESC_OK);
    CHECK(!cfg.is_self_powered);
    CHECK(cfg.supports_remote_wakeup);

    /* Maximum declared interface count. */
    raw[4] = BH_USB_DESC_MAX_INTERFACES;
    raw[2] = 0x00;
    raw[3] = 0x10; /* wTotalLength 0x1000 == max */
    CHECK_STATUS(bh_usb_parse_config_desc(raw, sizeof(raw), &cfg), BH_USB_DESC_OK);
    CHECK(cfg.bNumInterfaces == BH_USB_DESC_MAX_INTERFACES);
    CHECK(cfg.wTotalLength == 0x1000);
}

static void test_config_invalid_total_length(void)
{
    uint8_t raw[9];
    bh_usb_config_desc_t cfg;

    build_valid_config(raw);
    raw[2] = 8;
    raw[3] = 0;
    CHECK_STATUS(bh_usb_parse_config_desc(raw, sizeof(raw), &cfg),
                 BH_USB_DESC_ERR_INVALID_TOTAL_LENGTH);

    raw[2] = 0;
    raw[3] = 0;
    CHECK_STATUS(bh_usb_parse_config_desc(raw, sizeof(raw), &cfg),
                 BH_USB_DESC_ERR_INVALID_TOTAL_LENGTH);

    build_valid_config(raw);
    raw[2] = 0xFF;
    raw[3] = 0xFF; /* 65535 > parser limit */
    CHECK_STATUS(bh_usb_parse_config_desc(raw, sizeof(raw), &cfg),
                 BH_USB_DESC_ERR_LIMIT_EXCEEDED);

    build_valid_config(raw);
    raw[2] = (uint8_t)((BH_USB_DESC_MAX_CONFIGURATION_BYTES + 1u) & 0xFFu);
    raw[3] = (uint8_t)((BH_USB_DESC_MAX_CONFIGURATION_BYTES + 1u) >> 8);
    CHECK_STATUS(bh_usb_parse_config_desc(raw, sizeof(raw), &cfg),
                 BH_USB_DESC_ERR_LIMIT_EXCEEDED);
}

static void test_config_invalid_fields(void)
{
    uint8_t raw[9];
    bh_usb_config_desc_t cfg;

    build_valid_config(raw);
    raw[5] = 0; /* configuration value 0 is invalid */
    CHECK_STATUS(bh_usb_parse_config_desc(raw, sizeof(raw), &cfg),
                 BH_USB_DESC_ERR_INVALID_FIELD);

    build_valid_config(raw);
    raw[8] = 251;
    CHECK_STATUS(bh_usb_parse_config_desc(raw, sizeof(raw), &cfg),
                 BH_USB_DESC_ERR_INVALID_FIELD);

    build_valid_config(raw);
    raw[4] = 0;
    CHECK_STATUS(bh_usb_parse_config_desc(raw, sizeof(raw), &cfg),
                 BH_USB_DESC_ERR_INVALID_FIELD);

    build_valid_config(raw);
    raw[4] = BH_USB_DESC_MAX_INTERFACES + 1u;
    CHECK_STATUS(bh_usb_parse_config_desc(raw, sizeof(raw), &cfg),
                 BH_USB_DESC_ERR_LIMIT_EXCEEDED);

    build_valid_config(raw);
    raw[4] = 255;
    CHECK_STATUS(bh_usb_parse_config_desc(raw, sizeof(raw), &cfg),
                 BH_USB_DESC_ERR_LIMIT_EXCEEDED);
}

static void test_config_malformed_framing(void)
{
    uint8_t raw[9];
    bh_usb_config_desc_t cfg;

    build_valid_config(raw);

    CHECK_STATUS(bh_usb_parse_config_desc(NULL, sizeof(raw), &cfg),
                 BH_USB_DESC_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(bh_usb_parse_config_desc(raw, sizeof(raw), NULL),
                 BH_USB_DESC_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(bh_usb_parse_config_desc(raw, 0, &cfg), BH_USB_DESC_ERR_TRUNCATED);
    CHECK_STATUS(bh_usb_parse_config_desc(raw, 1, &cfg), BH_USB_DESC_ERR_TRUNCATED);
    CHECK_STATUS(bh_usb_parse_config_desc(raw, 8, &cfg), BH_USB_DESC_ERR_TRUNCATED);

    raw[0] = 0;
    CHECK_STATUS(bh_usb_parse_config_desc(raw, sizeof(raw), &cfg),
                 BH_USB_DESC_ERR_ZERO_LENGTH);
    raw[0] = 1;
    CHECK_STATUS(bh_usb_parse_config_desc(raw, sizeof(raw), &cfg),
                 BH_USB_DESC_ERR_INVALID_LENGTH);

    build_valid_config(raw);
    raw[1] = BH_USB_DESC_TYPE_DEVICE;
    CHECK_STATUS(bh_usb_parse_config_desc(raw, sizeof(raw), &cfg),
                 BH_USB_DESC_ERR_INVALID_TYPE);

    build_valid_config(raw);
    raw[0] = 10;
    CHECK_STATUS(bh_usb_parse_config_desc(raw, sizeof(raw), &cfg),
                 BH_USB_DESC_ERR_TRUNCATED);
    raw[0] = 8;
    CHECK_STATUS(bh_usb_parse_config_desc(raw, sizeof(raw), &cfg),
                 BH_USB_DESC_ERR_INVALID_LENGTH);

    /* Output untouched on failure. */
    build_valid_config(raw);
    raw[5] = 0;
    memset(&cfg, 0x11, sizeof(cfg));
    {
        bh_usb_config_desc_t copy;
        memcpy(&copy, &cfg, sizeof(copy));
        CHECK_STATUS(bh_usb_parse_config_desc(raw, sizeof(raw), &cfg),
                     BH_USB_DESC_ERR_INVALID_FIELD);
        CHECK(memcmp(&copy, &cfg, sizeof(copy)) == 0);
    }
}

static void test_config_unaligned(void)
{
    uint8_t raw[9];
    uint8_t shifted[10];
    bh_usb_config_desc_t cfg;

    build_valid_config(raw);
    raw[2] = 0x34;
    raw[3] = 0x02;
    memset(shifted, 0xA5, sizeof(shifted));
    memcpy(shifted + 1, raw, sizeof(raw));
    memset(&cfg, 0, sizeof(cfg));
    CHECK_STATUS(bh_usb_parse_config_desc(shifted + 1, sizeof(raw), &cfg), BH_USB_DESC_OK);
    CHECK(cfg.wTotalLength == 0x0234);
}

int main(void)
{
    test_valid_config();
    test_config_invalid_total_length();
    test_config_invalid_fields();
    test_config_malformed_framing();
    test_config_unaligned();

    if (g_failures != 0) {
        printf("test_usb_config: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("test_usb_config: PASS\n");
    return 0;
}
