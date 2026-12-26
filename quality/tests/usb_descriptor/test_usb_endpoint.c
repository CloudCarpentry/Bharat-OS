// SPDX-License-Identifier: MIT
#include <stdio.h>
#include <string.h>

#ifdef BH_USB_HAVE_PTHREADS
#include <pthread.h>
#endif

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

static void put_le16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void build_endpoint(uint8_t d[7], uint8_t addr, uint8_t attr, uint16_t mps,
                           uint8_t interval)
{
    d[0] = 7;
    d[1] = BH_USB_DESC_TYPE_ENDPOINT;
    d[2] = addr;
    d[3] = attr;
    put_le16(d + 4, mps);
    d[6] = interval;
}

static void build_interface(uint8_t d[9], uint8_t number, uint8_t alt, uint8_t neps,
                            uint8_t cls, uint8_t sub, uint8_t proto)
{
    d[0] = 9;
    d[1] = BH_USB_DESC_TYPE_INTERFACE;
    d[2] = number;
    d[3] = alt;
    d[4] = neps;
    d[5] = cls;
    d[6] = sub;
    d[7] = proto;
    d[8] = 0;
}

static void build_iad(uint8_t d[8], uint8_t first, uint8_t count, uint8_t cls,
                      uint8_t sub, uint8_t proto)
{
    d[0] = 8;
    d[1] = BH_USB_DESC_TYPE_INTERFACE_ASSOCIATION;
    d[2] = first;
    d[3] = count;
    d[4] = cls;
    d[5] = sub;
    d[6] = proto;
    d[7] = 0;
}

static void test_valid_endpoints(void)
{
    uint8_t raw[7];
    bh_usb_endpoint_desc_t ep;

    /* Bulk IN, 512-byte packets, interval 0. */
    build_endpoint(raw, 0x81, 0x02, 512, 0);
    memset(&ep, 0xAA, sizeof(ep));
    CHECK_STATUS(bh_usb_parse_endpoint_desc(raw, sizeof(raw), &ep), BH_USB_DESC_OK);
    CHECK(ep.bLength == 7);
    CHECK(ep.bDescriptorType == BH_USB_DESC_TYPE_ENDPOINT);
    CHECK(ep.bEndpointAddress == 0x81);
    CHECK(ep.is_in);
    CHECK(ep.endpoint_number == 1);
    CHECK(ep.transfer_type == BH_USB_TRANSFER_BULK);
    CHECK(ep.max_packet_size == 512);
    CHECK(ep.additional_transactions == 0);
    CHECK(ep.bInterval == 0);

    /* Interrupt OUT, 64-byte packets. */
    build_endpoint(raw, 0x02, 0x03, 64, 10);
    CHECK_STATUS(bh_usb_parse_endpoint_desc(raw, sizeof(raw), &ep), BH_USB_DESC_OK);
    CHECK(!ep.is_in);
    CHECK(ep.endpoint_number == 2);
    CHECK(ep.transfer_type == BH_USB_TRANSFER_INTERRUPT);
    CHECK(ep.max_packet_size == 64);
    CHECK(ep.bInterval == 10);

    /* High-speed interrupt IN with 2 additional transactions. */
    build_endpoint(raw, 0x8F, 0x03, (uint16_t)(1024u | (2u << 11)), 4);
    CHECK_STATUS(bh_usb_parse_endpoint_desc(raw, sizeof(raw), &ep), BH_USB_DESC_OK);
    CHECK(ep.endpoint_number == 15);
    CHECK(ep.is_in);
    CHECK(ep.max_packet_size == 1024);
    CHECK(ep.additional_transactions == 2);
    CHECK(ep.bInterval == 4);

    /* Isochronous IN, asynchronous sync, data usage. */
    build_endpoint(raw, 0x83, (uint8_t)(0x01u | (1u << 2)), 192, 1);
    CHECK_STATUS(bh_usb_parse_endpoint_desc(raw, sizeof(raw), &ep), BH_USB_DESC_OK);
    CHECK(ep.transfer_type == BH_USB_TRANSFER_ISOCHRONOUS);
    CHECK(ep.sync_type == 1);
    CHECK(ep.usage_type == 0);
    CHECK(ep.max_packet_size == 192);

    /* Isochronous OUT, adaptive sync, feedback usage. */
    build_endpoint(raw, 0x04, (uint8_t)(0x01u | (2u << 2) | (1u << 4)), 512, 8);
    CHECK_STATUS(bh_usb_parse_endpoint_desc(raw, sizeof(raw), &ep), BH_USB_DESC_OK);
    CHECK(ep.transfer_type == BH_USB_TRANSFER_ISOCHRONOUS);
    CHECK(ep.sync_type == 2);
    CHECK(ep.usage_type == 1);
    CHECK(!ep.is_in);
}

