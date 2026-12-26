// SPDX-License-Identifier: MIT
/* BH-USB-002R Task 1.7/1.9: port state validation and fault injection. */
#include <assert.h>
#include <stdio.h>
#include "usb_test_fixtures.h"
#include "usb_virtual_hcd.h"

static void test_overcurrent(void)
{
    bh_usb_vhcd_t hcd;
    bh_usb_enumerator_t en;
    bh_usb_vdev_t vdev;

    bh_usb_vhcd_init(&hcd);
    usb_fixture_init_mouse(&vdev);
    vdev.overcurrent = true;
    assert(bh_usb_enum_init(&en, NULL, &hcd.transport_ops, &hcd,
                            &hcd.clock_ops, &hcd) == BH_USB_OK);
    assert(bh_usb_vhcd_attach(&hcd, &en, 0u, &vdev) == BH_USB_OK);
    bh_usb_vhcd_advance_ns(&hcd, &en, UINT64_C(100000000));
    const bh_usb_device_t *d = bh_usb_enum_get_device(&en, 0u);
    assert(d && d->state == BH_USB_DEV_FAILED);
    assert(d->last_error == BH_USB_ERR_OVER_CURRENT);
    assert(d->fail_reason == BH_USB_FAIL_REASON_OVER_CURRENT);
    assert(!d->holds_default_addr);
    assert(!bh_usb_address_pool_default_busy(&en.addr_pool));
    assert(bh_usb_address_pool_active_count(&en.addr_pool) == 0u);
    assert(vdev.current_address == 0u);
    assert(!d->ready_for_class_drivers);
}

static void test_port_status_failure_is_not_disconnect(void)
{
    bh_usb_vhcd_t hcd;
    bh_usb_enumerator_t en;
    bh_usb_vdev_t vdev;
    bh_usb_enum_config_t cfg = bh_usb_enum_default_config();
    cfg.debounce_ns = UINT64_C(20000000);
    cfg.max_retries = 2u;

    bh_usb_vhcd_init(&hcd);
    usb_fixture_init_mouse(&vdev);
    vdev.fail_port_status = true;
    assert(bh_usb_enum_init(&en, &cfg, &hcd.transport_ops, &hcd,
                            &hcd.clock_ops, &hcd) == BH_USB_OK);
    assert(bh_usb_vhcd_attach(&hcd, &en, 0u, &vdev) == BH_USB_OK);
    bh_usb_vhcd_run_until_settled(&hcd, &en, UINT64_C(5000000), 200u);

    const bh_usb_device_t *d = bh_usb_enum_get_device(&en, 0u);
    assert(d != NULL); /* not treated as physical removal */
    assert(d->state == BH_USB_DEV_FAILED);
    assert(d->last_error == BH_USB_ERR_IO);
    assert(d->fail_reason == BH_USB_FAIL_REASON_PORT_STATUS);
    assert(hcd.ports[0].connected);
    assert(!bh_usb_address_pool_default_busy(&en.addr_pool));
    assert(bh_usb_address_pool_active_count(&en.addr_pool) == 0u);
}

static void test_unknown_status_keeps_active_address(void)
{
    bh_usb_vhcd_t hcd;
    bh_usb_enumerator_t en;
    bh_usb_vdev_t vdev;
    bh_usb_enum_config_t cfg = bh_usb_enum_default_config();
    cfg.debounce_ns = UINT64_C(20000000);
    cfg.max_addresses = 1u;
    cfg.max_retries = 2u;

    bh_usb_vhcd_init(&hcd);
    usb_fixture_init_mouse(&vdev);
    assert(bh_usb_enum_init(&en, &cfg, &hcd.transport_ops, &hcd,
                            &hcd.clock_ops, &hcd) == BH_USB_OK);
    assert(bh_usb_vhcd_attach(&hcd, &en, 0u, &vdev) == BH_USB_OK);

    /* Run until SET_ADDRESS completed and the address is assigned. */
    const bh_usb_device_t *d = NULL;
    for (uint32_t i = 0u; i < 1000u; i++) {
        bh_usb_vhcd_advance_ns(&hcd, &en, UINT64_C(2000000));
        d = bh_usb_enum_get_device(&en, 0u);
        if (d && d->state == BH_USB_DEV_SET_ADDRESS_SETTLE) {
            break;
        }
    }
    assert(d && d->state == BH_USB_DEV_SET_ADDRESS_SETTLE);
    assert(d->address_assigned && d->address != 0u);
    assert(!bh_usb_address_pool_default_busy(&en.addr_pool));
    uint8_t addr = d->address;

    /* Port status query now fails and isolation reset also fails. */
    vdev.fail_port_status = true;
    vdev.fail_reset = true;
    for (uint32_t i = 0u; i < 200u; i++) {
        bh_usb_vhcd_advance_ns(&hcd, &en, UINT64_C(5000000));
        d = bh_usb_enum_get_device(&en, 0u);
        if (d && d->state == BH_USB_DEV_QUARANTINED) {
            break;
        }
    }
    d = bh_usb_enum_get_device(&en, 0u);
    assert(d && d->state == BH_USB_DEV_QUARANTINED);
    assert(d->fail_reason == BH_USB_FAIL_REASON_PORT_STATUS);
    assert(d->quarantined && d->degraded);
    assert(bh_usb_address_pool_is_quarantined(&en.addr_pool, addr));
    uint8_t tmp = 0u;
    assert(bh_usb_address_pool_alloc(&en.addr_pool, &tmp) == BH_USB_ERR_NO_ADDRESS);
    assert(bh_usb_address_pool_active_count(&en.addr_pool) == 1u);
}

