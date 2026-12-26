// SPDX-License-Identifier: MIT
/* BH-USB-002R Task 1.4: safe address management, exhaustion and quarantine. */
#include <assert.h>
#include <stdio.h>
#include "usb_test_fixtures.h"
#include "usb_virtual_hcd.h"

static void test_pool_quarantine_states(void)
{
    bh_usb_address_pool_t pool;
    assert(bh_usb_address_pool_init(&pool, 3u) == BH_USB_OK);
    uint8_t a = 0u;
    assert(bh_usb_address_pool_alloc(&pool, &a) == BH_USB_OK);
    assert(a >= 1u && a <= 127u);
    assert(bh_usb_address_pool_mark_quarantined(&pool, a) == BH_USB_OK);
    assert(!bh_usb_address_pool_is_allocated(&pool, a));
    assert(bh_usb_address_pool_is_quarantined(&pool, a));
    /* Quarantined address cannot be released as if it were quiesced. */
    assert(bh_usb_address_pool_release(&pool, a) == BH_USB_ERR_BAD_STATE);
    assert(bh_usb_address_pool_is_quarantined(&pool, a));
    /* Allocate the remaining addresses; the quarantined one stays reserved. */
    uint8_t b = 0u;
    uint8_t c = 0u;
    assert(bh_usb_address_pool_alloc(&pool, &b) == BH_USB_OK);
    assert(bh_usb_address_pool_alloc(&pool, &c) == BH_USB_OK);
    assert(b != a && c != a && b != c);
    uint8_t d = 0u;
    assert(bh_usb_address_pool_alloc(&pool, &d) == BH_USB_ERR_NO_ADDRESS);
    /* Only verified quiescence reclaims the quarantined address. */
    assert(bh_usb_address_pool_reclaim_quarantined(&pool, a) == BH_USB_OK);
    assert(!bh_usb_address_pool_is_quarantined(&pool, a));
    assert(bh_usb_address_pool_active_count(&pool) == 2u);
    assert(bh_usb_address_pool_alloc(&pool, &d) == BH_USB_OK);
    assert(d >= 1u && d <= 127u);
    assert(d != b && d != c);
    assert(!bh_usb_address_pool_is_quarantined(&pool, a));
    assert(bh_usb_address_pool_release(&pool, b) == BH_USB_OK);
    assert(bh_usb_address_pool_release(&pool, c) == BH_USB_OK);
    assert(bh_usb_address_pool_release(&pool, d) == BH_USB_OK);
    assert(bh_usb_address_pool_active_count(&pool) == 0u);
}

static void test_address_exhaustion(void)
{
    bh_usb_vhcd_t hcd;
    bh_usb_enumerator_t en;
    bh_usb_vdev_t vdevs[2];
    bh_usb_enum_config_t cfg = bh_usb_enum_default_config();
    cfg.max_addresses = 1u;

    bh_usb_vhcd_init(&hcd);
    usb_fixture_init_keyboard(&vdevs[0]);
    usb_fixture_init_mouse(&vdevs[1]);
    assert(bh_usb_enum_init(&en, &cfg, &hcd.transport_ops, &hcd,
                            &hcd.clock_ops, &hcd) == BH_USB_OK);
    assert(bh_usb_vhcd_attach(&hcd, &en, 0u, &vdevs[0]) == BH_USB_OK);
    assert(bh_usb_vhcd_attach(&hcd, &en, 1u, &vdevs[1]) == BH_USB_OK);
    bh_usb_vhcd_run_until_settled(&hcd, &en, UINT64_C(2000000), 600u);

    const bh_usb_device_t *d0 = bh_usb_enum_get_device(&en, 0u);
    const bh_usb_device_t *d1 = bh_usb_enum_get_device(&en, 1u);
    assert(d0 && d0->state == BH_USB_DEV_CONFIGURED);
    assert(d1 && d1->state == BH_USB_DEV_FAILED);
    assert(d1->last_error == BH_USB_ERR_NO_ADDRESS);
    assert(d1->fail_reason == BH_USB_FAIL_REASON_NO_ADDRESS);
    assert(bh_usb_address_pool_active_count(&en.addr_pool) == 1u);
    assert(!bh_usb_address_pool_default_busy(&en.addr_pool));
    assert(en.completed_enumerations == 1u);
    assert(en.failed_enumerations == 1u);

    /* Freeing the first device lets the second port enumerate on reattach. */
    assert(bh_usb_vhcd_detach(&hcd, &en, 0u) == BH_USB_OK);
    assert(bh_usb_address_pool_active_count(&en.addr_pool) == 0u);
    assert(bh_usb_vhcd_detach(&hcd, &en, 1u) == BH_USB_OK);
    assert(bh_usb_vhcd_attach(&hcd, &en, 1u, &vdevs[1]) == BH_USB_OK);
    bh_usb_vhcd_run_until_settled(&hcd, &en, UINT64_C(2000000), 300u);
    d1 = bh_usb_enum_get_device(&en, 1u);
    assert(d1 && d1->state == BH_USB_DEV_CONFIGURED);
    assert(d1->address >= 1u && d1->address <= 127u);
    assert(d1->address == vdevs[1].current_address);
    assert(en.completed_enumerations == 2u);
}

