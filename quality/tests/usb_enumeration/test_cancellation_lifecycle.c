// SPDX-License-Identifier: MIT
/* BH-USB-002R Task 1.2: cancellation and transfer lifecycle. */
#include <assert.h>
#include <stdio.h>
#include "usb_test_fixtures.h"
#include "usb_virtual_hcd.h"

static void drive_to_in_flight(bh_usb_vhcd_t *hcd, bh_usb_enumerator_t *en,
                               bh_usb_vdev_t *vdev, uint32_t port)
{
    assert(bh_usb_vhcd_attach(hcd, en, port, vdev) == BH_USB_OK);
    bh_usb_vhcd_advance_ns(hcd, en, UINT64_C(100000000)); /* debounce */
    bh_usb_vhcd_advance_ns(hcd, en, UINT64_C(10000000));  /* reset pulse */
    bh_usb_vhcd_advance_ns(hcd, en, UINT64_C(10000000));  /* recovery -> submit */
    const bh_usb_device_t *d = bh_usb_enum_get_device(en, port);
    assert(d && d->tx_in_flight);
}

static void test_cancel_succeeds_immediately(void)
{
    bh_usb_vhcd_t hcd;
    bh_usb_enumerator_t en;
    bh_usb_vdev_t vdev;

    bh_usb_vhcd_init(&hcd);
    usb_fixture_init_mouse(&vdev);
    vdev.transfer_delay_ns = UINT64_C(100000000);
    assert(bh_usb_enum_init(&en, NULL, &hcd.transport_ops, &hcd,
                            &hcd.clock_ops, &hcd) == BH_USB_OK);
    drive_to_in_flight(&hcd, &en, &vdev, 0u);
    assert(bh_usb_vhcd_detach(&hcd, &en, 0u) == BH_USB_OK);
    assert(bh_usb_enum_get_device(&en, 0u) == NULL);
    assert(!bh_usb_address_pool_default_busy(&en.addr_pool));
    assert(bh_usb_address_pool_active_count(&en.addr_pool) == 0u);
    assert(bh_usb_vhcd_pending_count(&hcd) == 0u);
}

static void test_cancel_pending_then_late_completion(void)
{
    bh_usb_vhcd_t hcd;
    bh_usb_enumerator_t en;
    bh_usb_vdev_t vdev;

    bh_usb_vhcd_init(&hcd);
    usb_fixture_init_mouse(&vdev);
    vdev.transfer_delay_ns = UINT64_C(100000000);
    vdev.async_cancel = true;
    vdev.cancel_completion_delay_ns = UINT64_C(50000000);
    assert(bh_usb_enum_init(&en, NULL, &hcd.transport_ops, &hcd,
                            &hcd.clock_ops, &hcd) == BH_USB_OK);
    drive_to_in_flight(&hcd, &en, &vdev, 0u);
    assert(bh_usb_vhcd_detach(&hcd, &en, 0u) == BH_USB_OK);

    const bh_usb_device_t *d = bh_usb_enum_get_device(&en, 0u);
    assert(d && d->state == BH_USB_DEV_CLEANUP_WAIT);
    assert(bh_usb_address_pool_default_busy(&en.addr_pool));
    assert(d->holds_default_addr);
    assert(bh_usb_vhcd_pending_count(&hcd) == 1u);

    bh_usb_vhcd_advance_ns(&hcd, &en, UINT64_C(20000000));
    d = bh_usb_enum_get_device(&en, 0u);
    assert(d && d->state == BH_USB_DEV_CLEANUP_WAIT);
    assert(bh_usb_address_pool_default_busy(&en.addr_pool));

    /* Late cancellation completion arrives and releases resources. */
    bh_usb_vhcd_advance_ns(&hcd, &en, UINT64_C(40000000));
    assert(bh_usb_enum_get_device(&en, 0u) == NULL);
    assert(!bh_usb_address_pool_default_busy(&en.addr_pool));
    assert(bh_usb_address_pool_active_count(&en.addr_pool) == 0u);
    assert(bh_usb_vhcd_pending_count(&hcd) == 0u);
}

