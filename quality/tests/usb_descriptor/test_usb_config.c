// SPDX-License-Identifier: MIT
#include <stdio.h>
#include <string.h>

#include "usb_descriptor.h"
#include "usb_descriptor_iterator.h"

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

/* ---------------------------------------------------------------------- */
/* Configuration bundle validation helpers                                */
/* ---------------------------------------------------------------------- */

static void put_le16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static size_t put_config(uint8_t *buf, size_t off, uint8_t num_ifaces)
{
    buf[off + 0] = 9;
    buf[off + 1] = BH_USB_DESC_TYPE_CONFIGURATION;
    buf[off + 2] = 0;
    buf[off + 3] = 0;
    buf[off + 4] = num_ifaces;
    buf[off + 5] = 1;
    buf[off + 6] = 0;
    buf[off + 7] = 0x80;
    buf[off + 8] = 50;
    return off + 9u;
}

static size_t put_interface(uint8_t *buf, size_t off, uint8_t number, uint8_t alt,
                            uint8_t neps, uint8_t cls)
{
    buf[off + 0] = 9;
    buf[off + 1] = BH_USB_DESC_TYPE_INTERFACE;
    buf[off + 2] = number;
    buf[off + 3] = alt;
    buf[off + 4] = neps;
    buf[off + 5] = cls;
    buf[off + 6] = 0x01;
    buf[off + 7] = 0x01;
    buf[off + 8] = 0;
    return off + 9u;
}

static size_t put_endpoint(uint8_t *buf, size_t off, uint8_t addr, uint8_t attr,
                           uint16_t mps, uint8_t interval)
{
    buf[off + 0] = 7;
    buf[off + 1] = BH_USB_DESC_TYPE_ENDPOINT;
    buf[off + 2] = addr;
    buf[off + 3] = attr;
    put_le16(buf + off + 4u, mps);
    buf[off + 6] = interval;
    return off + 7u;
}

static size_t put_iad(uint8_t *buf, size_t off, uint8_t first, uint8_t count)
{
    buf[off + 0] = 8;
    buf[off + 1] = BH_USB_DESC_TYPE_INTERFACE_ASSOCIATION;
    buf[off + 2] = first;
    buf[off + 3] = count;
    buf[off + 4] = 0xEF;
    buf[off + 5] = 0x02;
    buf[off + 6] = 0x01;
    buf[off + 7] = 0;
    return off + 8u;
}

static size_t put_raw(uint8_t *buf, size_t off, uint8_t len, uint8_t type)
{
    uint8_t i;

    buf[off] = len;
    buf[off + 1u] = type;
    for (i = 2u; i < len; i++) {
        buf[off + i] = 0;
    }
    return off + (size_t)len;
}

static void finish_config(uint8_t *buf, size_t total)
{
    put_le16(buf + 2u, (uint16_t)total);
}

/* Composite composite: 2 interfaces, interface 0 has alt 0 and alt 1. */
static size_t build_composite(uint8_t *buf)
{
    size_t off = 0;

    off = put_config(buf, off, 2);
    off = put_interface(buf, off, 0, 0, 1, 0x03); /* HID alt 0 */
    off = put_endpoint(buf, off, 0x81, 0x03, 8, 10);
    off = put_interface(buf, off, 0, 1, 2, 0x03); /* HID alt 1 */
    off = put_endpoint(buf, off, 0x81, 0x03, 16, 10);
    off = put_endpoint(buf, off, 0x02, 0x03, 8, 10);
    off = put_interface(buf, off, 1, 0, 1, 0x08); /* mass storage */
    off = put_endpoint(buf, off, 0x82, 0x02, 512, 0);
    off = put_iad(buf, off, 0, 2);
    off = put_raw(buf, off, 5, 0x24); /* class-specific */
    off = put_raw(buf, off, 4, 0xFF); /* vendor-specific */
    finish_config(buf, off);
    return off;
}

