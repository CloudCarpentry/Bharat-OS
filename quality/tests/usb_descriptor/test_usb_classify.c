// SPDX-License-Identifier: MIT
#include <stdio.h>
#include <string.h>

#include "usb_descriptor.h"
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

static void check_category(uint8_t cls, uint8_t sub, uint8_t proto,
                           bh_usb_class_category_t expected)
{
    bh_usb_class_info_t info;

    memset(&info, 0xAA, sizeof(info));
    CHECK_STATUS(bh_usb_classify(cls, sub, proto, &info), BH_USB_DESC_OK);
    CHECK(info.category == expected);
    CHECK(info.class_code == cls);
    CHECK(info.subclass_code == sub);
    CHECK(info.protocol_code == proto);
    /* Classification never implies an implemented class driver. */
    CHECK(info.class_driver_implemented == false);
    CHECK(info.name != NULL);
    CHECK(info.name[0] != '\0');
}

static void test_known_classes(void)
{
    check_category(BH_USB_CLASS_HID, 0x01, 0x01, BH_USB_CLASS_CATEGORY_HID);
    check_category(BH_USB_CLASS_HID, 0x01, 0x02, BH_USB_CLASS_CATEGORY_HID);
    check_category(BH_USB_CLASS_HID, 0x00, 0x00, BH_USB_CLASS_CATEGORY_HID);
    check_category(BH_USB_CLASS_MASS_STORAGE, 0x06, 0x50,
                   BH_USB_CLASS_CATEGORY_MASS_STORAGE);
    check_category(BH_USB_CLASS_CDC, 0x02, 0x01, BH_USB_CLASS_CATEGORY_CDC);
    check_category(BH_USB_CLASS_AUDIO, 0x01, 0x00, BH_USB_CLASS_CATEGORY_AUDIO);
    check_category(BH_USB_CLASS_VIDEO, 0x01, 0x00, BH_USB_CLASS_CATEGORY_VIDEO);
    check_category(BH_USB_CLASS_HUB, 0x00, 0x00, BH_USB_CLASS_CATEGORY_HUB);
    check_category(BH_USB_CLASS_VENDOR_SPECIFIC, 0x00, 0x00,
                   BH_USB_CLASS_CATEGORY_VENDOR_SPECIFIC);
    check_category(BH_USB_CLASS_INTERFACE_DEFINED, 0x00, 0x00,
                   BH_USB_CLASS_CATEGORY_OTHER);
    check_category(0x42, 0x00, 0x00, BH_USB_CLASS_CATEGORY_UNKNOWN);
    check_category(0xFE, 0x01, 0x01, BH_USB_CLASS_CATEGORY_UNKNOWN);
}

static void test_dedicated_driver_flags(void)
{
    bh_usb_class_info_t info;

    CHECK_STATUS(bh_usb_classify(BH_USB_CLASS_VENDOR_SPECIFIC, 0, 0, &info),
                 BH_USB_DESC_OK);
    CHECK(info.needs_dedicated_driver);
    CHECK(!info.class_driver_implemented);
    CHECK(strcmp(info.name, "vendor-specific") == 0);

    CHECK_STATUS(bh_usb_classify(0x42, 0, 0, &info), BH_USB_DESC_OK);
    CHECK(info.needs_dedicated_driver);
    CHECK(!info.class_driver_implemented);
    CHECK(strcmp(info.name, "unknown") == 0);

    CHECK_STATUS(bh_usb_classify(BH_USB_CLASS_HID, 1, 1, &info), BH_USB_DESC_OK);
    CHECK(!info.needs_dedicated_driver);
    CHECK(!info.class_driver_implemented);
    CHECK(strcmp(info.name, "HID") == 0);

    CHECK_STATUS(bh_usb_classify(BH_USB_CLASS_MASS_STORAGE, 6, 0x50, &info),
                 BH_USB_DESC_OK);
    CHECK(!info.needs_dedicated_driver);
    CHECK(!info.class_driver_implemented);
    CHECK(strcmp(info.name, "mass storage") == 0);

    CHECK_STATUS(bh_usb_classify(BH_USB_CLASS_CDC, 2, 1, &info), BH_USB_DESC_OK);
    CHECK(strcmp(info.name, "CDC") == 0);
    CHECK_STATUS(bh_usb_classify(BH_USB_CLASS_AUDIO, 1, 0, &info), BH_USB_DESC_OK);
    CHECK(strcmp(info.name, "audio") == 0);
    CHECK_STATUS(bh_usb_classify(BH_USB_CLASS_VIDEO, 1, 0, &info), BH_USB_DESC_OK);
    CHECK(strcmp(info.name, "video") == 0);
    CHECK_STATUS(bh_usb_classify(BH_USB_CLASS_HUB, 0, 0, &info), BH_USB_DESC_OK);
    CHECK(strcmp(info.name, "hub") == 0);
    CHECK(!info.class_driver_implemented);
    CHECK_STATUS(bh_usb_classify(BH_USB_CLASS_INTERFACE_DEFINED, 0, 0, &info),
                 BH_USB_DESC_OK);
    CHECK(strcmp(info.name, "interface-defined") == 0);
}

