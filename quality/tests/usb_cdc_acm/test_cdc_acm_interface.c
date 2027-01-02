// SPDX-License-Identifier: MIT
#include "usb_cdc_acm.h"
#include "cdc_acm_test_fixtures.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>

int main(void)
{
    uint8_t control_iface = 0u, data_iface = 0u;
    bh_usb_endpoint_desc_t bulk_in = {0}, bulk_out = {0}, intr_in = {0};

    bh_usb_cdc_acm_status_t st = bh_usb_cdc_acm_find_interface(
        k_valid_cdc_acm_cfg, sizeof(k_valid_cdc_acm_cfg),
        &control_iface, &data_iface,
        &bulk_in, &bulk_out, &intr_in);

    assert(st == BH_USB_CDC_ACM_STATUS_OK);
    assert(control_iface == 0u);
    assert(data_iface == 1u);
    assert(bulk_in.bEndpointAddress == 0x81u);
    assert(bulk_out.bEndpointAddress == 0x02u);

    printf("PASS: test_interface_discovery\n");

    /* --- Test 2: Rejection of HID-only config --- */
    bh_usb_cdc_acm_status_t rej = bh_usb_cdc_acm_find_interface(
        k_hid_only_cfg, sizeof(k_hid_only_cfg),
        &control_iface, &data_iface,
        &bulk_in, &bulk_out, &intr_in);
    assert(rej == BH_USB_CDC_ACM_ERR_NO_INTERFACE);

    printf("PASS: test_interface_rejection_hid_only\n");

    /* --- Test 3: Rejection of unsupported ACM subclass --- */
    bh_usb_cdc_acm_status_t rej2 = bh_usb_cdc_acm_find_interface(
        k_unsupported_subclass_cfg, sizeof(k_unsupported_subclass_cfg),
        &control_iface, &data_iface,
        &bulk_in, &bulk_out, &intr_in);
    assert(rej2 == BH_USB_CDC_ACM_ERR_NO_INTERFACE);

    printf("PASS: test_interface_rejection_unsupported_sub_class\n");

    /* --- Test 4: Rejection of unsupported protocol --- */
    bh_usb_cdc_acm_status_t rej3 = bh_usb_cdc_acm_find_interface(
        k_unsupported_protocol_cfg, sizeof(k_unsupported_protocol_cfg),
        &control_iface, &data_iface,
        &bulk_in, &bulk_out, &intr_in);
    assert(rej3 == BH_USB_CDC_ACM_ERR_UNSUPPORTED_PROTOCOL);

    printf("PASS: test_interface_rejection_unsupported_protocol\n");

    /* --- Test 5: Rejection of missing bulk OUT endpoint --- */
    bh_usb_cdc_acm_status_t rej4 = bh_usb_cdc_acm_find_interface(
        k_missing_out_cfg, sizeof(k_missing_out_cfg),
        &control_iface, &data_iface,
        &bulk_in, &bulk_out, &intr_in);
    assert(rej4 == BH_USB_CDC_ACM_ERR_NO_INTERFACE);

    printf("PASS: test_interface_rejection_missing_out\n");

    /* --- Test 6: Rejection of non-bulk endpoint used instead of bulk --- */
    bh_usb_cdc_acm_status_t rej5 = bh_usb_cdc_acm_find_interface(
        k_nonbulk_ep_cfg, sizeof(k_nonbulk_ep_cfg),
        &control_iface, &data_iface,
        &bulk_in, &bulk_out, &intr_in);
    assert(rej5 == BH_USB_CDC_ACM_ERR_NO_INTERFACE);

    printf("PASS: test_interface_rejection_nonbulk_ep\n");

    /* --- Test 7: Rejection of alternate setting 1 --- */
    bh_usb_cdc_acm_status_t rej6 = bh_usb_cdc_acm_find_interface(
        k_alt_setting_cfg, sizeof(k_alt_setting_cfg),
        &control_iface, &data_iface,
        &bulk_in, &bulk_out, &intr_in);
    assert(rej6 == BH_USB_CDC_ACM_ERR_DESCRIPTOR);

    printf("PASS: test_interface_rejection_alt_setting\n");

    printf("ALL TESTS PASSED\n");
    return 0;
}