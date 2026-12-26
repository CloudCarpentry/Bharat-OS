// SPDX-License-Identifier: MIT
#include <assert.h>
#include <stdio.h>
#include "usb_test_fixtures.h"
#include "usb_virtual_hcd.h"

int main(void)
{
    bh_usb_vhcd_t hcd;
    bh_usb_enumerator_t en;
    bh_usb_vdev_t vdevs[4];

    bh_usb_vhcd_init(&hcd);
    usb_fixture_init_keyboard(&vdevs[0]);
    usb_fixture_init_mouse(&vdevs[1]);
    usb_fixture_init_mass_storage(&vdevs[2]);
    usb_fixture_init_composite(&vdevs[3]);

    assert(bh_usb_enum_init(&en, NULL, &hcd.transport_ops, &hcd,
                            &hcd.clock_ops, &hcd) == BH_USB_OK);

    /* Attach all 4 simultaneously: default address 0 must serialize cleanly */
    for (uint32_t p = 0u; p < 4u; p++) {
        assert(bh_usb_vhcd_attach(&hcd, &en, p, &vdevs[p]) == BH_USB_OK);
    }

    bh_usb_vhcd_run_until_settled(&hcd, &en, UINT64_C(2000000), 400u);

    assert(!hcd.duplicate_addr_detected);
    assert(en.completed_enumerations == 4u);
    assert(en.failed_enumerations == 0u);
    assert(bh_usb_address_pool_active_count(&en.addr_pool) == 4u);
    assert(!bh_usb_address_pool_default_busy(&en.addr_pool));

    for (uint32_t p = 0u; p < 4u; p++) {
        const bh_usb_device_t *d = bh_usb_enum_get_device(&en, p);
        assert(d && d->state == BH_USB_DEV_CONFIGURED && d->ready_for_class_drivers);
        for (uint32_t q = p + 1u; q < 4u; q++) {
            const bh_usb_device_t *d2 = bh_usb_enum_get_device(&en, q);
            assert(d->address != d2->address);
            assert(d->generation != d2->generation);
        }
    }

    /* Detach one device; the others remain configured and unaffected */
    assert(bh_usb_vhcd_detach(&hcd, &en, 1u) == BH_USB_OK);
    assert(bh_usb_enum_get_device(&en, 1u) == NULL);
    assert(bh_usb_address_pool_active_count(&en.addr_pool) == 3u);
    for (uint32_t p = 0u; p < 4u; p++) {
        if (p == 1u) {
            continue;
        }
        const bh_usb_device_t *d = bh_usb_enum_get_device(&en, p);
        assert(d && d->state == BH_USB_DEV_CONFIGURED);
    }

    /* Two independent enumerator instances do not share state (reentrancy check) */
    bh_usb_vhcd_t hcd2;
    bh_usb_enumerator_t en2;
    bh_usb_vdev_t vdev2;
    bh_usb_vhcd_init(&hcd2);
    usb_fixture_init_serial_cdc(&vdev2);
    assert(bh_usb_enum_init(&en2, NULL, &hcd2.transport_ops, &hcd2,
                            &hcd2.clock_ops, &hcd2) == BH_USB_OK);
    assert(bh_usb_vhcd_attach(&hcd2, &en2, 0u, &vdev2) == BH_USB_OK);
    bh_usb_vhcd_run_until_settled(&hcd2, &en2, UINT64_C(5000000), 100u);
    const bh_usb_device_t *d_ind = bh_usb_enum_get_device(&en2, 0u);
    assert(d_ind && d_ind->state == BH_USB_DEV_CONFIGURED && d_ind->address == 1u);
    assert(bh_usb_address_pool_active_count(&en.addr_pool) == 3u);

    printf("PASS: test_multiple_devices\n");
    return 0;
}
