// SPDX-License-Identifier: MIT
/* BH-USB-002R Task 1.1: default-address ownership lifecycle. */
#include <assert.h>
#include <stdio.h>
#include "usb_test_fixtures.h"
#include "usb_virtual_hcd.h"

static void test_simultaneous_attachments(void)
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
    for (uint32_t p = 0u; p < 4u; p++) {
        assert(bh_usb_vhcd_attach(&hcd, &en, p, &vdevs[p]) == BH_USB_OK);
    }

    /* Advance in small steps and verify the default-address invariant. */
    uint32_t steps = 0u;
    for (; steps < 400u; steps++) {
        bh_usb_vhcd_advance_ns(&hcd, &en, UINT64_C(2000000));
        uint32_t holders = 0u;
        uint32_t addr0_tx = 0u;
        uint32_t owner_port = 0xFFFFFFFFu;
        for (uint32_t i = 0u; i < BH_USB_ENUM_MAX_DEVICES; i++) {
            const bh_usb_device_t *d = &en.devices[i];
            if (!d->in_use) {
                continue;
            }
            if (d->holds_default_addr) {
                holders++;
                owner_port = d->port;
            }
            if (d->tx_in_flight && d->active_tx_address == 0u) {
                addr0_tx++;
                /* Only the port holding default ownership may talk at 0. */
                assert(d->holds_default_addr);
            }
        }
        assert(holders <= 1u);
        assert(addr0_tx <= 1u);
        (void)owner_port;
        bool busy = false;
        for (uint32_t i = 0u; i < BH_USB_ENUM_MAX_DEVICES; i++) {
            const bh_usb_device_t *d = &en.devices[i];
            if (d->in_use && d->state != BH_USB_DEV_CONFIGURED &&
                d->state != BH_USB_DEV_FAILED &&
                d->state != BH_USB_DEV_DISCONNECTED) {
                busy = true;
                break;
            }
        }
        if (!busy) {
            break;
        }
    }
    assert(en.completed_enumerations == 4u);
    assert(en.failed_enumerations == 0u);
    assert(!hcd.duplicate_addr_detected);
    assert(!bh_usb_address_pool_default_busy(&en.addr_pool));
    assert(bh_usb_address_pool_active_count(&en.addr_pool) == 4u);
    for (uint32_t p = 0u; p < 4u; p++) {
        const bh_usb_device_t *d = bh_usb_enum_get_device(&en, p);
        assert(d && d->state == BH_USB_DEV_CONFIGURED);
        assert(d->address == vdevs[p].current_address);
        assert(!d->holds_default_addr);
    }
}

static void test_default_owner_serialization(void)
{
    bh_usb_vhcd_t hcd;
    bh_usb_enumerator_t en;
    bh_usb_vdev_t a;
    bh_usb_vdev_t b;
    bh_usb_enum_config_t cfg = bh_usb_enum_default_config();
    cfg.default_addr_wait_ns = UINT64_C(50000000);

    bh_usb_vhcd_init(&hcd);
    usb_fixture_init_mouse(&a);
    usb_fixture_init_mouse(&b);
    /* Slow transfers make overlap between the two ports visible. */
    a.transfer_delay_ns = UINT64_C(10000000);
    b.transfer_delay_ns = UINT64_C(10000000);
    assert(bh_usb_enum_init(&en, &cfg, &hcd.transport_ops, &hcd,
                            &hcd.clock_ops, &hcd) == BH_USB_OK);
    assert(bh_usb_vhcd_attach(&hcd, &en, 0u, &a) == BH_USB_OK);
    assert(bh_usb_vhcd_attach(&hcd, &en, 1u, &b) == BH_USB_OK);

    bh_usb_vhcd_advance_ns(&hcd, &en, UINT64_C(100000000)); /* debounce expires */
    const bh_usb_device_t *d0 = bh_usb_enum_get_device(&en, 0u);
    const bh_usb_device_t *d1 = bh_usb_enum_get_device(&en, 1u);
    assert(d0 && d0->holds_default_addr);
    assert(d0->state == BH_USB_DEV_RESET_ASSERT);
    /* The second device must wait, not reset or use address zero. */
    assert(d1 && !d1->holds_default_addr);
    assert(d1->state == BH_USB_DEV_DEFAULT_ADDR_WAIT);
    assert(!d1->tx_in_flight);
    assert(bh_usb_address_pool_acquire_default(&en.addr_pool, 1u) == BH_USB_ERR_BUSY);

    bh_usb_vhcd_run_until_settled(&hcd, &en, UINT64_C(2000000), 300u);
    assert(en.completed_enumerations == 2u);
    assert(!hcd.duplicate_addr_detected);
    assert(!bh_usb_address_pool_default_busy(&en.addr_pool));
}

