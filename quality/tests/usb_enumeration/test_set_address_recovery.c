// SPDX-License-Identifier: MIT
/* BH-USB-002R Task 1.5/1.6: ambiguous SET_ADDRESS completion handling. */
#include <assert.h>
#include <stdio.h>
#include "usb_test_fixtures.h"
#include "usb_virtual_hcd.h"

static void step_until_state(bh_usb_vhcd_t *hcd, bh_usb_enumerator_t *en,
                             uint32_t port, bh_usb_dev_state_t target,
                             uint32_t max_steps)
{
    for (uint32_t i = 0u; i < max_steps; i++) {
        const bh_usb_device_t *d = bh_usb_enum_get_device(en, port);
        if (d && d->state == target) {
            return;
        }
        bh_usb_vhcd_advance_ns(hcd, en, UINT64_C(2000000));
    }
    const bh_usb_device_t *d = bh_usb_enum_get_device(en, port);
    assert(d && d->state == target);
}

static void test_lost_completion_modes(uint8_t mode)
{
    bh_usb_vhcd_t hcd;
    bh_usb_enumerator_t en;
    bh_usb_vdev_t vdev;
    bh_usb_enum_config_t cfg = bh_usb_enum_default_config();
    cfg.transfer_timeout_ns = UINT64_C(20000000);
    cfg.debounce_ns = UINT64_C(20000000);
    cfg.max_addresses = 1u;

    bh_usb_vhcd_init(&hcd);
    usb_fixture_init_mouse(&vdev);
    vdev.set_address_drop_mode = mode;
    assert(bh_usb_enum_init(&en, &cfg, &hcd.transport_ops, &hcd,
                            &hcd.clock_ops, &hcd) == BH_USB_OK);
    assert(bh_usb_vhcd_attach(&hcd, &en, 0u, &vdev) == BH_USB_OK);
    step_until_state(&hcd, &en, 0u, BH_USB_DEV_SET_ADDRESS_UNCERTAIN, 500u);

    const bh_usb_device_t *d = bh_usb_enum_get_device(&en, 0u);
    assert(d && d->state == BH_USB_DEV_SET_ADDRESS_UNCERTAIN);
    assert(d->degraded);
    assert(d->fail_reason == BH_USB_FAIL_REASON_SET_ADDRESS_AMBIGUOUS);
    /* Potentially active address is preserved and cannot be allocated. */
    assert(d->address != 0u);
    assert(bh_usb_address_pool_is_quarantined(&en.addr_pool, d->address));
    assert(bh_usb_address_pool_active_count(&en.addr_pool) == 1u);
    uint8_t tmp = 0u;
    assert(bh_usb_address_pool_alloc(&en.addr_pool, &tmp) == BH_USB_ERR_NO_ADDRESS);
    /* Default address ownership stays held while state is ambiguous. */
    assert(d->holds_default_addr);
    assert(bh_usb_address_pool_default_busy(&en.addr_pool));
    /* Address-changing request must not have been blindly retried. */
    assert(vdev.tx_seen_count <= 5u);

    /* Recovery resets the device, releases the address and re-enumerates. */
    vdev.set_address_drop_mode = 0u;
    uint64_t old_gen = d->generation;
    step_until_state(&hcd, &en, 0u, BH_USB_DEV_CONFIGURED, 1000u);
    d = bh_usb_enum_get_device(&en, 0u);
    assert(d && d->state == BH_USB_DEV_CONFIGURED);
    assert(d->generation > old_gen);
    assert(d->address != 0u);
    assert(d->address == vdev.current_address);
    assert(bh_usb_address_pool_active_count(&en.addr_pool) == 1u);
    assert(!bh_usb_address_pool_is_quarantined(&en.addr_pool, d->address));
    assert(!bh_usb_address_pool_default_busy(&en.addr_pool));
    assert(en.port_recoveries >= 1u);
    assert(en.completed_enumerations == 1u);
}

