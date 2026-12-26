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

static void build_valid_device(uint8_t d[18])
{
    d[0] = 18;      /* bLength */
    d[1] = 0x01;    /* DEVICE */
    d[2] = 0x00;    /* bcdUSB 0x0200 */
    d[3] = 0x02;
    d[4] = 0x00;    /* class defined at interface */
    d[5] = 0x00;
    d[6] = 0x00;
    d[7] = 64;      /* bMaxPacketSize0 */
    d[8] = 0x34;    /* idVendor 0x1234 */
    d[9] = 0x12;
    d[10] = 0x78;   /* idProduct 0x5678 */
    d[11] = 0x56;
    d[12] = 0x01;   /* bcdDevice 0x0101 */
    d[13] = 0x01;
    d[14] = 1;      /* iManufacturer */
    d[15] = 2;      /* iProduct */
    d[16] = 3;      /* iSerialNumber */
    d[17] = 1;      /* bNumConfigurations */
}

static void test_valid_device(void)
{
    uint8_t raw[18];
    bh_usb_device_desc_t dev;

    build_valid_device(raw);
    memset(&dev, 0xAA, sizeof(dev));
    CHECK_STATUS(bh_usb_parse_device_desc(raw, sizeof(raw), &dev), BH_USB_DESC_OK);
    CHECK(dev.bLength == 18);
    CHECK(dev.bDescriptorType == BH_USB_DESC_TYPE_DEVICE);
    CHECK(dev.bcdUSB == 0x0200);
    CHECK(dev.bDeviceClass == 0x00);
    CHECK(dev.bDeviceSubClass == 0x00);
    CHECK(dev.bDeviceProtocol == 0x00);
    CHECK(dev.bMaxPacketSize0 == 64);
    CHECK(dev.idVendor == 0x1234);
    CHECK(dev.idProduct == 0x5678);
    CHECK(dev.bcdDevice == 0x0101);
    CHECK(dev.iManufacturer == 1);
    CHECK(dev.iProduct == 2);
    CHECK(dev.iSerialNumber == 3);
    CHECK(dev.bNumConfigurations == 1);
}

static void test_device_field_variants(void)
{
    uint8_t raw[18];
    bh_usb_device_desc_t dev;

    /* USB 1.1 device with 8-byte endpoint 0. */
    build_valid_device(raw);
    raw[2] = 0x10;
    raw[3] = 0x01;
    raw[7] = 8;
    raw[4] = 0x03; /* HID */
    raw[5] = 0x01;
    raw[6] = 0x02;
    raw[17] = BH_USB_DESC_MAX_CONFIGURATIONS;
    CHECK_STATUS(bh_usb_parse_device_desc(raw, sizeof(raw), &dev), BH_USB_DESC_OK);
    CHECK(dev.bcdUSB == 0x0110);
    CHECK(dev.bMaxPacketSize0 == 8);
    CHECK(dev.bDeviceClass == 0x03);
    CHECK(dev.bNumConfigurations == BH_USB_DESC_MAX_CONFIGURATIONS);

    /* USB 1.0 and 2.1 boundary values. */
    build_valid_device(raw);
    raw[2] = 0x00;
    raw[3] = 0x01;
    CHECK_STATUS(bh_usb_parse_device_desc(raw, sizeof(raw), &dev), BH_USB_DESC_OK);
    CHECK(dev.bcdUSB == 0x0100);

    build_valid_device(raw);
    raw[2] = 0x10;
    raw[3] = 0x02;
    raw[7] = 16;
    CHECK_STATUS(bh_usb_parse_device_desc(raw, sizeof(raw), &dev), BH_USB_DESC_OK);
    CHECK(dev.bcdUSB == 0x0210);

    build_valid_device(raw);
    raw[7] = 32;
    CHECK_STATUS(bh_usb_parse_device_desc(raw, sizeof(raw), &dev), BH_USB_DESC_OK);
}

static void test_device_unsupported_version(void)
{
    uint8_t raw[18];
    bh_usb_device_desc_t dev;

    build_valid_device(raw);
    raw[2] = 0x00;
    raw[3] = 0x03; /* USB 3.0 is outside the USB 2.0 baseline. */
    CHECK_STATUS(bh_usb_parse_device_desc(raw, sizeof(raw), &dev),
                 BH_USB_DESC_ERR_UNSUPPORTED);

    build_valid_device(raw);
    raw[2] = 0x00;
    raw[3] = 0x00; /* 0.00 is invalid. */
    CHECK_STATUS(bh_usb_parse_device_desc(raw, sizeof(raw), &dev),
                 BH_USB_DESC_ERR_UNSUPPORTED);

    build_valid_device(raw);
    raw[2] = 0x00;
    raw[3] = 0x03; /* 3.00 */
    CHECK_STATUS(bh_usb_parse_device_desc(raw, sizeof(raw), &dev),
                 BH_USB_DESC_ERR_UNSUPPORTED);
}