static void test_default_wait_timeout(void)
{
    bh_usb_vhcd_t hcd;
    bh_usb_enumerator_t en;
    bh_usb_vdev_t vdev;
    bh_usb_enum_config_t cfg = bh_usb_enum_default_config();
    cfg.default_addr_wait_ns = UINT64_C(20000000); /* 20 ms */

    bh_usb_vhcd_init(&hcd);
    usb_fixture_init_keyboard(&vdev);
    assert(bh_usb_enum_init(&en, &cfg, &hcd.transport_ops, &hcd,
                            &hcd.clock_ops, &hcd) == BH_USB_OK);
    /* Simulate another port owning default address 0. */
    assert(bh_usb_address_pool_acquire_default(&en.addr_pool, 9u) == BH_USB_OK);
    assert(bh_usb_vhcd_attach(&hcd, &en, 0u, &vdev) == BH_USB_OK);

    bh_usb_vhcd_advance_ns(&hcd, &en, UINT64_C(100000000)); /* debounce */
    const bh_usb_device_t *d = bh_usb_enum_get_device(&en, 0u);
    assert(d && d->state == BH_USB_DEV_DEFAULT_ADDR_WAIT);
    assert(!d->holds_default_addr);

    bh_usb_vhcd_advance_ns(&hcd, &en, UINT64_C(10000000)); /* wait half */
    d = bh_usb_enum_get_device(&en, 0u);
    assert(d && d->state == BH_USB_DEV_DEFAULT_ADDR_WAIT);

    bh_usb_vhcd_advance_ns(&hcd, &en, UINT64_C(15000000)); /* exceeded */
    d = bh_usb_enum_get_device(&en, 0u);
    assert(d && d->state == BH_USB_DEV_FAILED);
    assert(d->last_error == BH_USB_ERR_TIMEOUT);
    assert(d->fail_reason == BH_USB_FAIL_REASON_TIMEOUT);
    assert(!d->holds_default_addr);
    assert(en.failed_enumerations == 1u);

    /* The unrelated owner was not affected. */
    assert(bh_usb_address_pool_default_busy(&en.addr_pool));
    assert(bh_usb_address_pool_release_default(&en.addr_pool, 9u) == BH_USB_OK);
}

static void test_reset_failure_keeps_ownership(void)
{
    bh_usb_vhcd_t hcd;
    bh_usb_enumerator_t en;
    bh_usb_vdev_t vdev;

    bh_usb_vhcd_init(&hcd);
    usb_fixture_init_keyboard(&vdev);
    vdev.fail_reset = true;
    assert(bh_usb_enum_init(&en, NULL, &hcd.transport_ops, &hcd,
                            &hcd.clock_ops, &hcd) == BH_USB_OK);
    assert(bh_usb_vhcd_attach(&hcd, &en, 0u, &vdev) == BH_USB_OK);
    bh_usb_vhcd_run_until_settled(&hcd, &en, UINT64_C(5000000), 100u);

    const bh_usb_device_t *d = bh_usb_enum_get_device(&en, 0u);
    assert(d && d->state == BH_USB_DEV_FAILED);
    assert(d->last_error == BH_USB_ERR_IO);
    assert(d->degraded);
    assert(d->quarantined);
    /* Device could still answer at 0: ownership must stay reserved. */
    assert(d->holds_default_addr);
    assert(bh_usb_address_pool_default_busy(&en.addr_pool));
    /* Reattach on the same port is refused while ownership is unresolved. */
    assert(bh_usb_vhcd_attach(&hcd, &en, 0u, &vdev) == BH_USB_ERR_BUSY);
}

int main(void)
{
    test_simultaneous_attachments();
    test_default_owner_serialization();
    test_default_wait_timeout();
    test_reset_failure_keeps_ownership();
    printf("PASS: test_default_address_lifecycle\n");
    return 0;
}
