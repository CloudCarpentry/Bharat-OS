// SPDX-License-Identifier: MIT
/* BH-USB-002R Task 1.3: bounded cleanup and recovery. */
#include <assert.h>
#include <stdio.h>
#include "usb_test_fixtures.h"
#include "usb_virtual_hcd.h"

static void drive_to_in_flight(bh_usb_vhcd_t *hcd, bh_usb_enumerator_t *en,
                               bh_usb_vdev_t *vdev, uint32_t port)
{
    assert(bh_usb_vhcd_attach(hcd, en, port, vdev) == BH_USB_OK);
    bh_usb_vhcd_advance_ns(hcd, en, UINT64_C(100000000));
    bh_usb_vhcd_advance_ns(hcd, en, UINT64_C(10000000));
    bh_usb_vhcd_advance_ns(hcd, en, UINT64_C(10000000));
    const bh_usb_device_t *d = bh_usb_enum_get_device(en, port);
    assert(d && d->tx_in_flight);
}

static bh_usb_enum_config_t small_cfg(void)
{
    bh_usb_enum_config_t cfg = bh_usb_enum_default_config();
    cfg.transfer_timeout_ns = UINT64_C(20000000);
    cfg.cleanup_timeout_ns = UINT64_C(40000000);
    cfg.recovery_timeout_ns = UINT64_C(40000000);
    cfg.max_cancel_retries = 1u;
    cfg.max_recovery_retries = 1u;
    return cfg;
}

static void test_port_recovery_succeeds(void)
{
    bh_usb_vhcd_t hcd;
    bh_usb_enumerator_t en;
    bh_usb_vdev_t vdev;
    bh_usb_enum_config_t cfg = small_cfg();

    bh_usb_vhcd_init(&hcd);
    usb_fixture_init_mouse(&vdev);
    vdev.transfer_delay_ns = UINT64_C(100000000);
    vdev.fail_cancel = true;
    assert(bh_usb_enum_init(&en, &cfg, &hcd.transport_ops, &hcd,
                            &hcd.clock_ops, &hcd) == BH_USB_OK);
    drive_to_in_flight(&hcd, &en, &vdev, 0u);
    /* Timeout on a connected device: cancel fails, port recovery frees. */
    bh_usb_vhcd_advance_ns(&hcd, &en, UINT64_C(25000000));

    const bh_usb_device_t *d = NULL;
    for (uint32_t i = 0u; i < 50u; i++) {
        bh_usb_vhcd_advance_ns(&hcd, &en, UINT64_C(5000000));
        d = bh_usb_enum_get_device(&en, 0u);
        if (d && d->state == BH_USB_DEV_FAILED) {
            break;
        }
    }
    d = bh_usb_enum_get_device(&en, 0u);
    assert(d && d->state == BH_USB_DEV_FAILED);
    assert(!d->quarantined);
    assert(en.port_recoveries >= 1u);
    assert(en.controller_recoveries == 0u);
    assert(!bh_usb_address_pool_default_busy(&en.addr_pool));
    assert(bh_usb_vhcd_pending_count(&hcd) == 0u);
}

static void test_controller_recovery_succeeds(void)
{
    bh_usb_vhcd_t hcd;
    bh_usb_enumerator_t en;
    bh_usb_vdev_t vdev;
    bh_usb_enum_config_t cfg = small_cfg();

    bh_usb_vhcd_init(&hcd);
    usb_fixture_init_mouse(&vdev);
    vdev.transfer_delay_ns = UINT64_C(100000000);
    vdev.fail_cancel = true;
    vdev.fail_port_recover = true;
    assert(bh_usb_enum_init(&en, &cfg, &hcd.transport_ops, &hcd,
                            &hcd.clock_ops, &hcd) == BH_USB_OK);
    drive_to_in_flight(&hcd, &en, &vdev, 0u);
    bh_usb_vhcd_advance_ns(&hcd, &en, UINT64_C(25000000));

    const bh_usb_device_t *d = NULL;
    for (uint32_t i = 0u; i < 100u; i++) {
        bh_usb_vhcd_advance_ns(&hcd, &en, UINT64_C(5000000));
        d = bh_usb_enum_get_device(&en, 0u);
        if (d && d->state == BH_USB_DEV_FAILED) {
            break;
        }
    }
    d = bh_usb_enum_get_device(&en, 0u);
    assert(d && d->state == BH_USB_DEV_FAILED);
    assert(!d->quarantined);
    assert(en.port_recoveries == 0u);
    assert(en.controller_recoveries >= 1u);
    assert(!en.controller_degraded);
    assert(!bh_usb_address_pool_default_busy(&en.addr_pool));
    assert(bh_usb_vhcd_pending_count(&hcd) == 0u);
}

static void test_controller_recovery_fails_quarantines(void)
{
    bh_usb_vhcd_t hcd;
    bh_usb_enumerator_t en;
    bh_usb_vdev_t vdev;
    bh_usb_enum_config_t cfg = small_cfg();

    bh_usb_vhcd_init(&hcd);
    usb_fixture_init_mouse(&vdev);
    vdev.transfer_delay_ns = UINT64_C(100000000);
    vdev.fail_cancel = true;
    vdev.fail_port_recover = true;
    assert(bh_usb_enum_init(&en, &cfg, &hcd.transport_ops, &hcd,
                            &hcd.clock_ops, &hcd) == BH_USB_OK);
    drive_to_in_flight(&hcd, &en, &vdev, 0u);
    hcd.fail_controller_recover = true;
    bh_usb_vhcd_advance_ns(&hcd, &en, UINT64_C(25000000));

    for (uint32_t i = 0u; i < 100u; i++) {
        bh_usb_vhcd_advance_ns(&hcd, &en, UINT64_C(5000000));
        const bh_usb_device_t *d = bh_usb_enum_get_device(&en, 0u);
        if (d && d->state == BH_USB_DEV_QUARANTINED) {
            break;
        }
    }
    const bh_usb_device_t *d = bh_usb_enum_get_device(&en, 0u);
    assert(d && d->state == BH_USB_DEV_QUARANTINED);
    assert(d->quarantined && d->degraded);
    assert(en.controller_degraded);
    assert(bh_usb_address_pool_default_busy(&en.addr_pool));

    /* Reclaim is refused until recovery is confirmed. */
    assert(bh_usb_enum_reclaim_quarantined(&en, 0u) != BH_USB_OK);
    d = bh_usb_enum_get_device(&en, 0u);
    assert(d && d->state == BH_USB_DEV_QUARANTINED);

    hcd.fail_controller_recover = false;
    vdev.fail_port_recover = false;
    assert(bh_usb_enum_reclaim_quarantined(&en, 0u) == BH_USB_OK);
    d = bh_usb_enum_get_device(&en, 0u);
    assert(d && d->state == BH_USB_DEV_FAILED);
    assert(!d->quarantined && !d->degraded);
    assert(!bh_usb_address_pool_default_busy(&en.addr_pool));
    assert(!en.controller_degraded);
}

int main(void)
{
    test_port_recovery_succeeds();
    test_controller_recovery_succeeds();
    test_controller_recovery_fails_quarantines();
    printf("PASS: test_cleanup_recovery\n");
    return 0;
}