static void test_validate_composite(void)
{
    uint8_t buf[128];
    uint8_t shifted[132];
    uint8_t padded[160];
    bh_usb_config_summary_t sum;
    bh_usb_config_summary_t untouched;
    size_t total = build_composite(buf);

    CHECK(total == 81);
    memset(&sum, 0xAA, sizeof(sum));
    CHECK_STATUS(bh_usb_validate_configuration(buf, total, &sum), BH_USB_DESC_OK);
    CHECK(sum.wTotalLength == (uint16_t)total);
    CHECK(sum.declared_interfaces == 2);
    CHECK(sum.distinct_interfaces == 2);
    CHECK(sum.interface_descriptors == 3);
    CHECK(sum.endpoints == 4);
    CHECK(sum.interface_associations == 1);
    CHECK(sum.unknown_descriptors == 2);
    CHECK(sum.total_descriptors == 11);

    /* Summary is optional. */
    CHECK_STATUS(bh_usb_validate_configuration(buf, total, NULL), BH_USB_DESC_OK);

    /* Trailing bytes after wTotalLength are ignored. */
    memset(padded, 0xEE, sizeof(padded));
    memcpy(padded, buf, total);
    CHECK_STATUS(bh_usb_validate_configuration(padded, sizeof(padded), NULL),
                 BH_USB_DESC_OK);

    /* Truncated by one byte. */
    CHECK_STATUS(bh_usb_validate_configuration(buf, total - 1u, NULL),
                 BH_USB_DESC_ERR_TRUNCATED);
    CHECK_STATUS(bh_usb_validate_configuration(buf, 0, NULL),
                 BH_USB_DESC_ERR_TRUNCATED);
    CHECK_STATUS(bh_usb_validate_configuration(NULL, total, NULL),
                 BH_USB_DESC_ERR_INVALID_ARGUMENT);

    /* Unaligned bundle. */
    memset(shifted, 0xCC, sizeof(shifted));
    memcpy(shifted + 1, buf, total);
    memset(&sum, 0, sizeof(sum));
    CHECK_STATUS(bh_usb_validate_configuration(shifted + 1, total, &sum),
                 BH_USB_DESC_OK);
    CHECK(sum.endpoints == 4);

    /* Output untouched on failure. */
    memset(&untouched, 0x33, sizeof(untouched));
    sum = untouched;
    CHECK_STATUS(bh_usb_validate_configuration(buf, total - 1u, &sum),
                 BH_USB_DESC_ERR_TRUNCATED);
    CHECK(memcmp(&sum, &untouched, sizeof(sum)) == 0);
}

static void test_alternate_setting_association(void)
{
    uint8_t buf[128];
    bh_usb_descriptor_iter_t iter;
    bh_usb_descriptor_view_t view;
    size_t total = build_composite(buf);
    uint8_t cur_iface = 0xFFu;
    uint8_t cur_alt = 0xFFu;
    unsigned int if0_alt0 = 0;
    unsigned int if0_alt1 = 0;
    unsigned int if1_alt0 = 0;

    CHECK_STATUS(bh_usb_descriptor_iter_init(&iter, buf, total), BH_USB_DESC_OK);
    CHECK_STATUS(bh_usb_descriptor_iter_next(&iter, &view), BH_USB_DESC_OK);
    CHECK(view.bDescriptorType == BH_USB_DESC_TYPE_CONFIGURATION);

    for (;;) {
        bh_usb_desc_status_t st = bh_usb_descriptor_iter_next(&iter, &view);
        if (st == BH_USB_DESC_END) {
            break;
        }
        CHECK_STATUS(st, BH_USB_DESC_OK);
        if (view.bDescriptorType == BH_USB_DESC_TYPE_INTERFACE) {
            bh_usb_interface_desc_t intf;
            CHECK_STATUS(bh_usb_parse_interface_desc(view.raw, view.raw_length, &intf),
                         BH_USB_DESC_OK);
            cur_iface = intf.bInterfaceNumber;
            cur_alt = intf.bAlternateSetting;
        } else if (view.bDescriptorType == BH_USB_DESC_TYPE_ENDPOINT) {
            bh_usb_endpoint_desc_t ep;
            CHECK_STATUS(bh_usb_parse_endpoint_desc(view.raw, view.raw_length, &ep),
                         BH_USB_DESC_OK);
            if (cur_iface == 0u && cur_alt == 0u) {
                CHECK(if0_alt0 == 0u && ep.bEndpointAddress == 0x81);
                if0_alt0++;
            } else if (cur_iface == 0u && cur_alt == 1u) {
                if (if0_alt1 == 0u) {
                    CHECK(ep.bEndpointAddress == 0x81);
                } else {
                    CHECK(if0_alt1 == 1u && ep.bEndpointAddress == 0x02);
                }
                if0_alt1++;
            } else if (cur_iface == 1u && cur_alt == 0u) {
                CHECK(if1_alt0 == 0u && ep.bEndpointAddress == 0x82);
                CHECK(ep.transfer_type == BH_USB_TRANSFER_BULK);
                if1_alt0++;
            } else {
                CHECK(0);
            }
        }
    }
    CHECK(if0_alt0 == 1u);
    CHECK(if0_alt1 == 2u);
    CHECK(if1_alt0 == 1u);
}