static void test_invalid_endpoint_address(void)
{
    uint8_t raw[7];
    bh_usb_endpoint_desc_t ep;

    build_endpoint(raw, 0x81, 0x02, 64, 0);
    raw[2] = 0x00; /* endpoint number 0 */
    CHECK_STATUS(bh_usb_parse_endpoint_desc(raw, sizeof(raw), &ep),
                 BH_USB_DESC_ERR_INVALID_FIELD);

    build_endpoint(raw, 0x81, 0x02, 64, 0);
    raw[2] = 0x80; /* IN endpoint 0 */
    CHECK_STATUS(bh_usb_parse_endpoint_desc(raw, sizeof(raw), &ep),
                 BH_USB_DESC_ERR_INVALID_FIELD);

    build_endpoint(raw, 0x81, 0x02, 64, 0);
    raw[2] = 0x11; /* reserved bits 6..4 set */
    CHECK_STATUS(bh_usb_parse_endpoint_desc(raw, sizeof(raw), &ep),
                 BH_USB_DESC_ERR_INVALID_FIELD);

    build_endpoint(raw, 0x81, 0x02, 64, 0);
    raw[2] = 0x71; /* reserved bits set, number 1 */
    CHECK_STATUS(bh_usb_parse_endpoint_desc(raw, sizeof(raw), &ep),
                 BH_USB_DESC_ERR_INVALID_FIELD);
}

static void test_invalid_endpoint_attributes(void)
{
    uint8_t raw[7];
    bh_usb_endpoint_desc_t ep;

    /* Control transfer type is not valid in an endpoint descriptor. */
    build_endpoint(raw, 0x81, 0x00, 64, 0);
    CHECK_STATUS(bh_usb_parse_endpoint_desc(raw, sizeof(raw), &ep),
                 BH_USB_DESC_ERR_INVALID_FIELD);

    /* Reserved attribute bits 7..6. */
    build_endpoint(raw, 0x81, 0x42, 64, 0);
    CHECK_STATUS(bh_usb_parse_endpoint_desc(raw, sizeof(raw), &ep),
                 BH_USB_DESC_ERR_INVALID_FIELD);

    /* Non-isochronous endpoint with sync/usage bits set. */
    build_endpoint(raw, 0x81, 0x06, 64, 1);
    CHECK_STATUS(bh_usb_parse_endpoint_desc(raw, sizeof(raw), &ep),
                 BH_USB_DESC_ERR_INVALID_FIELD);

    /* Isochronous with reserved sync type 3. */
    build_endpoint(raw, 0x81, (uint8_t)(0x01u | (3u << 2)), 64, 1);
    CHECK_STATUS(bh_usb_parse_endpoint_desc(raw, sizeof(raw), &ep),
                 BH_USB_DESC_ERR_INVALID_FIELD);

    /* Isochronous with reserved usage type 3. */
    build_endpoint(raw, 0x81, (uint8_t)(0x01u | (3u << 4)), 64, 1);
    CHECK_STATUS(bh_usb_parse_endpoint_desc(raw, sizeof(raw), &ep),
                 BH_USB_DESC_ERR_INVALID_FIELD);

    /* Bulk with non-zero interval. */
    build_endpoint(raw, 0x81, 0x02, 64, 1);
    CHECK_STATUS(bh_usb_parse_endpoint_desc(raw, sizeof(raw), &ep),
                 BH_USB_DESC_ERR_INVALID_FIELD);

    /* Interrupt and isochronous with interval 0. */
    build_endpoint(raw, 0x81, 0x03, 64, 0);
    CHECK_STATUS(bh_usb_parse_endpoint_desc(raw, sizeof(raw), &ep),
                 BH_USB_DESC_ERR_INVALID_FIELD);
    build_endpoint(raw, 0x81, 0x01, 64, 0);
    CHECK_STATUS(bh_usb_parse_endpoint_desc(raw, sizeof(raw), &ep),
                 BH_USB_DESC_ERR_INVALID_FIELD);
}