static void test_failed_device_keeps_address_until_isolated(void)
{
    bh_usb_vhcd_t hcd;
    bh_usb_enumerator_t en;
    bh_usb_vdev_t vdev;
    bh_usb_enum_config_t cfg = bh_usb_enum_default_config();
    cfg.max_addresses = 1u;

    /* Descriptor failure after SET_ADDRESS: reset isolates the device first. */
    bh_usb_vhcd_init(&hcd);
    usb_fixture_init_truncated_config(&vdev);
    assert(bh_usb_enum_init(&en, &cfg, &hcd.transport_ops, &hcd,
                            &hcd.clock_ops, &hcd) == BH_USB_OK);
    assert(bh_usb_vhcd_attach(&hcd, &en, 0u, &vdev) == BH_USB_OK);
    bh_usb_vhcd_run_until_settled(&hcd, &en, UINT64_C(2000000), 400u);
    const bh_usb_device_t *d = bh_usb_enum_get_device(&en, 0u);
    assert(d && d->state == BH_USB_DEV_FAILED);
    assert(d->last_error == BH_USB_ERR_DESCRIPTOR);
    assert(hcd.ports[0].connected);
    assert(vdev.current_address == 0u); /* isolated by reset */
    assert(bh_usb_address_pool_active_count(&en.addr_pool) == 0u);
    assert(!bh_usb_address_pool_default_busy(&en.addr_pool));
    assert(!d->quarantined);

    /* If isolation reset fails, the assigned address is quarantined instead. */
    bh_usb_vhcd_init(&hcd);
    usb_fixture_init_truncated_config(&vdev);
    assert(bh_usb_enum_init(&en, &cfg, &hcd.transport_ops, &hcd,
                            &hcd.clock_ops, &hcd) == BH_USB_OK);
    assert(bh_usb_vhcd_attach(&hcd, &en, 0u, &vdev) == BH_USB_OK);
    for (uint32_t i = 0u; i < 400u; i++) {
        bh_usb_vhcd_advance_ns(&hcd, &en, UINT64_C(2000000));
        d = bh_usb_enum_get_device(&en, 0u);
        if (d && d->state == BH_USB_DEV_GET_CONFIG_FULL) {
            vdev.fail_reset = true; /* isolation will fail */
            break;
        }
    }
    d = bh_usb_enum_get_device(&en, 0u);
    assert(d && d->address_assigned);
    uint8_t addr = d->address;
    for (uint32_t i = 0u; i < 200u; i++) {
        bh_usb_vhcd_advance_ns(&hcd, &en, UINT64_C(2000000));
        d = bh_usb_enum_get_device(&en, 0u);
        if (d && d->state == BH_USB_DEV_QUARANTINED) {
            break;
        }
    }
    d = bh_usb_enum_get_device(&en, 0u);
    assert(d && d->state == BH_USB_DEV_QUARANTINED);
    assert(d->quarantined);
    assert(bh_usb_address_pool_is_quarantined(&en.addr_pool, addr));
    uint8_t tmp = 0u;
    assert(bh_usb_address_pool_alloc(&en.addr_pool, &tmp) == BH_USB_ERR_NO_ADDRESS);
    assert(bh_usb_address_pool_active_count(&en.addr_pool) == 1u);
    /* Device stayed connected: software FAILED alone did not free the address. */
    assert(hcd.ports[0].connected);
}

static void test_repeated_failures_no_leaks(void)
{
    bh_usb_vhcd_t hcd;
    bh_usb_enumerator_t en;
    bh_usb_vdev_t vdev;

    bh_usb_vhcd_init(&hcd);
    assert(bh_usb_enum_init(&en, NULL, &hcd.transport_ops, &hcd,
                            &hcd.clock_ops, &hcd) == BH_USB_OK);
    for (uint32_t i = 0u; i < 50u; i++) {
        usb_fixture_init_truncated_config(&vdev);
        assert(bh_usb_vhcd_attach(&hcd, &en, 0u, &vdev) == BH_USB_OK);
        bh_usb_vhcd_run_until_settled(&hcd, &en, UINT64_C(2000000), 400u);
        const bh_usb_device_t *d = bh_usb_enum_get_device(&en, 0u);
        assert(d && d->state == BH_USB_DEV_FAILED);
        assert(bh_usb_address_pool_active_count(&en.addr_pool) == 0u);
        assert(!bh_usb_address_pool_default_busy(&en.addr_pool));
        assert(bh_usb_vhcd_pending_count(&hcd) == 0u);
        assert(bh_usb_vhcd_detach(&hcd, &en, 0u) == BH_USB_OK);
        assert(bh_usb_enum_get_device(&en, 0u) == NULL);
    }
    for (uint32_t i = 0u; i < 50u; i++) {
        usb_fixture_init_keyboard(&vdev);
        assert(bh_usb_vhcd_attach(&hcd, &en, 0u, &vdev) == BH_USB_OK);
        bh_usb_vhcd_run_until_settled(&hcd, &en, UINT64_C(2000000), 400u);
        const bh_usb_device_t *d = bh_usb_enum_get_device(&en, 0u);
        assert(d && d->state == BH_USB_DEV_CONFIGURED);
        assert(bh_usb_vhcd_detach(&hcd, &en, 0u) == BH_USB_OK);
        assert(bh_usb_address_pool_active_count(&en.addr_pool) == 0u);
        assert(!bh_usb_address_pool_default_busy(&en.addr_pool));
        assert(bh_usb_vhcd_pending_count(&hcd) == 0u);
    }
    assert(en.completed_enumerations == 50u);
    assert(en.failed_enumerations >= 50u);
}

int main(void)
{
    test_pool_quarantine_states();
    test_address_exhaustion();
    test_failed_device_keeps_address_until_isolated();
    test_repeated_failures_no_leaks();
    printf("PASS: test_quarantine_and_exhaustion\n");
    return 0;
}