static void test_validate_simple_valid(void)
{
    uint8_t buf[512];
    bh_usb_config_summary_t sum;
    size_t off;
    unsigned int i;

    /* One interface with no endpoints. */
    off = put_config(buf, 0, 1);
    off = put_interface(buf, off, 0, 0, 0, 0x03);
    finish_config(buf, off);
    CHECK_STATUS(bh_usb_validate_configuration(buf, off, &sum), BH_USB_DESC_OK);
    CHECK(sum.endpoints == 0);
    CHECK(sum.interface_descriptors == 1);
    CHECK(sum.unknown_descriptors == 0);

    /* Same endpoint address reused by alternate settings is allowed. */
    off = put_config(buf, 0, 1);
    off = put_interface(buf, off, 0, 0, 1, 0x03);
    off = put_endpoint(buf, off, 0x81, 0x03, 8, 10);
    off = put_interface(buf, off, 0, 1, 1, 0x03);
    off = put_endpoint(buf, off, 0x81, 0x03, 16, 10);
    finish_config(buf, off);
    CHECK_STATUS(bh_usb_validate_configuration(buf, off, &sum), BH_USB_DESC_OK);
    CHECK(sum.interface_descriptors == 2);
    CHECK(sum.endpoints == 2);

    /* Exactly the maximum descriptor count is accepted. */
    off = put_config(buf, 0, 1);
    off = put_interface(buf, off, 0, 0, 0, 0x03);
    for (i = 0; i < BH_USB_DESC_MAX_DESCRIPTORS_PER_CONFIGURATION - 2u; i++) {
        off = put_raw(buf, off, 2, 0x99);
    }
    finish_config(buf, off);
    CHECK_STATUS(bh_usb_validate_configuration(buf, off, &sum), BH_USB_DESC_OK);
    CHECK(sum.total_descriptors == BH_USB_DESC_MAX_DESCRIPTORS_PER_CONFIGURATION);
}