static void test_invalid_endpoint_max_packet(void)
{
    uint8_t raw[7];
    bh_usb_endpoint_desc_t ep;

    /* Zero max packet size. */
    build_endpoint(raw, 0x81, 0x02, 0, 0);
    CHECK_STATUS(bh_usb_parse_endpoint_desc(raw, sizeof(raw), &ep),
                 BH_USB_DESC_ERR_INVALID_FIELD);

    /* Reserved bits 15..13 set. */
    build_endpoint(raw, 0x81, 0x02, (uint16_t)(64u | 0x2000u), 0);
    CHECK_STATUS(bh_usb_parse_endpoint_desc(raw, sizeof(raw), &ep),
                 BH_USB_DESC_ERR_INVALID_FIELD);

    /* Multiplier value 3 is reserved. */
    build_endpoint(raw, 0x81, 0x03, (uint16_t)(64u | (3u << 11)), 1);
    CHECK_STATUS(bh_usb_parse_endpoint_desc(raw, sizeof(raw), &ep),
                 BH_USB_DESC_ERR_INVALID_FIELD);

    /* Bulk base size above 1024-bit field / or > 512. */
    build_endpoint(raw, 0x81, 0x02, 1025, 0);
    CHECK_STATUS(bh_usb_parse_endpoint_desc(raw, sizeof(raw), &ep),
                 BH_USB_DESC_ERR_INVALID_FIELD);

    /* Bulk base size 600 exceeds the USB 2.0 bulk limit. */
    build_endpoint(raw, 0x81, 0x02, 600, 0);
    CHECK_STATUS(bh_usb_parse_endpoint_desc(raw, sizeof(raw), &ep),
                 BH_USB_DESC_ERR_INVALID_FIELD);

    /* Bulk with additional transactions set. */
    build_endpoint(raw, 0x81, 0x02, (uint16_t)(512u | (1u << 11)), 0);
    CHECK_STATUS(bh_usb_parse_endpoint_desc(raw, sizeof(raw), &ep),
                 BH_USB_DESC_ERR_INVALID_FIELD);

    /* Field value 0x07FF (2047) is above 1024. */
    build_endpoint(raw, 0x81, 0x03, 0x07FFu, 1);
    CHECK_STATUS(bh_usb_parse_endpoint_desc(raw, sizeof(raw), &ep),
                 BH_USB_DESC_ERR_INVALID_FIELD);
}

