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

    /* 1. Disconnect during reset */
    bh_usb_vhcd_init(&hcd);
    usb_fixture_init_keyboard(&vdev);
    assert(bh_usb_enum_init(&en, NULL, &hcd.transport_ops, &hcd,
                            &hcd.clock_ops, &hcd) == BH_USB_OK);
    assert(bh_usb_vhcd_attach(&hcd, &en, 0u, &vdev) == BH_USB_OK);
    bh_usb_vhcd_advance_ns(&hcd, &en, UINT64_C(100000000)); /* enter RESET_ASSERT */
    const bh_usb_device_t *dev = bh_usb_enum_get_device(&en, 0u);
    assert(dev && dev->state == BH_USB_DEV_RESET_ASSERT);
    assert(bh_usb_vhcd_detach(&hcd, &en, 0u) == BH_USB_OK);
    assert(bh_usb_enum_get_device(&en, 0u) == NULL);
    assert(!bh_usb_address_pool_default_busy(&en.addr_pool));
    assert(bh_usb_address_pool_active_count(&en.addr_pool) == 0u);

    /* 2. Disconnect during in-flight transfer with async cancel -> CLEANUP_WAIT */
    bh_usb_vhcd_init(&hcd);
    usb_fixture_init_mouse(&vdev);
    vdev.transfer_delay_ns = UINT64_C(100000000);
    vdev.async_cancel = true;
    assert(bh_usb_enum_init(&en, NULL, &hcd.transport_ops, &hcd,
                            &hcd.clock_ops, &hcd) == BH_USB_OK);
    assert(bh_usb_vhcd_attach(&hcd, &en, 0u, &vdev) == BH_USB_OK);
    bh_usb_vhcd_advance_ns(&hcd, &en, UINT64_C(100000000)); /* -> RESET_ASSERT */
    bh_usb_vhcd_advance_ns(&hcd, &en, UINT64_C(10000000));  /* -> RESET_RECOVERY */
    bh_usb_vhcd_advance_ns(&hcd, &en, UINT64_C(10000000));  /* -> GET_DEVICE_DESC_SHORT */
    dev = bh_usb_enum_get_device(&en, 0u);
    assert(dev && dev->tx_in_flight);

    assert(bh_usb_vhcd_detach(&hcd, &en, 0u) == BH_USB_OK);
    dev = bh_usb_enum_get_device(&en, 0u);
    assert(dev && dev->state == BH_USB_DEV_CLEANUP_WAIT);
    assert(bh_usb_address_pool_default_busy(&en.addr_pool));
    /* Reattach must be refused while cancel is still pending */
    assert(bh_usb_vhcd_attach(&hcd, &en, 0u, &vdev) == BH_USB_ERR_BUSY);

    /* Once transport completes cancellation, resources are freed cleanly */
    bh_usb_vhcd_flush_cancelled(&hcd, &en);
    assert(bh_usb_enum_get_device(&en, 0u) == NULL);
    assert(!bh_usb_address_pool_default_busy(&en.addr_pool));
    assert(bh_usb_address_pool_active_count(&en.addr_pool) == 0u);

    /* Reconnect succeeds with fresh generation */
    vdev.async_cancel = false;
    vdev.transfer_delay_ns = 0u;
    assert(bh_usb_vhcd_attach(&hcd, &en, 0u, &vdev) == BH_USB_OK);
    bh_usb_vhcd_run_until_settled(&hcd, &en, UINT64_C(5000000), 100u);
    dev = bh_usb_enum_get_device(&en, 0u);
    assert(dev && dev->state == BH_USB_DEV_CONFIGURED && dev->generation == 2u);

    /* 3. Reset failure cleans up cleanly */
    bh_usb_vhcd_init(&hcd);
    usb_fixture_init_keyboard(&vdev);
    vdev.fail_reset = true;
    assert(bh_usb_enum_init(&en, NULL, &hcd.transport_ops, &hcd,
                            &hcd.clock_ops, &hcd) == BH_USB_OK);
    assert(bh_usb_vhcd_attach(&hcd, &en, 0u, &vdev) == BH_USB_OK);
    bh_usb_vhcd_run_until_settled(&hcd, &en, UINT64_C(10000000), 50u);
    dev = bh_usb_enum_get_device(&en, 0u);
    assert(dev && dev->state == BH_USB_DEV_FAILED && dev->last_error == BH_USB_ERR_IO);

    printf("PASS: test_disconnect\n");
    return 0;
}