static void test_late_success_completion(void)
{
    bh_usb_vhcd_t hcd;
    bh_usb_enumerator_t en;
    bh_usb_vdev_t vdev;
    bh_usb_enum_config_t cfg = bh_usb_enum_default_config();
    cfg.transfer_timeout_ns = UINT64_C(20000000);
    cfg.debounce_ns = UINT64_C(20000000);

    bh_usb_vhcd_init(&hcd);
    usb_fixture_init_mouse(&vdev);
    vdev.set_address_drop_mode = 2u; /* device accepted address */
    vdev.async_cancel = true;
    assert(bh_usb_enum_init(&en, &cfg, &hcd.transport_ops, &hcd,
                            &hcd.clock_ops, &hcd) == BH_USB_OK);
    assert(bh_usb_vhcd_attach(&hcd, &en, 0u, &vdev) == BH_USB_OK);
    step_until_state(&hcd, &en, 0u, BH_USB_DEV_CLEANUP_WAIT, 500u);

    const bh_usb_device_t *d = bh_usb_enum_get_device(&en, 0u);
    assert(d && d->state == BH_USB_DEV_CLEANUP_WAIT);
    assert(d->cleanup_set_address_uncertain);
    assert(d->address != 0u);
    assert(bh_usb_address_pool_is_retiring(&en.addr_pool, d->address));

    /* Inject the delayed successful SET_ADDRESS completion. */
    bh_usb_completion_t late;
    late.transaction_id = d->active_tx_id;
    late.port = d->port;
    late.device_address = d->active_tx_address;
    late.status = BH_USB_OK;
    late.bytes_transferred = 0u;
    late.device_generation = d->generation;
    assert(bh_usb_vhcd_inject_completion(&hcd, &en, &late) == BH_USB_OK);
    d = bh_usb_enum_get_device(&en, 0u);
    assert(d && d->state == BH_USB_DEV_SET_ADDRESS_SETTLE);
    assert(d->address_assigned);
    assert(!d->cancel_pending);
    assert(!bh_usb_address_pool_default_busy(&en.addr_pool));

    /* Duplicate/late completion after acceptance is stale. */
    uint64_t stale_before = en.stale_completions_ignored;
    assert(bh_usb_vhcd_inject_completion(&hcd, &en, &late) == BH_USB_ERR_STALE);
    assert(en.stale_completions_ignored == stale_before + 1u);

    vdev.set_address_drop_mode = 0u;
    step_until_state(&hcd, &en, 0u, BH_USB_DEV_CONFIGURED, 1000u);
    d = bh_usb_enum_get_device(&en, 0u);
    assert(d && d->state == BH_USB_DEV_CONFIGURED);
    assert(en.completed_enumerations == 1u);
}

static void test_completion_after_detach(void)
{
    bh_usb_vhcd_t hcd;
    bh_usb_enumerator_t en;
    bh_usb_vdev_t vdev;
    bh_usb_enum_config_t cfg = bh_usb_enum_default_config();
    cfg.transfer_timeout_ns = UINT64_C(500000000);
    cfg.debounce_ns = UINT64_C(20000000);
    cfg.max_addresses = 1u;

    bh_usb_vhcd_init(&hcd);
    usb_fixture_init_mouse(&vdev);
    vdev.set_address_drop_mode = 1u;
    vdev.async_cancel = true;
    assert(bh_usb_enum_init(&en, &cfg, &hcd.transport_ops, &hcd,
                            &hcd.clock_ops, &hcd) == BH_USB_OK);
    assert(bh_usb_vhcd_attach(&hcd, &en, 0u, &vdev) == BH_USB_OK);

    const bh_usb_device_t *d = NULL;
    for (uint32_t i = 0u; i < 1000u; i++) {
        bh_usb_vhcd_advance_ns(&hcd, &en, UINT64_C(2000000));
        d = bh_usb_enum_get_device(&en, 0u);
        if (d && d->state == BH_USB_DEV_SET_ADDRESS && d->tx_in_flight) {
            break;
        }
    }
    assert(d && d->state == BH_USB_DEV_SET_ADDRESS && d->tx_in_flight);
    bh_usb_completion_t saved;
    saved.transaction_id = d->active_tx_id;
    saved.port = d->port;
    saved.device_address = d->active_tx_address;
    saved.status = BH_USB_OK;
    saved.bytes_transferred = 0u;
    saved.device_generation = d->generation;
    uint64_t gen = d->generation;
    uint8_t addr = d->address;

    assert(bh_usb_vhcd_detach(&hcd, &en, 0u) == BH_USB_OK);
    d = bh_usb_enum_get_device(&en, 0u);
    assert(d && d->state == BH_USB_DEV_CLEANUP_WAIT);
    assert(d->detached_during_cleanup);
    assert(bh_usb_address_pool_default_busy(&en.addr_pool));
    assert(bh_usb_address_pool_active_count(&en.addr_pool) == 1u);

    /* Completion after detach must not resurrect the device. */
    assert(bh_usb_vhcd_inject_completion(&hcd, &en, &saved) == BH_USB_OK);
    assert(bh_usb_enum_get_device(&en, 0u) == NULL);
    assert(!bh_usb_address_pool_default_busy(&en.addr_pool));
    assert(bh_usb_address_pool_active_count(&en.addr_pool) == 0u);
    assert(!bh_usb_address_pool_is_allocated(&en.addr_pool, addr));

    /* Reconnection uses a fresh generation; the saved completion is stale. */
    vdev.set_address_drop_mode = 0u;
    vdev.async_cancel = false;
    assert(bh_usb_vhcd_attach(&hcd, &en, 0u, &vdev) == BH_USB_OK);
    d = bh_usb_enum_get_device(&en, 0u);
    assert(d && d->generation > gen);
    uint64_t stale_before = en.stale_completions_ignored;
    saved.port = 0u;
    assert(bh_usb_vhcd_inject_completion(&hcd, &en, &saved) == BH_USB_ERR_STALE);
    assert(en.stale_completions_ignored == stale_before + 1u);
    step_until_state(&hcd, &en, 0u, BH_USB_DEV_CONFIGURED, 1000u);
    assert(en.completed_enumerations == 1u);
}