static void test_validate_interface_errors(void)
{
    uint8_t buf[256];
    bh_usb_config_summary_t sum;
    size_t off;
    unsigned int alt;

    /* No interface despite declared count. */
    off = put_config(buf, 0, 1);
    finish_config(buf, off);
    CHECK_STATUS(bh_usb_validate_configuration(buf, off, &sum),
                 BH_USB_DESC_ERR_INVALID_CONFIGURATION);

    /* Interface number outside declared range. */
    off = put_config(buf, 0, 1);
    off = put_interface(buf, off, 1, 0, 0, 0x03);
    finish_config(buf, off);
    CHECK_STATUS(bh_usb_validate_configuration(buf, off, &sum),
                 BH_USB_DESC_ERR_INVALID_CONFIGURATION);

    /* Declared 2 interfaces, only interface 0 present. */
    off = put_config(buf, 0, 2);
    off = put_interface(buf, off, 0, 0, 0, 0x03);
    finish_config(buf, off);
    CHECK_STATUS(bh_usb_validate_configuration(buf, off, &sum),
                 BH_USB_DESC_ERR_INVALID_CONFIGURATION);

    /* Alternate setting 0 missing. */
    off = put_config(buf, 0, 1);
    off = put_interface(buf, off, 0, 1, 0, 0x03);
    finish_config(buf, off);
    CHECK_STATUS(bh_usb_validate_configuration(buf, off, &sum),
                 BH_USB_DESC_ERR_INVALID_CONFIGURATION);

    /* Duplicate (interface, alternate setting) pair. */
    off = put_config(buf, 0, 1);
    off = put_interface(buf, off, 0, 0, 0, 0x03);
    off = put_interface(buf, off, 0, 0, 0, 0x03);
    finish_config(buf, off);
    CHECK_STATUS(bh_usb_validate_configuration(buf, off, &sum),
                 BH_USB_DESC_ERR_DUPLICATE);

    /* Too many alternate settings for one interface. */
    off = put_config(buf, 0, 1);
    for (alt = 0; alt <= BH_USB_DESC_MAX_ALT_SETTINGS; alt++) {
        off = put_interface(buf, off, 0, (uint8_t)alt, 0, 0x03);
    }
    finish_config(buf, off);
    CHECK_STATUS(bh_usb_validate_configuration(buf, off, &sum),
                 BH_USB_DESC_ERR_LIMIT_EXCEEDED);

    /* wTotalLength cuts off the interface descriptors. */
    off = put_config(buf, 0, 1);
    off = put_interface(buf, off, 0, 0, 0, 0x03);
    finish_config(buf, 9);
    CHECK_STATUS(bh_usb_validate_configuration(buf, off, &sum),
                 BH_USB_DESC_ERR_INVALID_CONFIGURATION);
}

static void test_validate_endpoint_errors(void)
{
    uint8_t buf[256];
    bh_usb_config_summary_t sum;
    size_t off;

    /* Duplicate endpoint address in one alternate setting. */
    off = put_config(buf, 0, 1);
    off = put_interface(buf, off, 0, 0, 2, 0x03);
    off = put_endpoint(buf, off, 0x81, 0x03, 8, 10);
    off = put_endpoint(buf, off, 0x81, 0x03, 8, 10);
    finish_config(buf, off);
    CHECK_STATUS(bh_usb_validate_configuration(buf, off, &sum),
                 BH_USB_DESC_ERR_DUPLICATE);

    /* Same endpoint address in two different interfaces. */
    off = put_config(buf, 0, 2);
    off = put_interface(buf, off, 0, 0, 1, 0x03);
    off = put_endpoint(buf, off, 0x81, 0x03, 8, 10);
    off = put_interface(buf, off, 1, 0, 1, 0x03);
    off = put_endpoint(buf, off, 0x81, 0x03, 8, 10);
    finish_config(buf, off);
    CHECK_STATUS(bh_usb_validate_configuration(buf, off, &sum),
                 BH_USB_DESC_ERR_DUPLICATE);

    /* Opposite direction with the same endpoint number is allowed. */
    off = put_config(buf, 0, 1);
    off = put_interface(buf, off, 0, 0, 2, 0x03);
    off = put_endpoint(buf, off, 0x81, 0x03, 8, 10);
    off = put_endpoint(buf, off, 0x01, 0x03, 8, 10);
    finish_config(buf, off);
    CHECK_STATUS(bh_usb_validate_configuration(buf, off, &sum), BH_USB_DESC_OK);
    CHECK(sum.endpoints == 2);

    /* Fewer endpoints than declared. */
    off = put_config(buf, 0, 1);
    off = put_interface(buf, off, 0, 0, 1, 0x03);
    finish_config(buf, off);
    CHECK_STATUS(bh_usb_validate_configuration(buf, off, &sum),
                 BH_USB_DESC_ERR_INVALID_CONFIGURATION);

    /* More endpoints than declared. */
    off = put_config(buf, 0, 1);
    off = put_interface(buf, off, 0, 0, 1, 0x03);
    off = put_endpoint(buf, off, 0x81, 0x03, 8, 10);
    off = put_endpoint(buf, off, 0x82, 0x03, 8, 10);
    finish_config(buf, off);
    CHECK_STATUS(bh_usb_validate_configuration(buf, off, &sum),
                 BH_USB_DESC_ERR_INVALID_CONFIGURATION);

    /* Endpoint before any interface descriptor. */
    off = put_config(buf, 0, 1);
    off = put_endpoint(buf, off, 0x81, 0x03, 8, 10);
    off = put_interface(buf, off, 0, 0, 0, 0x03);
    finish_config(buf, off);
    CHECK_STATUS(bh_usb_validate_configuration(buf, off, &sum),
                 BH_USB_DESC_ERR_INVALID_CONFIGURATION);

    /* Invalid endpoint descriptor fails with its own error. */
    off = put_config(buf, 0, 1);
    off = put_interface(buf, off, 0, 0, 1, 0x03);
    off = put_endpoint(buf, off, 0x00, 0x03, 8, 10);
    finish_config(buf, off);
    CHECK_STATUS(bh_usb_validate_configuration(buf, off, &sum),
                 BH_USB_DESC_ERR_INVALID_FIELD);
}