static void test_device_invalid_fields(void)
{
    uint8_t raw[18];
    bh_usb_device_desc_t dev;
    static const uint8_t bad_sizes[] = {0, 7, 9, 24, 63, 65, 128, 255};
    size_t i;

    build_valid_device(raw);
    for (i = 0; i < sizeof(bad_sizes); i++) {
        raw[7] = bad_sizes[i];
        CHECK_STATUS(bh_usb_parse_device_desc(raw, sizeof(raw), &dev),
                     BH_USB_DESC_ERR_INVALID_FIELD);
    }

    build_valid_device(raw);
    raw[17] = 0;
    CHECK_STATUS(bh_usb_parse_device_desc(raw, sizeof(raw), &dev),
                 BH_USB_DESC_ERR_INVALID_FIELD);

    build_valid_device(raw);
    raw[17] = BH_USB_DESC_MAX_CONFIGURATIONS + 1u;
    CHECK_STATUS(bh_usb_parse_device_desc(raw, sizeof(raw), &dev),
                 BH_USB_DESC_ERR_LIMIT_EXCEEDED);

    build_valid_device(raw);
    raw[17] = 255;
    CHECK_STATUS(bh_usb_parse_device_desc(raw, sizeof(raw), &dev),
                 BH_USB_DESC_ERR_LIMIT_EXCEEDED);
}