static void test_endpoint_framing(void)
{
    uint8_t raw[7];
    bh_usb_endpoint_desc_t ep;

    build_endpoint(raw, 0x81, 0x02, 64, 0);

    CHECK_STATUS(bh_usb_parse_endpoint_desc(NULL, sizeof(raw), &ep),
                 BH_USB_DESC_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(bh_usb_parse_endpoint_desc(raw, sizeof(raw), NULL),
                 BH_USB_DESC_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(bh_usb_parse_endpoint_desc(raw, 0, &ep), BH_USB_DESC_ERR_TRUNCATED);
    CHECK_STATUS(bh_usb_parse_endpoint_desc(raw, 1, &ep), BH_USB_DESC_ERR_TRUNCATED);
    CHECK_STATUS(bh_usb_parse_endpoint_desc(raw, 6, &ep), BH_USB_DESC_ERR_TRUNCATED);

    raw[0] = 0;
    CHECK_STATUS(bh_usb_parse_endpoint_desc(raw, sizeof(raw), &ep),
                 BH_USB_DESC_ERR_ZERO_LENGTH);
    raw[0] = 1;
    CHECK_STATUS(bh_usb_parse_endpoint_desc(raw, sizeof(raw), &ep),
                 BH_USB_DESC_ERR_INVALID_LENGTH);

    build_endpoint(raw, 0x81, 0x02, 64, 0);
    raw[1] = BH_USB_DESC_TYPE_INTERFACE;
    CHECK_STATUS(bh_usb_parse_endpoint_desc(raw, sizeof(raw), &ep),
                 BH_USB_DESC_ERR_INVALID_TYPE);

    build_endpoint(raw, 0x81, 0x02, 64, 0);
    raw[0] = 8;
    CHECK_STATUS(bh_usb_parse_endpoint_desc(raw, sizeof(raw), &ep),
                 BH_USB_DESC_ERR_TRUNCATED);
    raw[0] = 6;
    CHECK_STATUS(bh_usb_parse_endpoint_desc(raw, sizeof(raw), &ep),
                 BH_USB_DESC_ERR_INVALID_LENGTH);
}

static void test_interface_and_iad_parsing(void)
{
    uint8_t raw[16];
    bh_usb_interface_desc_t intf;
    bh_usb_interface_association_desc_t iad;

    build_interface(raw, 2, 1, 3, 0x03, 0x01, 0x02);
    CHECK_STATUS(bh_usb_parse_interface_desc(raw, 9, &intf), BH_USB_DESC_OK);
    CHECK(intf.bLength == 9);
    CHECK(intf.bDescriptorType == BH_USB_DESC_TYPE_INTERFACE);
    CHECK(intf.bInterfaceNumber == 2);
    CHECK(intf.bAlternateSetting == 1);
    CHECK(intf.bNumEndpoints == 3);
    CHECK(intf.bInterfaceClass == 0x03);
    CHECK(intf.bInterfaceSubClass == 0x01);
    CHECK(intf.bInterfaceProtocol == 0x02);
    CHECK(intf.iInterface == 0);

    build_interface(raw, 0, 0, BH_USB_DESC_MAX_ENDPOINTS_PER_SETTING, 0x08, 0x06, 0x50);
    CHECK_STATUS(bh_usb_parse_interface_desc(raw, 9, &intf), BH_USB_DESC_OK);
    raw[4] = BH_USB_DESC_MAX_ENDPOINTS_PER_SETTING + 1u;
    CHECK_STATUS(bh_usb_parse_interface_desc(raw, 9, &intf),
                 BH_USB_DESC_ERR_LIMIT_EXCEEDED);
    raw[4] = 255;
    CHECK_STATUS(bh_usb_parse_interface_desc(raw, 9, &intf),
                 BH_USB_DESC_ERR_LIMIT_EXCEEDED);

    build_interface(raw, 0, 0, 1, 0x03, 0x01, 0x01);
    CHECK_STATUS(bh_usb_parse_interface_desc(NULL, 9, &intf),
                 BH_USB_DESC_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(bh_usb_parse_interface_desc(raw, 9, NULL),
                 BH_USB_DESC_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(bh_usb_parse_interface_desc(raw, 8, &intf), BH_USB_DESC_ERR_TRUNCATED);
    raw[0] = 0;
    CHECK_STATUS(bh_usb_parse_interface_desc(raw, 9, &intf),
                 BH_USB_DESC_ERR_ZERO_LENGTH);
    raw[0] = 8;
    CHECK_STATUS(bh_usb_parse_interface_desc(raw, 9, &intf),
                 BH_USB_DESC_ERR_INVALID_LENGTH);
    raw[0] = 9;
    raw[1] = BH_USB_DESC_TYPE_CONFIGURATION;
    CHECK_STATUS(bh_usb_parse_interface_desc(raw, 9, &intf),
                 BH_USB_DESC_ERR_INVALID_TYPE);

    build_iad(raw, 0, 2, 0xEF, 0x02, 0x01);
    CHECK_STATUS(bh_usb_parse_iad_desc(raw, 8, &iad), BH_USB_DESC_OK);
    CHECK(iad.bLength == 8);
    CHECK(iad.bDescriptorType == BH_USB_DESC_TYPE_INTERFACE_ASSOCIATION);
    CHECK(iad.bFirstInterface == 0);
    CHECK(iad.bInterfaceCount == 2);
    CHECK(iad.bFunctionClass == 0xEF);
    CHECK(iad.bFunctionSubClass == 0x02);
    CHECK(iad.bFunctionProtocol == 0x01);

    /* Highest legal single-interface IAD starts at interface 255. */
    build_iad(raw, 255, 1, 0xFF, 0, 0);
    CHECK_STATUS(bh_usb_parse_iad_desc(raw, 8, &iad), BH_USB_DESC_OK);
    build_iad(raw, 254, 2, 0xFF, 0, 0);
    CHECK_STATUS(bh_usb_parse_iad_desc(raw, 8, &iad), BH_USB_DESC_OK);
    build_iad(raw, 255, 2, 0xFF, 0, 0);
    CHECK_STATUS(bh_usb_parse_iad_desc(raw, 8, &iad), BH_USB_DESC_ERR_INVALID_FIELD);

    build_iad(raw, 0, 0, 0xEF, 0x02, 0x01);
    CHECK_STATUS(bh_usb_parse_iad_desc(raw, 8, &iad), BH_USB_DESC_ERR_INVALID_FIELD);

    build_iad(raw, 0, 1, 0xEF, 0x02, 0x01);
    CHECK_STATUS(bh_usb_parse_iad_desc(NULL, 8, &iad),
                 BH_USB_DESC_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(bh_usb_parse_iad_desc(raw, 8, NULL),
                 BH_USB_DESC_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(bh_usb_parse_iad_desc(raw, 7, &iad), BH_USB_DESC_ERR_TRUNCATED);
    raw[0] = 0;
    CHECK_STATUS(bh_usb_parse_iad_desc(raw, 8, &iad), BH_USB_DESC_ERR_ZERO_LENGTH);
    raw[0] = 1;
    CHECK_STATUS(bh_usb_parse_iad_desc(raw, 8, &iad), BH_USB_DESC_ERR_INVALID_LENGTH);
    raw[0] = 8;
    raw[1] = BH_USB_DESC_TYPE_ENDPOINT;
    CHECK_STATUS(bh_usb_parse_iad_desc(raw, 8, &iad), BH_USB_DESC_ERR_INVALID_TYPE);
}

static void test_iterator_sequence(void)
{
    uint8_t buf[] = {
        2, 0x24,              /* class-specific, 2 bytes */
        5, 0x24, 0x01, 2, 3,  /* class-specific, 5 bytes */
        3, 0xFF, 0xAA,        /* vendor-specific, 3 bytes */
        4, 0x4F, 1, 2         /* unknown type, 4 bytes */
    };
    bh_usb_descriptor_iter_t iter;
    bh_usb_descriptor_view_t view;
    uint8_t count = 0;

    CHECK_STATUS(bh_usb_descriptor_iter_init(&iter, buf, sizeof(buf)), BH_USB_DESC_OK);
    CHECK(iter.offset == 0);
    CHECK(iter.count == 0);

    CHECK_STATUS(bh_usb_descriptor_iter_next(&iter, &view), BH_USB_DESC_OK);
    CHECK(view.bLength == 2);
    CHECK(view.bDescriptorType == 0x24);
    CHECK(view.payload_length == 0);
    CHECK(iter.offset == 2);
    count++;

    CHECK_STATUS(bh_usb_descriptor_iter_next(&iter, &view), BH_USB_DESC_OK);
    CHECK(view.bLength == 5);
    CHECK(view.bDescriptorType == 0x24);
    CHECK(view.payload[0] == 0x01);
    CHECK(view.payload_length == 3);
    CHECK(iter.offset == 7);
    count++;

    CHECK_STATUS(bh_usb_descriptor_iter_next(&iter, &view), BH_USB_DESC_OK);
    CHECK(view.bLength == 3);
    CHECK(view.bDescriptorType == 0xFF);
    CHECK(bh_usb_descriptor_kind(view.bDescriptorType) ==
          BH_USB_DESC_KIND_VENDOR_SPECIFIC);
    CHECK(iter.offset == 10);
    count++;

    CHECK_STATUS(bh_usb_descriptor_iter_next(&iter, &view), BH_USB_DESC_OK);
    CHECK(view.bLength == 4);
    CHECK(view.bDescriptorType == 0x4F);
    CHECK(bh_usb_descriptor_kind(view.bDescriptorType) == BH_USB_DESC_KIND_UNKNOWN);
    CHECK(iter.offset == sizeof(buf));
    count++;

    CHECK_STATUS(bh_usb_descriptor_iter_next(&iter, &view), BH_USB_DESC_END);
    CHECK(iter.offset == sizeof(buf));
    CHECK(count == 4);
    CHECK_STATUS(bh_usb_descriptor_iter_next(&iter, &view), BH_USB_DESC_END);

    /* Empty buffer behaves as an immediate end. */
    {
        uint8_t empty = 0;
        CHECK_STATUS(bh_usb_descriptor_iter_init(&iter, &empty, 0), BH_USB_DESC_OK);
        CHECK_STATUS(bh_usb_descriptor_iter_next(&iter, &view), BH_USB_DESC_END);
    }

    CHECK_STATUS(bh_usb_descriptor_iter_init(NULL, buf, sizeof(buf)),
                 BH_USB_DESC_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(bh_usb_descriptor_iter_init(&iter, NULL, sizeof(buf)),
                 BH_USB_DESC_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(bh_usb_descriptor_iter_next(NULL, &view),
                 BH_USB_DESC_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(bh_usb_descriptor_iter_init(&iter, buf, sizeof(buf)), BH_USB_DESC_OK);
    CHECK_STATUS(bh_usb_descriptor_iter_next(&iter, NULL),
                 BH_USB_DESC_ERR_INVALID_ARGUMENT);
}

static void test_iterator_malformed(void)
{
    uint8_t zero[] = {2, 0x24, 0, 0x24, 2, 0x24};
    uint8_t one[] = {2, 0x24, 1, 0x24};
    uint8_t trunc[] = {2, 0x24, 5, 0x24, 1};
    uint8_t oversized[] = {2, 0x24, 0xFF, 0x24, 0};
    bh_usb_descriptor_iter_t iter;
    bh_usb_descriptor_view_t view;
    size_t before;

    /* Zero-length descriptor is rejected without advancing the offset. */
    CHECK_STATUS(bh_usb_descriptor_iter_init(&iter, zero, sizeof(zero)), BH_USB_DESC_OK);
    CHECK_STATUS(bh_usb_descriptor_iter_next(&iter, &view), BH_USB_DESC_OK);
    before = iter.offset;
    CHECK(before == 2);
    CHECK_STATUS(bh_usb_descriptor_iter_next(&iter, &view), BH_USB_DESC_ERR_ZERO_LENGTH);
    CHECK(iter.offset == before);
    /* Repeated call returns the same error (no infinite progress). */
    CHECK_STATUS(bh_usb_descriptor_iter_next(&iter, &view), BH_USB_DESC_ERR_ZERO_LENGTH);
    CHECK(iter.offset == before);

    /* bLength 1 is invalid. */
    CHECK_STATUS(bh_usb_descriptor_iter_init(&iter, one, sizeof(one)), BH_USB_DESC_OK);
    CHECK_STATUS(bh_usb_descriptor_iter_next(&iter, &view), BH_USB_DESC_OK);
    CHECK_STATUS(bh_usb_descriptor_iter_next(&iter, &view), BH_USB_DESC_ERR_INVALID_LENGTH);
    CHECK(iter.offset == 2);

    /* Final descriptor truncated. */
    CHECK_STATUS(bh_usb_descriptor_iter_init(&iter, trunc, sizeof(trunc)), BH_USB_DESC_OK);
    CHECK_STATUS(bh_usb_descriptor_iter_next(&iter, &view), BH_USB_DESC_OK);
    CHECK_STATUS(bh_usb_descriptor_iter_next(&iter, &view), BH_USB_DESC_ERR_TRUNCATED);
    CHECK(iter.offset == 2);

    /* Descriptor length far beyond the buffer. */
    CHECK_STATUS(bh_usb_descriptor_iter_init(&iter, oversized, sizeof(oversized)),
                 BH_USB_DESC_OK);
    CHECK_STATUS(bh_usb_descriptor_iter_next(&iter, &view), BH_USB_DESC_OK);
    CHECK_STATUS(bh_usb_descriptor_iter_next(&iter, &view), BH_USB_DESC_ERR_TRUNCATED);
    CHECK(iter.offset == 2);
}

static void test_iterator_limit(void)
{
    uint8_t buf[2u * (BH_USB_DESC_MAX_DESCRIPTORS_PER_CONFIGURATION + 1u)];
    bh_usb_descriptor_iter_t iter;
    bh_usb_descriptor_view_t view;
    unsigned int i;
    unsigned int yielded = 0;

    for (i = 0; i < sizeof(buf); i += 2u) {
        buf[i] = 2;
        buf[i + 1u] = 0x99;
    }
    CHECK_STATUS(bh_usb_descriptor_iter_init(&iter, buf, sizeof(buf)), BH_USB_DESC_OK);
    for (;;) {
        bh_usb_desc_status_t st = bh_usb_descriptor_iter_next(&iter, &view);
        if (st == BH_USB_DESC_OK) {
            yielded++;
            continue;
        }
        CHECK_STATUS(st, BH_USB_DESC_ERR_LIMIT_EXCEEDED);
        break;
    }
    CHECK(yielded == BH_USB_DESC_MAX_DESCRIPTORS_PER_CONFIGURATION);
    CHECK(iter.offset == (size_t)(2u * BH_USB_DESC_MAX_DESCRIPTORS_PER_CONFIGURATION));
}

static void test_reentrant_iterators(void)
{
    uint8_t buf_a[] = {2, 0x24, 3, 0x24, 0x01, 2, 0x25};
    uint8_t buf_b[] = {3, 0x99, 0x00, 2, 0xAA};
    bh_usb_descriptor_iter_t ia;
    bh_usb_descriptor_iter_t ib;
    bh_usb_descriptor_view_t va;
    bh_usb_descriptor_view_t vb;

    CHECK_STATUS(bh_usb_descriptor_iter_init(&ia, buf_a, sizeof(buf_a)), BH_USB_DESC_OK);
    CHECK_STATUS(bh_usb_descriptor_iter_init(&ib, buf_b, sizeof(buf_b)), BH_USB_DESC_OK);

    CHECK_STATUS(bh_usb_descriptor_iter_next(&ia, &va), BH_USB_DESC_OK);
    CHECK(va.bDescriptorType == 0x24);
    CHECK_STATUS(bh_usb_descriptor_iter_next(&ib, &vb), BH_USB_DESC_OK);
    CHECK(vb.bDescriptorType == 0x99);
    CHECK(ib.offset == 3);
    CHECK(ia.offset == 2);

    CHECK_STATUS(bh_usb_descriptor_iter_next(&ib, &vb), BH_USB_DESC_OK);
    CHECK(vb.bDescriptorType == 0xAA);
    CHECK_STATUS(bh_usb_descriptor_iter_next(&ib, &vb), BH_USB_DESC_END);
    CHECK(ia.offset == 2);
    CHECK(ia.count == 1);

    CHECK_STATUS(bh_usb_descriptor_iter_next(&ia, &va), BH_USB_DESC_OK);
    CHECK(va.bDescriptorType == 0x24);
    CHECK(va.bLength == 3);
    CHECK_STATUS(bh_usb_descriptor_iter_next(&ia, &va), BH_USB_DESC_OK);
    CHECK(va.bDescriptorType == 0x25);
    CHECK_STATUS(bh_usb_descriptor_iter_next(&ia, &va), BH_USB_DESC_END);
    CHECK(ia.count == 3);
}

#ifdef BH_USB_HAVE_PTHREADS
typedef struct {
    int failures;
} thread_result_t;

static void *parser_thread(void *arg)
{
    thread_result_t *result = (thread_result_t *)arg;
    uint8_t buf[] = {2, 0x24, 5, 0x24, 1, 2, 3, 2, 0x25};
    unsigned int round;

    for (round = 0; round < 2000u; round++) {
        bh_usb_descriptor_iter_t iter;
        bh_usb_descriptor_view_t view;
        uint8_t count = 0;

        if (bh_usb_descriptor_iter_init(&iter, buf, sizeof(buf)) != BH_USB_DESC_OK) {
            result->failures++;
            break;
        }
        while (bh_usb_descriptor_iter_next(&iter, &view) == BH_USB_DESC_OK) {
            count++;
        }
        if (count != 3u || iter.offset != sizeof(buf)) {
            result->failures++;
            break;
        }
    }
    return NULL;
}

static void test_concurrent_threads(void)
{
    pthread_t threads[4];
    thread_result_t results[4];
    unsigned int i;

    for (i = 0; i < 4u; i++) {
        results[i].failures = 0;
        CHECK(pthread_create(&threads[i], NULL, parser_thread, &results[i]) == 0);
    }
    for (i = 0; i < 4u; i++) {
        CHECK(pthread_join(threads[i], NULL) == 0);
        CHECK(results[i].failures == 0);
    }
}
#endif

int main(void)
{
    test_valid_endpoints();
    test_invalid_endpoint_address();
    test_invalid_endpoint_attributes();
    test_invalid_endpoint_max_packet();
    test_endpoint_framing();
    test_interface_and_iad_parsing();
    test_iterator_sequence();
    test_iterator_malformed();
    test_iterator_limit();
    test_reentrant_iterators();
#ifdef BH_USB_HAVE_PTHREADS
    test_concurrent_threads();
#endif

    if (g_failures != 0) {
        printf("test_usb_endpoint: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("test_usb_endpoint: PASS\n");
    return 0;
}