static void test_device_disconnect_during_recovery(void)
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
    vdev.disconnect_during_recovery = true;
    assert(bh_usb_enum_init(&en, &cfg, &hcd.transport_ops, &hcd,
                            &hcd.clock_ops, &hcd) == BH_USB_OK);
    assert(bh_usb_vhcd_attach(&hcd, &en, 0u, &vdev) == BH_USB_OK);
    bh_usb_vhcd_advance_ns(&hcd, &en, UINT64_C(100000000));
    bh_usb_vhcd_advance_ns(&hcd, &en, UINT64_C(10000000));
    bh_usb_vhcd_advance_ns(&hcd, &en, UINT64_C(10000000));
    const bh_usb_device_t *d = bh_usb_enum_get_device(&en, 0u);
    assert(d && d->tx_in_flight);

    for (uint32_t i = 0u; i < 100u; i++) {
        bh_usb_vhcd_advance_ns(&hcd, &en, UINT64_C(5000000));
        if (bh_usb_enum_get_device(&en, 0u) == NULL) {
            break;
        }
    }
    assert(bh_usb_enum_get_device(&en, 0u) == NULL);
    assert(!bh_usb_address_pool_default_busy(&en.addr_pool));
    assert(bh_usb_address_pool_active_count(&en.addr_pool) == 0u);
    assert(bh_usb_vhcd_pending_count(&hcd) == 0u);
}

static void test_controller_stops_responding(void)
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
    assert(bh_usb_enum_init(&en, &cfg, &hcd.transport_ops, &hcd,
                            &hcd.clock_ops, &hcd) == BH_USB_OK);
    assert(bh_usb_vhcd_attach(&hcd, &en, 0u, &vdev) == BH_USB_OK);
    bh_usb_vhcd_advance_ns(&hcd, &en, UINT64_C(100000000));
    bh_usb_vhcd_advance_ns(&hcd, &en, UINT64_C(10000000));
    bh_usb_vhcd_advance_ns(&hcd, &en, UINT64_C(10000000));
    const bh_usb_device_t *d = bh_usb_enum_get_device(&en, 0u);
    assert(d && d->tx_in_flight);

    hcd.controller_dead = true;
    for (uint32_t i = 0u; i < 100u; i++) {
        bh_usb_vhcd_advance_ns(&hcd, &en, UINT64_C(5000000));
        d = bh_usb_enum_get_device(&en, 0u);
        if (d && d->state == BH_USB_DEV_QUARANTINED) {
            break;
        }
    }
    d = bh_usb_enum_get_device(&en, 0u);
    assert(d && d->state == BH_USB_DEV_QUARANTINED);
    assert(d->quarantined && d->degraded);
    assert(en.controller_degraded);
    assert(bh_usb_address_pool_default_busy(&en.addr_pool));

    /* Controller still unresponsive: reclaim must fail safely. */
    assert(bh_usb_enum_reclaim_quarantined(&en, 0u) != BH_USB_OK);
    assert(bh_usb_enum_get_device(&en, 0u) != NULL);

    hcd.controller_dead = false;
    assert(bh_usb_enum_reclaim_quarantined(&en, 0u) == BH_USB_OK);
    d = bh_usb_enum_get_device(&en, 0u);
    assert(d && d->state == BH_USB_DEV_FAILED);
    assert(!d->quarantined && !d->degraded);
    assert(!bh_usb_address_pool_default_busy(&en.addr_pool));
}

int main(void)
{
    test_overcurrent();
    test_port_status_failure_is_not_disconnect();
    test_unknown_status_keeps_active_address();
    test_device_disconnect_during_recovery();
    test_controller_stops_responding();
    printf("PASS: test_port_faults\n");
    return 0;
}
