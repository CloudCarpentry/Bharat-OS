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
    bh_usb_vdev_t vdevs[4];
    uint64_t events = 0u;

    bh_usb_vhcd_init(&hcd);
    usb_fixture_init_keyboard(&vdevs[0]);
    usb_fixture_init_mouse(&vdevs[1]);
    usb_fixture_init_mass_storage(&vdevs[2]);
    usb_fixture_init_composite(&vdevs[3]);
    assert(bh_usb_enum_init(&en, NULL, &hcd.transport_ops, &hcd,
                            &hcd.clock_ops, &hcd) == BH_USB_OK);

    for (uint32_t iter = 0u; iter < 5000u; iter++) {
        uint32_t port = iter % 4u;
        /* attach */
        (void)bh_usb_vhcd_attach(&hcd, &en, port, &vdevs[port]);
        events++;
        /* tick */
        bh_usb_vhcd_advance_ns(&hcd, &en, UINT64_C(5000000));
        events++;
        /* detach */
        (void)bh_usb_vhcd_detach(&hcd, &en, port);
        events++;
        bh_usb_vhcd_advance_ns(&hcd, &en, UINT64_C(1000000));
        events++;
        if (events >= 20000u) break;
    }

    /* final settle */
    bh_usb_vhcd_run_until_settled(&hcd, &en, UINT64_C(5000000), 200u);

    printf("PASS: test_stress_usb events=%llu\\n", (unsigned long long)events);
    return 0;
}