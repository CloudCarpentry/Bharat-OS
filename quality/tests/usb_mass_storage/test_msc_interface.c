// SPDX-License-Identifier: MIT
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "usb_msc_interface.h"

static const uint8_t k_valid_cfg[] = {
    9, 0x02, 32, 0, 1, 1, 0, 0x80, 100,
    9, 0x04, 0, 0, 2, 0x08, 0x06, 0x50, 0,
    7, 0x05, 0x81, 0x02, 0x00, 0x02, 0,
    7, 0x05, 0x02, 0x02, 0x00, 0x02, 0
};

static const uint8_t k_composite_cfg[] = {
    9, 0x02, 57, 0, 2, 1, 0, 0x80, 100,
    9, 0x04, 0, 0, 1, 0x03, 0x01, 0x01, 0,
    9, 0x21, 0x11, 0x01, 0x00, 0x01, 0x22, 63, 0,
    7, 0x05, 0x81, 0x03, 8, 0, 10,
    9, 0x04, 1, 0, 2, 0x08, 0x06, 0x50, 0,
    7, 0x05, 0x82, 0x02, 64, 0, 0,
    7, 0x05, 0x03, 0x02, 64, 0, 0
};

static const uint8_t k_hid_only_cfg[] = {
    9, 0x02, 25, 0, 1, 1, 0, 0x80, 50,
    9, 0x04, 0, 0, 1, 0x03, 0x01, 0x01, 0,
    7, 0x05, 0x81, 0x03, 8, 0, 10
};

static const uint8_t k_unsupported_subclass_cfg[] = {
    9, 0x02, 32, 0, 1, 1, 0, 0x80, 100,
    9, 0x04, 0, 0, 2, 0x08, 0x01, 0x50, 0,
    7, 0x05, 0x81, 0x02, 0x00, 0x02, 0,
    7, 0x05, 0x02, 0x02, 0x00, 0x02, 0
};

static const uint8_t k_unsupported_protocol_cfg[] = {
    9, 0x02, 32, 0, 1, 1, 0, 0x80, 100,
    9, 0x04, 0, 0, 2, 0x08, 0x06, 0x62, 0,
    7, 0x05, 0x81, 0x02, 0x00, 0x02, 0,
    7, 0x05, 0x02, 0x02, 0x00, 0x02, 0
};

static const uint8_t k_missing_out_cfg[] = {
    9, 0x02, 25, 0, 1, 1, 0, 0x80, 100,
    9, 0x04, 0, 0, 1, 0x08, 0x06, 0x50, 0,
    7, 0x05, 0x81, 0x02, 0x00, 0x02, 0
};

static const uint8_t k_nonbulk_ep_cfg[] = {
    9, 0x02, 32, 0, 1, 1, 0, 0x80, 100,
    9, 0x04, 0, 0, 2, 0x08, 0x06, 0x50, 0,
    7, 0x05, 0x81, 0x03, 8, 0, 10,
    7, 0x05, 0x02, 0x02, 0x00, 0x02, 0
};

static const uint8_t k_duplicate_in_cfg[] = {
    9, 0x02, 32, 0, 1, 1, 0, 0x80, 100,
    9, 0x04, 0, 0, 2, 0x08, 0x06, 0x50, 0,
    7, 0x05, 0x81, 0x02, 0x00, 0x02, 0,
    7, 0x05, 0x82, 0x02, 0x00, 0x02, 0
};

/* Interface 0 alt 0 + alt 1, both advertised as BOT. */
static const uint8_t k_alt_setting_cfg[] = {
    9, 0x02, 55, 0, 1, 1, 0, 0x80, 100,
    9, 0x04, 0, 0, 2, 0x08, 0x06, 0x50, 0,
    7, 0x05, 0x81, 0x02, 0x00, 0x02, 0,
    7, 0x05, 0x02, 0x02, 0x00, 0x02, 0,
    9, 0x04, 0, 1, 2, 0x08, 0x06, 0x50, 0,
    7, 0x05, 0x81, 0x02, 0x00, 0x02, 0,
    7, 0x05, 0x02, 0x02, 0x00, 0x02, 0
};

static void test_interface_discovery(void)
{
    bh_usb_msc_interface_t iface;
    assert(bh_usb_msc_find_interface(k_valid_cfg, sizeof(k_valid_cfg), &iface) ==
           BH_USB_MSC_STATUS_OK);
    assert(iface.interface_number == 0u);
    assert(iface.alternate_setting == 0u);
    assert(iface.config_value == 1u);
    assert(iface.interface_class == 0x08u);
    assert(iface.interface_subclass == 0x06u);
    assert(iface.interface_protocol == 0x50u);
    assert(iface.bulk_in.bEndpointAddress == 0x81u);
    assert(iface.bulk_in.max_packet_size == 512u);
    assert(iface.bulk_out.bEndpointAddress == 0x02u);
    assert(iface.bulk_out.max_packet_size == 512u);
    assert(iface.max_lun == 0u);

    assert(bh_usb_msc_find_interface(k_composite_cfg, sizeof(k_composite_cfg), &iface) ==
           BH_USB_MSC_STATUS_OK);
    assert(iface.interface_number == 1u);
    assert(iface.bulk_in.bEndpointAddress == 0x82u);
    assert(iface.bulk_out.bEndpointAddress == 0x03u);

    assert(bh_usb_msc_find_interface(NULL, 1u, &iface) == BH_USB_MSC_ERR_INVALID_ARG);
    assert(bh_usb_msc_find_interface(k_valid_cfg, sizeof(k_valid_cfg), NULL) ==
           BH_USB_MSC_ERR_INVALID_ARG);
    assert(bh_usb_msc_find_interface(k_valid_cfg, 8u, &iface) == BH_USB_MSC_ERR_DESCRIPTOR);
}