static void test_device_malformed_framing(void)
{
    uint8_t raw[18];
    bh_usb_device_desc_t dev;

    build_valid_device(raw);

    CHECK_STATUS(bh_usb_parse_device_desc(NULL, sizeof(raw), &dev),
                 BH_USB_DESC_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(bh_usb_parse_device_desc(raw, sizeof(raw), NULL),
                 BH_USB_DESC_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(bh_usb_parse_device_desc(NULL, 0, NULL),
                 BH_USB_DESC_ERR_INVALID_ARGUMENT);

    /* Truncated buffers, including an empty buffer. */
    CHECK_STATUS(bh_usb_parse_device_desc(raw, 0, &dev), BH_USB_DESC_ERR_TRUNCATED);
    CHECK_STATUS(bh_usb_parse_device_desc(raw, 1, &dev), BH_USB_DESC_ERR_TRUNCATED);
    CHECK_STATUS(bh_usb_parse_device_desc(raw, 17, &dev), BH_USB_DESC_ERR_TRUNCATED);

    /* Zero-length and one-byte descriptors. */
    raw[0] = 0;
    CHECK_STATUS(bh_usb_parse_device_desc(raw, sizeof(raw), &dev),
                 BH_USB_DESC_ERR_ZERO_LENGTH);
    raw[0] = 1;
    CHECK_STATUS(bh_usb_parse_device_desc(raw, sizeof(raw), &dev),
                 BH_USB_DESC_ERR_INVALID_LENGTH);

    /* Wrong descriptor type. */
    build_valid_device(raw);
    raw[1] = BH_USB_DESC_TYPE_CONFIGURATION;
    CHECK_STATUS(bh_usb_parse_device_desc(raw, sizeof(raw), &dev),
                 BH_USB_DESC_ERR_INVALID_TYPE);

    /* Fixed descriptor with wrong length. */
    build_valid_device(raw);
    raw[0] = 17;
    CHECK_STATUS(bh_usb_parse_device_desc(raw, sizeof(raw), &dev),
                 BH_USB_DESC_ERR_INVALID_LENGTH);
    raw[0] = 19;
    CHECK_STATUS(bh_usb_parse_device_desc(raw, sizeof(raw), &dev),
                 BH_USB_DESC_ERR_TRUNCATED);

    /* Extra trailing bytes are harmless. */
    build_valid_device(raw);
    raw[0] = 18;
    {
        uint8_t padded[32];
        memset(padded, 0xEE, sizeof(padded));
        memcpy(padded, raw, sizeof(raw));
        CHECK_STATUS(bh_usb_parse_device_desc(padded, sizeof(padded), &dev),
                     BH_USB_DESC_OK);
    }

    /* Output must not be modified on failure. */
    build_valid_device(raw);
    raw[7] = 3;
    memset(&dev, 0x5A, sizeof(dev));
    {
        bh_usb_device_desc_t copy;
        memcpy(&copy, &dev, sizeof(copy));
        CHECK_STATUS(bh_usb_parse_device_desc(raw, sizeof(raw), &dev),
                     BH_USB_DESC_ERR_INVALID_FIELD);
        CHECK(memcmp(&copy, &dev, sizeof(copy)) == 0);
    }
}

static void test_device_unaligned_input(void)
{
    uint8_t raw[18];
    uint8_t shifted[19];
    bh_usb_device_desc_t dev;

    build_valid_device(raw);
    memset(shifted, 0xCC, sizeof(shifted));
    memcpy(shifted + 1, raw, sizeof(raw));
    memset(&dev, 0, sizeof(dev));
    CHECK_STATUS(bh_usb_parse_device_desc(shifted + 1, sizeof(raw), &dev), BH_USB_DESC_OK);
    CHECK(dev.idVendor == 0x1234);
    CHECK(dev.idProduct == 0x5678);
    CHECK(dev.bcdDevice == 0x0101);
}

static void test_descriptor_header_and_kind(void)
{
    uint8_t raw[8] = {8, 0x24, 1, 2, 3, 4, 5, 6};
    bh_usb_descriptor_view_t view;

    CHECK(bh_usb_descriptor_kind(0x01) == BH_USB_DESC_KIND_STANDARD);
    CHECK(bh_usb_descriptor_kind(0x0B) == BH_USB_DESC_KIND_STANDARD);
    CHECK(bh_usb_descriptor_kind(0x24) == BH_USB_DESC_KIND_CLASS_SPECIFIC);
    CHECK(bh_usb_descriptor_kind(0x21) == BH_USB_DESC_KIND_CLASS_SPECIFIC);
    CHECK(bh_usb_descriptor_kind(0xFF) == BH_USB_DESC_KIND_VENDOR_SPECIFIC);
    CHECK(bh_usb_descriptor_kind(0x80) == BH_USB_DESC_KIND_VENDOR_SPECIFIC);
    CHECK(bh_usb_descriptor_kind(0x10) == BH_USB_DESC_KIND_UNKNOWN);
    CHECK(bh_usb_descriptor_kind(0x7F) == BH_USB_DESC_KIND_UNKNOWN);

    CHECK_STATUS(bh_usb_parse_descriptor_header(raw, sizeof(raw), &view), BH_USB_DESC_OK);
    CHECK(view.bLength == 8);
    CHECK(view.bDescriptorType == 0x24);
    CHECK(view.payload == raw + 2);
    CHECK(view.payload_length == 6);

    CHECK_STATUS(bh_usb_parse_descriptor_header(NULL, 8, &view),
                 BH_USB_DESC_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(bh_usb_parse_descriptor_header(raw, 8, NULL),
                 BH_USB_DESC_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(bh_usb_parse_descriptor_header(raw, 0, &view), BH_USB_DESC_ERR_TRUNCATED);
    CHECK_STATUS(bh_usb_parse_descriptor_header(raw, 1, &view), BH_USB_DESC_ERR_TRUNCATED);
    raw[0] = 0;
    CHECK_STATUS(bh_usb_parse_descriptor_header(raw, 8, &view),
                 BH_USB_DESC_ERR_ZERO_LENGTH);
    raw[0] = 1;
    CHECK_STATUS(bh_usb_parse_descriptor_header(raw, 8, &view),
                 BH_USB_DESC_ERR_INVALID_LENGTH);
    raw[0] = 9;
    CHECK_STATUS(bh_usb_parse_descriptor_header(raw, 8, &view),
                 BH_USB_DESC_ERR_TRUNCATED);
    raw[0] = 0xFF;
    CHECK_STATUS(bh_usb_parse_descriptor_header(raw, 8, &view),
                 BH_USB_DESC_ERR_TRUNCATED);
}

static void test_status_strings(void)
{
    int i;

    CHECK(bh_usb_desc_status_string(BH_USB_DESC_OK) != NULL);
    CHECK(bh_usb_desc_status_string(BH_USB_DESC_END) != NULL);
    for (i = -1; i >= -15; i--) {
        const char *s = bh_usb_desc_status_string((bh_usb_desc_status_t)i);
        CHECK(s != NULL);
        CHECK(strcmp(s, "unknown status") != 0);
    }
    CHECK(strcmp(bh_usb_desc_status_string((bh_usb_desc_status_t)-200),
                 "unknown status") == 0);
}

int main(void)
{
    test_valid_device();
    test_device_field_variants();
    test_device_unsupported_version();
    test_device_invalid_fields();
    test_device_malformed_framing();
    test_device_unaligned_input();
    test_descriptor_header_and_kind();
    test_status_strings();

    if (g_failures != 0) {
        printf("test_usb_device: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("test_usb_device: PASS\n");
    return 0;
}
