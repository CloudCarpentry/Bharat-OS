// SPDX-License-Identifier: MIT
#include <assert.h>
#include <stdio.h>
#include "usb_test_fixtures.h"
#include "usb_virtual_hcd.h"

int main(void)
{
    bh_usb_vhcd_t hcd;
    bh_usb_enumerator_t en;
    bh_usb_vdev_t vdev;

    /* Delayed transfer completes within timeout */
    bh_usb_vhcd_init(&hcd);
    usb_fixture_init_mouse(&vdev);
    vdev.transfer_delay_ns = UINT64_C(50000000); /* 50 ms < 500 ms */
    assert(bh_usb_enum_init(&en, NULL, &hcd.transport_ops, &hcd,
                            &hcd.clock_ops, &hcd) == BH_USB_OK);
    assert(bh_usb_vhcd_attach(&hcd, &en, 0u, &vdev) == BH_USB_OK);
    bh_usb_vhcd_run_until_settled(&hcd, &en, UINT64_C(10000000), 200u);
    const bh_usb_device_t *dev = bh_usb_enum_get_device(&en, 0u);
    assert(dev && dev->state == BH_USB_DEV_CONFIGURED);

    /* Single dropped completion triggers retry and still succeeds */
    bh_usb_vhcd_init(&hcd);
    usb_fixture_init_mouse(&vdev);
    vdev.drop_next_completion = true;
    bh_usb_enum_config_t cfg = bh_usb_enum_default_config();
    cfg.transfer_timeout_ns = UINT64_C(50000000);
    cfg.max_retries = 2u;
    assert(bh_usb_enum_init(&en, &cfg, &hcd.transport_ops, &hcd,
                            &hcd.clock_ops, &hcd) == BH_USB_OK);
    assert(bh_usb_vhcd_attach(&hcd, &en, 0u, &vdev) == BH_USB_OK);
    bh_usb_vhcd_run_until_settled(&hcd, &en, UINT64_C(10000000), 200u);
    dev = bh_usb_enum_get_device(&en, 0u);
    assert(dev && dev->state == BH_USB_DEV_CONFIGURED);
    assert(hcd.cancels >= 1u);

    /* Permanent drop exhausts retries and fails with BH_USB_ERR_TIMEOUT */
    bh_usb_vhcd_init(&hcd);
    usb_fixture_init_mouse(&vdev);
    vdev.drop_all_completions = true;
    assert(bh_usb_enum_init(&en, &cfg, &hcd.transport_ops, &hcd,
                            &hcd.clock_ops, &hcd) == BH_USB_OK);
    assert(bh_usb_vhcd_attach(&hcd, &en, 0u, &vdev) == BH_USB_OK);
    bh_usb_vhcd_run_until_settled(&hcd, &en, UINT64_C(10000000), 200u);
    dev = bh_usb_enum_get_device(&en, 0u);
    assert(dev && dev->state == BH_USB_DEV_FAILED);
    assert(dev->last_error == BH_USB_ERR_TIMEOUT);
    assert(!dev->ready_for_class_drivers);
    assert(bh_usb_address_pool_active_count(&en.addr_pool) == 0u);
    assert(!bh_usb_address_pool_default_busy(&en.addr_pool));

    printf("PASS: test_timeouts\n");
    return 0;
}