static void test_interface_rejections(void)
{
    bh_usb_msc_interface_t iface;
    assert(bh_usb_msc_find_interface(k_hid_only_cfg, sizeof(k_hid_only_cfg), &iface) ==
           BH_USB_MSC_ERR_NO_INTERFACE);
    assert(bh_usb_msc_find_interface(k_unsupported_subclass_cfg,
                                     sizeof(k_unsupported_subclass_cfg), &iface) ==
           BH_USB_MSC_ERR_UNSUPPORTED_SUBCLASS);
    assert(bh_usb_msc_find_interface(k_unsupported_protocol_cfg,
                                     sizeof(k_unsupported_protocol_cfg), &iface) ==
           BH_USB_MSC_ERR_UNSUPPORTED_TRANSPORT);
    assert(bh_usb_msc_find_interface(k_missing_out_cfg, sizeof(k_missing_out_cfg), &iface) ==
           BH_USB_MSC_ERR_INVALID_ENDPOINT);
    assert(bh_usb_msc_find_interface(k_nonbulk_ep_cfg, sizeof(k_nonbulk_ep_cfg), &iface) ==
           BH_USB_MSC_ERR_INVALID_ENDPOINT);
    assert(bh_usb_msc_find_interface(k_duplicate_in_cfg, sizeof(k_duplicate_in_cfg), &iface) ==
           BH_USB_MSC_ERR_INVALID_ENDPOINT);
    assert(bh_usb_msc_find_interface(k_alt_setting_cfg, sizeof(k_alt_setting_cfg), &iface) ==
           BH_USB_MSC_ERR_INVALID_ALT_SETTING);
}

static void test_class_requests_and_lun(void)
{
    bh_usb_setup_packet_t setup;
    uint8_t max_lun = 0u;
    bh_usb_msc_interface_t iface;
    assert(bh_usb_msc_make_get_max_lun_setup(2u, &setup) == BH_USB_MSC_STATUS_OK);
    assert(setup.bmRequestType == 0xA1u);
    assert(setup.bRequest == 0xFEu);
    assert(setup.wValue == 0u);
    assert(setup.wIndex == 2u);
    assert(setup.wLength == 1u);
    assert(bh_usb_msc_make_get_max_lun_setup(32u, &setup) == BH_USB_MSC_ERR_INVALID_ARG);

    assert(bh_usb_msc_make_reset_setup(1u, &setup) == BH_USB_MSC_STATUS_OK);
    assert(setup.bmRequestType == 0x21u);
    assert(setup.bRequest == 0xFFu);
    assert(setup.wIndex == 1u);
    assert(setup.wLength == 0u);

    {
        const uint8_t one[1] = { 0u };
        const uint8_t fifteen[1] = { 15u };
        const uint8_t sixteen[1] = { 16u };
        assert(bh_usb_msc_parse_max_lun_response(one, 1u, &max_lun) ==
               BH_USB_MSC_STATUS_OK && max_lun == 0u);
        assert(bh_usb_msc_parse_max_lun_response(fifteen, 1u, &max_lun) ==
               BH_USB_MSC_STATUS_OK && max_lun == 15u);
        assert(bh_usb_msc_parse_max_lun_response(sixteen, 1u, &max_lun) ==
               BH_USB_MSC_ERR_LUN_OUT_OF_RANGE);
        assert(bh_usb_msc_parse_max_lun_response(one, 0u, &max_lun) ==
               BH_USB_MSC_ERR_INVALID_ARG);
        assert(bh_usb_msc_parse_max_lun_response(NULL, 1u, &max_lun) ==
               BH_USB_MSC_ERR_INVALID_ARG);
    }

    assert(bh_usb_msc_find_interface(k_valid_cfg, sizeof(k_valid_cfg), &iface) ==
           BH_USB_MSC_STATUS_OK);
    assert(bh_usb_msc_validate_lun(&iface, 0u) == BH_USB_MSC_STATUS_OK);
    assert(bh_usb_msc_validate_lun(&iface, 1u) == BH_USB_MSC_ERR_LUN_OUT_OF_RANGE);
    assert(bh_usb_msc_validate_lun(NULL, 0u) == BH_USB_MSC_ERR_INVALID_ARG);
    iface.max_lun = 15u;
    assert(bh_usb_msc_validate_lun(&iface, 15u) == BH_USB_MSC_STATUS_OK);
    assert(bh_usb_msc_validate_lun(&iface, 16u) == BH_USB_MSC_ERR_LUN_OUT_OF_RANGE);
    iface.max_lun = 16u;
    assert(bh_usb_msc_validate_lun(&iface, 0u) == BH_USB_MSC_ERR_LUN_OUT_OF_RANGE);
}

int main(void)
{
    test_interface_discovery();
    test_interface_rejections();
    test_class_requests_and_lun();
    printf("PASS: test_msc_interface\n");
    return 0;
}