static void test_validate_iad_errors(void)
{
    uint8_t buf[256];
    bh_usb_config_summary_t sum;
    size_t off;
    unsigned int i;

    /* IAD covers more interfaces than the configuration declares. */
    off = put_config(buf, 0, 1);
    off = put_interface(buf, off, 0, 0, 0, 0x03);
    off = put_iad(buf, off, 0, 2);
    finish_config(buf, off);
    CHECK_STATUS(bh_usb_validate_configuration(buf, off, &sum),
                 BH_USB_DESC_ERR_INVALID_CONFIGURATION);

    /* IAD with zero interfaces. */
    off = put_config(buf, 0, 1);
    off = put_interface(buf, off, 0, 0, 0, 0x03);
    off = put_iad(buf, off, 0, 0);
    finish_config(buf, off);
    CHECK_STATUS(bh_usb_validate_configuration(buf, off, &sum),
                 BH_USB_DESC_ERR_INVALID_FIELD);

    /* Too many IADs. */
    off = put_config(buf, 0, 1);
    off = put_interface(buf, off, 0, 0, 0, 0x03);
    for (i = 0; i <= BH_USB_DESC_MAX_INTERFACE_ASSOCIATIONS; i++) {
        off = put_iad(buf, off, 0, 1);
    }
    finish_config(buf, off);
    CHECK_STATUS(bh_usb_validate_configuration(buf, off, &sum),
                 BH_USB_DESC_ERR_LIMIT_EXCEEDED);

    /* IAD with a first interface outside the range. */
    off = put_config(buf, 0, 1);
    off = put_interface(buf, off, 0, 0, 0, 0x03);
    off = put_iad(buf, off, 1, 1);
    finish_config(buf, off);
    CHECK_STATUS(bh_usb_validate_configuration(buf, off, &sum),
                 BH_USB_DESC_ERR_INVALID_CONFIGURATION);
}