static void test_classify_descriptors(void)
{
    uint8_t raw_dev[18] = {0};
    uint8_t raw_if[9] = {0};
    bh_usb_device_desc_t dev;
    bh_usb_interface_desc_t iface;
    bh_usb_class_info_t info;

    /* Device descriptor with mass-storage class. */
    raw_dev[0] = 18;
    raw_dev[1] = BH_USB_DESC_TYPE_DEVICE;
    raw_dev[2] = 0x00;
    raw_dev[3] = 0x02;
    raw_dev[4] = BH_USB_CLASS_MASS_STORAGE;
    raw_dev[5] = 0x06;
    raw_dev[6] = 0x50;
    raw_dev[7] = 64;
    raw_dev[17] = 1;
    CHECK_STATUS(bh_usb_parse_device_desc(raw_dev, sizeof(raw_dev), &dev), BH_USB_DESC_OK);
    CHECK_STATUS(bh_usb_classify_device(&dev, &info), BH_USB_DESC_OK);
    CHECK(info.category == BH_USB_CLASS_CATEGORY_MASS_STORAGE);
    CHECK(!info.class_driver_implemented);

    /* Device class 0 means the class is defined per interface. */
    raw_dev[4] = 0x00;
    raw_dev[5] = 0x00;
    raw_dev[6] = 0x00;
    CHECK_STATUS(bh_usb_parse_device_desc(raw_dev, sizeof(raw_dev), &dev), BH_USB_DESC_OK);
    CHECK_STATUS(bh_usb_classify_device(&dev, &info), BH_USB_DESC_OK);
    CHECK(info.category == BH_USB_CLASS_CATEGORY_OTHER);
    CHECK(strcmp(info.name, "interface-defined") == 0);

    /* Hub device descriptor. */
    raw_dev[4] = BH_USB_CLASS_HUB;
    CHECK_STATUS(bh_usb_parse_device_desc(raw_dev, sizeof(raw_dev), &dev), BH_USB_DESC_OK);
    CHECK_STATUS(bh_usb_classify_device(&dev, &info), BH_USB_DESC_OK);
    CHECK(info.category == BH_USB_CLASS_CATEGORY_HUB);
    CHECK(!info.class_driver_implemented);

    /* Vendor-specific device. */
    raw_dev[4] = BH_USB_CLASS_VENDOR_SPECIFIC;
    CHECK_STATUS(bh_usb_parse_device_desc(raw_dev, sizeof(raw_dev), &dev), BH_USB_DESC_OK);
    CHECK_STATUS(bh_usb_classify_device(&dev, &info), BH_USB_DESC_OK);
    CHECK(info.category == BH_USB_CLASS_CATEGORY_VENDOR_SPECIFIC);
    CHECK(info.needs_dedicated_driver);

    /* Interface descriptor classification. */
    raw_if[0] = 9;
    raw_if[1] = BH_USB_DESC_TYPE_INTERFACE;
    raw_if[2] = 0;
    raw_if[3] = 0;
    raw_if[4] = 0;
    raw_if[5] = BH_USB_CLASS_VIDEO;
    raw_if[6] = 0x01;
    raw_if[7] = 0x00;
    CHECK_STATUS(bh_usb_parse_interface_desc(raw_if, sizeof(raw_if), &iface),
                 BH_USB_DESC_OK);
    CHECK_STATUS(bh_usb_classify_interface(&iface, &info), BH_USB_DESC_OK);
    CHECK(info.category == BH_USB_CLASS_CATEGORY_VIDEO);
    CHECK(info.class_code == BH_USB_CLASS_VIDEO);
    CHECK(info.subclass_code == 0x01);
    CHECK(!info.class_driver_implemented);

    raw_if[5] = BH_USB_CLASS_HID;
    raw_if[6] = 0x01;
    raw_if[7] = 0x01; /* boot keyboard */
    CHECK_STATUS(bh_usb_parse_interface_desc(raw_if, sizeof(raw_if), &iface),
                 BH_USB_DESC_OK);
    CHECK_STATUS(bh_usb_classify_interface(&iface, &info), BH_USB_DESC_OK);
    CHECK(info.category == BH_USB_CLASS_CATEGORY_HID);
    CHECK(info.protocol_code == 0x01);
    CHECK(!info.class_driver_implemented);

    raw_if[5] = BH_USB_CLASS_AUDIO;
    raw_if[6] = 0x02;
    raw_if[7] = 0x00;
    CHECK_STATUS(bh_usb_parse_interface_desc(raw_if, sizeof(raw_if), &iface),
                 BH_USB_DESC_OK);
    CHECK_STATUS(bh_usb_classify_interface(&iface, &info), BH_USB_DESC_OK);
    CHECK(info.category == BH_USB_CLASS_CATEGORY_AUDIO);

    raw_if[5] = BH_USB_CLASS_CDC;
    raw_if[6] = 0x02;
    raw_if[7] = 0x01;
    CHECK_STATUS(bh_usb_parse_interface_desc(raw_if, sizeof(raw_if), &iface),
                 BH_USB_DESC_OK);
    CHECK_STATUS(bh_usb_classify_interface(&iface, &info), BH_USB_DESC_OK);
    CHECK(info.category == BH_USB_CLASS_CATEGORY_CDC);
}

static void test_invalid_arguments(void)
{
    bh_usb_class_info_t info;
    bh_usb_device_desc_t dev;
    bh_usb_interface_desc_t iface;

    memset(&dev, 0, sizeof(dev));
    memset(&iface, 0, sizeof(iface));

    CHECK_STATUS(bh_usb_classify(0, 0, 0, NULL), BH_USB_DESC_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(bh_usb_classify_device(NULL, &info), BH_USB_DESC_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(bh_usb_classify_device(&dev, NULL), BH_USB_DESC_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(bh_usb_classify_interface(NULL, &info),
                 BH_USB_DESC_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(bh_usb_classify_interface(&iface, NULL),
                 BH_USB_DESC_ERR_INVALID_ARGUMENT);
}

int main(void)
{
    test_known_classes();
    test_dedicated_driver_flags();
    test_classify_descriptors();
    test_invalid_arguments();

    if (g_failures != 0) {
        printf("test_usb_classify: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("test_usb_classify: PASS\n");
    return 0;
}