static void test_cancel_fails_retains_resources(void)
{
    bh_usb_vhcd_t hcd;
    bh_usb_enumerator_t en;
    bh_usb_vdev_t vdev;
    bh_usb_enum_config_t cfg = bh_usb_enum_default_config();
    cfg.transfer_timeout_ns = UINT64_C(20000000);
    cfg.cleanup_timeout_ns = UINT64_C(40000000);
    cfg.recovery_timeout_ns = UINT64_C(40000000);
    cfg.max_cancel_retries = 1u;
    cfg.max_recovery_retries = 1u;

    bh_usb_vhcd_init(&hcd);
    usb_fixture_init_mouse(&vdev);
    vdev.transfer_delay_ns = UINT64_C(100000000);
    vdev.fail_cancel = true;
    vdev.fail_port_recover = true;
    assert(bh_usb_enum_init(&en, &cfg, &hcd.transport_ops, &hcd,
                            &hcd.clock_ops, &hcd) == BH_USB_OK);
    drive_to_in_flight(&hcd, &en, &vdev, 0u);
    hcd.fail_controller_recover = true;

    /* Transfer timeout triggers a failed cancellation on a live device. */
    bh_usb_vhcd_advance_ns(&hcd, &en, UINT64_C(25000000));
    const bh_usb_device_t *d = bh_usb_enum_get_device(&en, 0u);
    assert(d && d->state == BH_USB_DEV_CLEANUP_WAIT);
    assert(d->last_cancel_result == BH_USB_ERR_IO);
    /* A failed cancel must not release the default address. */
    assert(bh_usb_address_pool_default_busy(&en.addr_pool));
    assert(d->holds_default_addr);

    /* Advance through bounded cancel retry and recovery escalation. */
    for (uint32_t i = 0u; i < 100u; i++) {
        bh_usb_vhcd_advance_ns(&hcd, &en, UINT64_C(5000000));
        d = bh_usb_enum_get_device(&en, 0u);
        if (d && d->state == BH_USB_DEV_QUARANTINED) {
            break;
        }
    }
    d = bh_usb_enum_get_device(&en, 0u);
    assert(d && d->state == BH_USB_DEV_QUARANTINED);
    assert(d->degraded && d->quarantined);
    assert(d->fail_reason == BH_USB_FAIL_REASON_RECOVERY_FAILED);
    /* Terminal quarantine keeps ownership reserved. */
    assert(bh_usb_address_pool_default_busy(&en.addr_pool));
    assert(d->holds_default_addr);
    assert(en.quarantined_devices == 1u);

    /* Reclaim still fails while port/controller recovery fails. */
    assert(bh_usb_enum_reclaim_quarantined(&en, 0u) != BH_USB_OK);
    assert(bh_usb_enum_get_device(&en, 0u) != NULL);

    /* Confirmed recovery releases the quarantined resources. */
    vdev.fail_port_recover = false;
    assert(bh_usb_enum_reclaim_quarantined(&en, 0u) == BH_USB_OK);
    d = bh_usb_enum_get_device(&en, 0u);
    assert(d && d->state == BH_USB_DEV_FAILED);
    assert(!d->quarantined && !d->degraded);
    assert(!bh_usb_address_pool_default_busy(&en.addr_pool));
    assert(bh_usb_vhcd_pending_count(&hcd) == 0u);
}

static void test_cancel_never_completes(void)
{
    bh_usb_vhcd_t hcd;
    bh_usb_enumerator_t en;
    bh_usb_vdev_t vdev;
    bh_usb_enum_config_t cfg = bh_usb_enum_default_config();
    cfg.transfer_timeout_ns = UINT64_C(20000000);
    cfg.cleanup_timeout_ns = UINT64_C(40000000);
    cfg.recovery_timeout_ns = UINT64_C(40000000);
    cfg.max_cancel_retries = 1u;
    cfg.max_recovery_retries = 1u;

    bh_usb_vhcd_init(&hcd);
    usb_fixture_init_mouse(&vdev);
    vdev.transfer_delay_ns = UINT64_C(100000000);
    vdev.async_cancel = true;
    vdev.cancel_never_complete = true;
    vdev.fail_port_recover = true;
    assert(bh_usb_enum_init(&en, &cfg, &hcd.transport_ops, &hcd,
                            &hcd.clock_ops, &hcd) == BH_USB_OK);
    drive_to_in_flight(&hcd, &en, &vdev, 0u);
    hcd.fail_controller_recover = true;
    /* Timeout triggers async cancel that never completes. */
    bh_usb_vhcd_advance_ns(&hcd, &en, UINT64_C(25000000));

    const bh_usb_device_t *d = bh_usb_enum_get_device(&en, 0u);
    assert(d && d->state == BH_USB_DEV_CLEANUP_WAIT);
    /* flush must not invent a cancellation completion that never arrives. */
    bh_usb_vhcd_flush_cancelled(&hcd, &en);
    d = bh_usb_enum_get_device(&en, 0u);
    assert(d && d->state == BH_USB_DEV_CLEANUP_WAIT);

    for (uint32_t i = 0u; i < 100u; i++) {
        bh_usb_vhcd_advance_ns(&hcd, &en, UINT64_C(5000000));
        d = bh_usb_enum_get_device(&en, 0u);
        if (d && d->state == BH_USB_DEV_QUARANTINED) {
            break;
        }
    }
    d = bh_usb_enum_get_device(&en, 0u);
    assert(d && d->state == BH_USB_DEV_QUARANTINED);
    assert(bh_usb_address_pool_default_busy(&en.addr_pool));
    assert(en.cancel_retries >= 1u);
    assert(en.port_recoveries == 0u);
}

int main(void)
{
    test_cancel_succeeds_immediately();
    test_cancel_pending_then_late_completion();
    test_cancel_fails_retains_resources();
    test_cancel_never_completes();
    printf("PASS: test_cancellation_lifecycle\n");
    return 0;
}