static void test_recovery_fails_quarantines(void)
{
    bh_usb_vhcd_t hcd;
    bh_usb_enumerator_t en;
    bh_usb_vdev_t vdev;
    bh_usb_enum_config_t cfg = bh_usb_enum_default_config();
    cfg.transfer_timeout_ns = UINT64_C(20000000);
    cfg.recovery_timeout_ns = UINT64_C(20000000);
    cfg.debounce_ns = UINT64_C(20000000);
    cfg.max_recovery_retries = 1u;
    cfg.max_addresses = 1u;

    bh_usb_vhcd_init(&hcd);
    usb_fixture_init_mouse(&vdev);
    vdev.set_address_drop_mode = 1u;
    vdev.fail_port_recover = true;
    hcd.fail_controller_recover = true;
    assert(bh_usb_enum_init(&en, &cfg, &hcd.transport_ops, &hcd,
                            &hcd.clock_ops, &hcd) == BH_USB_OK);
    assert(bh_usb_vhcd_attach(&hcd, &en, 0u, &vdev) == BH_USB_OK);
    step_until_state(&hcd, &en, 0u, BH_USB_DEV_QUARANTINED, 1000u);

    const bh_usb_device_t *d = bh_usb_enum_get_device(&en, 0u);
    assert(d && d->state == BH_USB_DEV_QUARANTINED);
    assert(d->quarantined && d->degraded);
    assert(d->address != 0u);
    assert(bh_usb_address_pool_is_quarantined(&en.addr_pool, d->address));
    assert(bh_usb_address_pool_default_busy(&en.addr_pool));
    uint8_t tmp = 0u;
    assert(bh_usb_address_pool_alloc(&en.addr_pool, &tmp) == BH_USB_ERR_NO_ADDRESS);

    /* Device is still physically connected and reclaim is refused. */
    assert(hcd.ports[0].connected);
    assert(bh_usb_enum_reclaim_quarantined(&en, 0u) != BH_USB_OK);
    d = bh_usb_enum_get_device(&en, 0u);
    assert(d && d->state == BH_USB_DEV_QUARANTINED);
    assert(bh_usb_address_pool_active_count(&en.addr_pool) == 1u);

    /* Confirmed recovery releases the quarantined resources. */
    vdev.fail_port_recover = false;
    assert(bh_usb_enum_reclaim_quarantined(&en, 0u) == BH_USB_OK);
    d = bh_usb_enum_get_device(&en, 0u);
    assert(d && d->state == BH_USB_DEV_FAILED);
    assert(!d->quarantined && !d->degraded);
    assert(bh_usb_address_pool_active_count(&en.addr_pool) == 0u);
    assert(!bh_usb_address_pool_default_busy(&en.addr_pool));
    assert(bh_usb_address_pool_alloc(&en.addr_pool, &tmp) == BH_USB_OK);
    assert(bh_usb_address_pool_release(&en.addr_pool, tmp) == BH_USB_OK);

    /* Detach after recovery leaves no lingering high-level resources. */
    assert(bh_usb_vhcd_detach(&hcd, &en, 0u) == BH_USB_OK);
    assert(bh_usb_enum_get_device(&en, 0u) == NULL);
    assert(bh_usb_address_pool_active_count(&en.addr_pool) == 0u);
    assert(!bh_usb_address_pool_default_busy(&en.addr_pool));
}

int main(void)
{
    test_lost_completion_modes(1u); /* device remains at address zero */
    test_lost_completion_modes(2u); /* device accepted assigned address */
    test_late_success_completion();
    test_completion_after_detach();
    test_recovery_fails_quarantines();
    printf("PASS: test_set_address_recovery\n");
    return 0;
}
