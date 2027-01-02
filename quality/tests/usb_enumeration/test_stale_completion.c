// SPDX-License-Identifier: MIT
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "usb_test_fixtures.h"
#include "usb_virtual_hcd.h"

int main(void)
{
    bh_usb_vhcd_t hcd;
    bh_usb_enumerator_t en;
    bh_usb_vdev_t vdev;

    /* Duplicate completions delivered automatically are ignored safely */
    bh_usb_vhcd_init(&hcd);
    usb_fixture_init_keyboard(&vdev);
    vdev.duplicate_completion = true;
    assert(bh_usb_enum_init(&en, NULL, &hcd.transport_ops, &hcd,
                            &hcd.clock_ops, &hcd) == BH_USB_OK);
    assert(bh_usb_vhcd_attach(&hcd, &en, 0u, &vdev) == BH_USB_OK);
    bh_usb_vhcd_run_until_settled(&hcd, &en, UINT64_C(5000000), 100u);

    const bh_usb_device_t *dev = bh_usb_enum_get_device(&en, 0u);
    assert(dev && dev->state == BH_USB_DEV_CONFIGURED);
    assert(en.stale_completions_ignored >= 1u);

    /* Explicit bogus transaction_id completion is rejected as BH_USB_ERR_STALE */
    bh_usb_completion_t stale;
    memset(&stale, 0, sizeof(stale));
    stale.transaction_id = 0xDEADBEEFULL;
    stale.port = 0u;
    stale.device_address = dev->address;
    stale.status = BH_USB_ERR_STALL;
    stale.bytes_transferred = 0u;
    uint64_t before = en.stale_completions_ignored;
    assert(bh_usb_vhcd_inject_completion(&hcd, &en, &stale) == BH_USB_ERR_STALE);
    assert(en.stale_completions_ignored == before + 1u);
    assert(dev->state == BH_USB_DEV_CONFIGURED);

    /* Zero transaction_id rejected as INVALID_ARG */
    stale.transaction_id = 0u;
    assert(bh_usb_vhcd_inject_completion(&hcd, &en, &stale) == BH_USB_ERR_INVALID_ARG);

    /* Completion for non-existent port ignored safely */
    stale.transaction_id = 42u;
    stale.port = 7u;
    assert(bh_usb_vhcd_inject_completion(&hcd, &en, &stale) == BH_USB_ERR_STALE);

    printf("PASS: test_stale_completion\n");
    return 0;
}
