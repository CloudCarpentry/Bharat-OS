// SPDX-License-Identifier: MIT
#include <assert.h>
#include <stdio.h>
#include "usb_test_fixtures.h"
#include "usb_virtual_hcd.h"

static void expect_failed(void (*init_fn)(bh_usb_vdev_t *), bh_usb_status_t expected_err)
{
    bh_usb_vhcd_t hcd;
    bh_usb_enumerator_t en;
    bh_usb_vdev_t vdev;

    bh_usb_vhcd_init(&hcd);
    init_fn(&vdev);
    assert(bh_usb_enum_init(&en, NULL, &hcd.transport_ops, &hcd,
                            &hcd.clock_ops, &hcd) == BH_USB_OK);
    assert(bh_usb_vhcd_attach(&hcd, &en, 0u, &vdev) == BH_USB_OK);
    bh_usb_vhcd_run_until_settled(&hcd, &en, UINT64_C(5000000), 100u);

    const bh_usb_device_t *dev = bh_usb_enum_get_device(&en, 0u);
    assert(dev != NULL);
    assert(dev->state == BH_USB_DEV_FAILED);
    assert(!dev->configured);
    assert(!dev->ready_for_class_drivers);
    assert(dev->last_error == expected_err);
    assert(bh_usb_address_pool_active_count(&en.addr_pool) == 0u);
    assert(!bh_usb_address_pool_default_busy(&en.addr_pool));
}

int main(void)
{
    expect_failed(usb_fixture_init_bad_short_desc, BH_USB_ERR_DESCRIPTOR);
    expect_failed(usb_fixture_init_bad_full_desc_mps, BH_USB_ERR_DESCRIPTOR);
    expect_failed(usb_fixture_init_bad_usb3_version, BH_USB_ERR_DESCRIPTOR);
    expect_failed(usb_fixture_init_ls_with_bulk_ep, BH_USB_ERR_DESCRIPTOR);
    expect_failed(usb_fixture_init_hs_with_fs_bulk_ep, BH_USB_ERR_DESCRIPTOR);
    expect_failed(usb_fixture_init_bad_config_zero_len, BH_USB_ERR_DESCRIPTOR);
    expect_failed(usb_fixture_init_oversized_config, BH_USB_ERR_LIMIT);
    expect_failed(usb_fixture_init_truncated_config, BH_USB_ERR_DESCRIPTOR);

    /* Address pool exhaustion during enumeration fails explicitly */
    bh_usb_vhcd_t hcd;
    bh_usb_enumerator_t en;
    bh_usb_vdev_t vdev;
    bh_usb_enum_config_t cfg = bh_usb_enum_default_config();
    cfg.max_addresses = 1u;
    bh_usb_vhcd_init(&hcd);
    usb_fixture_init_keyboard(&vdev);
    assert(bh_usb_enum_init(&en, &cfg, &hcd.transport_ops, &hcd,
                            &hcd.clock_ops, &hcd) == BH_USB_OK);
    uint8_t held = 0u;
    assert(bh_usb_address_pool_alloc(&en.addr_pool, &held) == BH_USB_OK);
    assert(bh_usb_vhcd_attach(&hcd, &en, 0u, &vdev) == BH_USB_OK);
    bh_usb_vhcd_run_until_settled(&hcd, &en, UINT64_C(5000000), 100u);
    const bh_usb_device_t *dev = bh_usb_enum_get_device(&en, 0u);
    assert(dev && dev->state == BH_USB_DEV_FAILED);
    assert(dev->last_error == BH_USB_ERR_NO_ADDRESS);

    /* STALL on control request fails cleanly */
    bh_usb_vhcd_init(&hcd);
    usb_fixture_init_mouse(&vdev);
    vdev.stall_all = true;
    assert(bh_usb_enum_init(&en, NULL, &hcd.transport_ops, &hcd,
                            &hcd.clock_ops, &hcd) == BH_USB_OK);
    assert(bh_usb_vhcd_attach(&hcd, &en, 0u, &vdev) == BH_USB_OK);
    bh_usb_vhcd_run_until_settled(&hcd, &en, UINT64_C(5000000), 100u);
    dev = bh_usb_enum_get_device(&en, 0u);
    assert(dev && dev->state == BH_USB_DEV_FAILED && dev->last_error == BH_USB_ERR_STALL);

    /* Short initial device descriptor (< 8 bytes) rejected */
    bh_usb_vhcd_init(&hcd);
    usb_fixture_init_mouse(&vdev);
    vdev.force_short_device_desc = true;
    vdev.max_short_device_desc_bytes = 4u;
    assert(bh_usb_enum_init(&en, NULL, &hcd.transport_ops, &hcd,
                            &hcd.clock_ops, &hcd) == BH_USB_OK);
    assert(bh_usb_vhcd_attach(&hcd, &en, 0u, &vdev) == BH_USB_OK);
    bh_usb_vhcd_run_until_settled(&hcd, &en, UINT64_C(5000000), 100u);
    dev = bh_usb_enum_get_device(&en, 0u);
    assert(dev && dev->state == BH_USB_DEV_FAILED && dev->last_error == BH_USB_ERR_DESCRIPTOR);

    printf("PASS: test_malformed_device\n");
    return 0;
}