static void test_validate_unknown_and_limits(void)
{
    uint8_t buf[512];
    bh_usb_config_summary_t sum;
    size_t off;
    unsigned int i;

    /* Unknown descriptor with bLength 0 is rejected. */
    off = put_config(buf, 0, 1);
    off = put_interface(buf, off, 0, 0, 0, 0x03);
    buf[off] = 0;
    buf[off + 1u] = 0x99;
    off += 2;
    finish_config(buf, off);
    CHECK_STATUS(bh_usb_validate_configuration(buf, off, &sum),
                 BH_USB_DESC_ERR_ZERO_LENGTH);

    /* Unknown descriptor with bLength 1 is rejected. */
    off = put_config(buf, 0, 1);
    off = put_interface(buf, off, 0, 0, 0, 0x03);
    buf[off] = 1;
    buf[off + 1u] = 0x99;
    off += 2;
    finish_config(buf, off);
    CHECK_STATUS(bh_usb_validate_configuration(buf, off, &sum),
                 BH_USB_DESC_ERR_INVALID_LENGTH);

    /* Unknown descriptor that claims more bytes than remain. */
    off = put_config(buf, 0, 1);
    off = put_interface(buf, off, 0, 0, 0, 0x03);
    buf[off] = 20;
    buf[off + 1u] = 0x99;
    off += 3;
    finish_config(buf, off);
    CHECK_STATUS(bh_usb_validate_configuration(buf, off, &sum),
                 BH_USB_DESC_ERR_TRUNCATED);

    /* A second configuration descriptor inside the bundle. */
    off = put_config(buf, 0, 1);
    off = put_interface(buf, off, 0, 0, 0, 0x03);
    off = put_config(buf, off, 1);
    finish_config(buf, off);
    CHECK_STATUS(bh_usb_validate_configuration(buf, off, &sum),
                 BH_USB_DESC_ERR_INVALID_CONFIGURATION);

    /* A device descriptor inside the bundle. */
    off = put_config(buf, 0, 1);
    off = put_interface(buf, off, 0, 0, 0, 0x03);
    off = put_raw(buf, off, 18, BH_USB_DESC_TYPE_DEVICE);
    finish_config(buf, off);
    CHECK_STATUS(bh_usb_validate_configuration(buf, off, &sum),
                 BH_USB_DESC_ERR_INVALID_CONFIGURATION);

    /* One descriptor above the count limit. */
    off = put_config(buf, 0, 1);
    off = put_interface(buf, off, 0, 0, 0, 0x03);
    for (i = 0; i < BH_USB_DESC_MAX_DESCRIPTORS_PER_CONFIGURATION - 1u; i++) {
        off = put_raw(buf, off, 2, 0x99);
    }
    finish_config(buf, off);
    CHECK_STATUS(bh_usb_validate_configuration(buf, off, &sum),
                 BH_USB_DESC_ERR_LIMIT_EXCEEDED);

    /* Class-specific and vendor descriptors are skipped and counted. */
    off = put_config(buf, 0, 1);
    off = put_interface(buf, off, 0, 0, 0, 0x24);
    off = put_raw(buf, off, 5, 0x24);
    off = put_raw(buf, off, 6, 0xFF);
    off = put_raw(buf, off, 3, 0x7F);
    finish_config(buf, off);
    CHECK_STATUS(bh_usb_validate_configuration(buf, off, &sum), BH_USB_DESC_OK);
    CHECK(sum.unknown_descriptors == 3);
    CHECK(sum.total_descriptors == 5);

    /* Output untouched on failure. */
    off = put_config(buf, 0, 1);
    finish_config(buf, off);
    memset(&sum, 0x77, sizeof(sum));
    {
        bh_usb_config_summary_t copy = sum;
        CHECK_STATUS(bh_usb_validate_configuration(buf, off, &sum),
                     BH_USB_DESC_ERR_INVALID_CONFIGURATION);
        CHECK(memcmp(&copy, &sum, sizeof(copy)) == 0);
    }
}

int main(void)
{
    test_valid_config();
    test_config_invalid_total_length();
    test_config_invalid_fields();
    test_config_malformed_framing();
    test_config_unaligned();
    test_validate_composite();
    test_alternate_setting_association();
    test_validate_simple_valid();
    test_validate_interface_errors();
    test_validate_endpoint_errors();
    test_validate_iad_errors();
    test_validate_unknown_and_limits();

    if (g_failures != 0) {
        printf("test_usb_config: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("test_usb_config: PASS\n");
    return 0;
}
