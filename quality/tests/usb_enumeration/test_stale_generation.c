// SPDX-License-Identifier: MIT
/* BH-USB-002R Task 1.6: generation and stale-completion validation. */
#include <assert.h>
#include <stdio.h>
#include "usb_test_fixtures.h"
#include "usb_virtual_hcd.h"

static bh_usb_completion_t forged_like(const bh_usb_device_t *d)
{
    bh_usb_completion_t c;
    c.transaction_id = d->active_tx_id;
    c.port = d->port;
    c.device_address = d->active_tx_address;
    c.status = BH_USB_OK;
    c.bytes_transferred = 0u;
    c.device_generation = d->generation;
    return c;
}

static void test_stale_cannot_mutate_new_device(void)
{
    bh_usb_vhcd_t hcd;
    bh_usb_enumerator_t en;
    bh_usb_vdev_t oldv;
    bh_usb_vdev_t newv;

    bh_usb_vhcd_init(&hcd);
    usb_fixture_init_keyboard(&oldv);
    assert(bh_usb_enum_init(&en, NULL, &hcd.transport_ops, &hcd,
                            &hcd.clock_ops, &hcd) == BH_USB_OK);
    assert(bh_usb_vhcd_attach(&hcd, &en, 0u, &oldv) == BH_USB_OK);
    bh_usb_vhcd_run_until_settled(&hcd, &en, UINT64_C(2000000), 400u);
    const bh_usb_device_t *d = bh_usb_enum_get_device(&en, 0u);
    assert(d && d->state == BH_USB_DEV_CONFIGURED);
    uint64_t old_gen = d->generation;
    bh_usb_completion_t old_comp = hcd.last_completed;
    assert(old_comp.transaction_id != 0u);
    assert(old_comp.device_generation == old_gen);

    assert(bh_usb_vhcd_detach(&hcd, &en, 0u) == BH_USB_OK);
    assert(bh_usb_enum_get_device(&en, 0u) == NULL);

    /* Attach a new device and reach an in-flight transfer. */
    usb_fixture_init_mouse(&newv);
    newv.transfer_delay_ns = UINT64_C(100000000);
    assert(bh_usb_vhcd_attach(&hcd, &en, 0u, &newv) == BH_USB_OK);
    bh_usb_vhcd_advance_ns(&hcd, &en, UINT64_C(100000000));
    bh_usb_vhcd_advance_ns(&hcd, &en, UINT64_C(10000000));
    bh_usb_vhcd_advance_ns(&hcd, &en, UINT64_C(10000000));
    d = bh_usb_enum_get_device(&en, 0u);
    assert(d && d->tx_in_flight && d->generation > old_gen);
    uint64_t tx_before = d->active_tx_id;
    bh_usb_dev_state_t state_before = d->state;
    uint64_t stale_before = en.stale_completions_ignored;

    /* Old completion from the old generation is rejected. */
    assert(bh_usb_vhcd_inject_completion(&hcd, &en, &old_comp) == BH_USB_ERR_STALE);

    /* Matching tx id/port but wrong generation is rejected. */
    bh_usb_completion_t c = forged_like(d);
    c.device_generation = old_gen;
    assert(bh_usb_vhcd_inject_completion(&hcd, &en, &c) == BH_USB_ERR_STALE);

    /* Matching generation but wrong lifecycle/address/port is rejected. */
    c = forged_like(d);
    c.device_address = (uint8_t)(c.device_address + 1u);
    assert(bh_usb_vhcd_inject_completion(&hcd, &en, &c) == BH_USB_ERR_STALE);
    c = forged_like(d);
    c.port = 3u;
    assert(bh_usb_vhcd_inject_completion(&hcd, &en, &c) == BH_USB_ERR_STALE);
    c = forged_like(d);
    c.transaction_id = tx_before + 1u;
    assert(bh_usb_vhcd_inject_completion(&hcd, &en, &c) == BH_USB_ERR_STALE);
    c = forged_like(d);
    c.transaction_id = 0u;
    assert(bh_usb_vhcd_inject_completion(&hcd, &en, &c) == BH_USB_ERR_INVALID_ARG);

    assert(en.stale_completions_ignored == stale_before + 5u);
    /* The active transaction and state were not mutated. */
    d = bh_usb_enum_get_device(&en, 0u);
    assert(d && d->state == state_before && d->tx_in_flight);
    assert(d->active_tx_id == tx_before);
    assert(d->generation > old_gen);

    newv.transfer_delay_ns = 0u;
    bh_usb_vhcd_run_until_settled(&hcd, &en, UINT64_C(2000000), 400u);
    d = bh_usb_enum_get_device(&en, 0u);
    assert(d && d->state == BH_USB_DEV_CONFIGURED);
    assert(d->address == newv.current_address);
}

static void test_identifier_rollover(void)
{
    bh_usb_vhcd_t hcd;
    bh_usb_enumerator_t en;
    bh_usb_vdev_t vdev;

    bh_usb_vhcd_init(&hcd);
    usb_fixture_init_mouse(&vdev);
    vdev.transfer_delay_ns = UINT64_C(100000000);
    assert(bh_usb_enum_init(&en, NULL, &hcd.transport_ops, &hcd,
                            &hcd.clock_ops, &hcd) == BH_USB_OK);

    /* Force rollover of both transaction ids and device generations. */
    en.next_tx_id = UINT64_MAX;
    en.next_generation = UINT64_MAX;
    assert(bh_usb_vhcd_attach(&hcd, &en, 0u, &vdev) == BH_USB_OK);
    const bh_usb_device_t *d = bh_usb_enum_get_device(&en, 0u);
    assert(d && d->generation == 1u); /* never zero */

    bh_usb_vhcd_advance_ns(&hcd, &en, UINT64_C(100000000));
    bh_usb_vhcd_advance_ns(&hcd, &en, UINT64_C(10000000));
    bh_usb_vhcd_advance_ns(&hcd, &en, UINT64_C(10000000));
    d = bh_usb_enum_get_device(&en, 0u);
    assert(d && d->tx_in_flight);
    assert(d->active_tx_id == 1u); /* rollover skips zero */

    bh_usb_completion_t bad = forged_like(d);
    bad.transaction_id = 0u;
    assert(bh_usb_vhcd_inject_completion(&hcd, &en, &bad) == BH_USB_ERR_INVALID_ARG);
    assert(d->tx_in_flight);
}

int main(void)
{
    test_stale_cannot_mutate_new_device();
    test_identifier_rollover();
    printf("PASS: test_stale_generation\n");
    return 0;
}
