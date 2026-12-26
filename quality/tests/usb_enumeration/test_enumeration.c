// SPDX-License-Identifier: MIT
#include <assert.h>
#include <stdio.h>
#include "usb_test_fixtures.h"
#include "usb_virtual_hcd.h"

static void run_basic_device(void (*init_fn)(bh_usb_vdev_t *),
                             bh_usb_class_category_t expected_iface0,
                             uint8_t expected_ifaces)
{
    bh_usb_vhcd_t hcd;
    bh_usb_enumerator_t en;
    bh_usb_vdev_t vdev;

    bh_usb_vhcd_init(&hcd);
    init_fn(&vdev);
    assert(bh_usb_enum_init(&en, NULL, &hcd.transport_ops, &hcd,
                            &hcd.clock_ops, &hcd) == BH_USB_OK);
    assert(bh_usb_vhcd_attach(&hcd, &en, 0u, &vdev) == BH_USB_OK);

    const bh_usb_device_t *dev = bh_usb_enum_get_device(&en, 0u);
    assert(dev != NULL && !dev->ready_for_class_drivers);

    bh_usb_vhcd_run_until_settled(&hcd, &en, UINT64_C(2000000), 200u);
    dev = bh_usb_enum_get_device(&en, 0u);
    assert(dev != NULL);
    assert(dev->state == BH_USB_DEV_CONFIGURED);
    assert(dev->configured);
    assert(dev->ready_for_class_drivers);
    assert(dev->address >= 1u && dev->address <= 127u);
    assert(dev->address == vdev.current_address);
    assert(dev->selected_config_value == vdev.current_config);
    assert(dev->interface_count == expected_ifaces);
    assert(dev->interfaces[0].class_info.category == expected_iface0);
    assert(!bh_usb_address_pool_default_busy(&en.addr_pool));
    assert(en.completed_enumerations == 1u);
    assert(en.failed_enumerations == 0u);
}

static void test_multi_config_selection(void)
{
    bh_usb_vhcd_t hcd;
    bh_usb_enumerator_t en;
    bh_usb_vdev_t vdev;

    /* Default preferred_config_value=0 picks config 1 deterministically */
    bh_usb_vhcd_init(&hcd);
    usb_fixture_init_multi_config(&vdev);
    assert(bh_usb_enum_init(&en, NULL, &hcd.transport_ops, &hcd,
                            &hcd.clock_ops, &hcd) == BH_USB_OK);
    assert(bh_usb_vhcd_attach(&hcd, &en, 0u, &vdev) == BH_USB_OK);
    bh_usb_vhcd_run_until_settled(&hcd, &en, UINT64_C(2000000), 200u);
    const bh_usb_device_t *dev = bh_usb_enum_get_device(&en, 0u);
    assert(dev && dev->state == BH_USB_DEV_CONFIGURED);
    assert(dev->selected_config_value == 1u);
    assert(dev->interfaces[0].class_info.category == BH_USB_CLASS_CATEGORY_HID);

    /* Explicit preferred_config_value=2 selects alternate config 2 */
    bh_usb_enum_config_t cfg = bh_usb_enum_default_config();
    cfg.preferred_config_value = 2u;
    bh_usb_vhcd_init(&hcd);
    usb_fixture_init_multi_config(&vdev);
    assert(bh_usb_enum_init(&en, &cfg, &hcd.transport_ops, &hcd,
                            &hcd.clock_ops, &hcd) == BH_USB_OK);
    assert(bh_usb_vhcd_attach(&hcd, &en, 0u, &vdev) == BH_USB_OK);
    bh_usb_vhcd_run_until_settled(&hcd, &en, UINT64_C(2000000), 200u);
    dev = bh_usb_enum_get_device(&en, 0u);
    assert(dev && dev->state == BH_USB_DEV_CONFIGURED);
    assert(dev->selected_config_value == 2u);
    assert(dev->interfaces[0].class_info.category == BH_USB_CLASS_CATEGORY_VENDOR_SPECIFIC);

    /* Missing preferred_config_value=5 fails cleanly */
    cfg.preferred_config_value = 5u;
    bh_usb_vhcd_init(&hcd);
    usb_fixture_init_multi_config(&vdev);
    assert(bh_usb_enum_init(&en, &cfg, &hcd.transport_ops, &hcd,
                            &hcd.clock_ops, &hcd) == BH_USB_OK);
    assert(bh_usb_vhcd_attach(&hcd, &en, 0u, &vdev) == BH_USB_OK);
    bh_usb_vhcd_run_until_settled(&hcd, &en, UINT64_C(2000000), 200u);
    dev = bh_usb_enum_get_device(&en, 0u);
    assert(dev && dev->state == BH_USB_DEV_FAILED && !dev->ready_for_class_drivers);
}

static void test_repeated_cycles_no_leaks(void)
{
    bh_usb_vhcd_t hcd;
    bh_usb_enumerator_t en;
    bh_usb_vdev_t vdev;

    bh_usb_vhcd_init(&hcd);
    assert(bh_usb_enum_init(&en, NULL, &hcd.transport_ops, &hcd,
                            &hcd.clock_ops, &hcd) == BH_USB_OK);

    uint64_t prev_gen = 0u;
    for (uint32_t i = 0u; i < 200u; i++) {
        usb_fixture_init_keyboard(&vdev);
        assert(bh_usb_vhcd_attach(&hcd, &en, 0u, &vdev) == BH_USB_OK);
        bh_usb_vhcd_run_until_settled(&hcd, &en, UINT64_C(5000000), 100u);
        const bh_usb_device_t *dev = bh_usb_enum_get_device(&en, 0u);
        assert(dev && dev->state == BH_USB_DEV_CONFIGURED);
        assert(dev->generation > prev_gen);
        prev_gen = dev->generation;
        assert(bh_usb_vhcd_detach(&hcd, &en, 0u) == BH_USB_OK);
        assert(bh_usb_address_pool_active_count(&en.addr_pool) == 0u);
        assert(!bh_usb_address_pool_default_busy(&en.addr_pool));
        assert(bh_usb_vhcd_pending_count(&hcd) == 0u);
    }
    assert(en.completed_enumerations == 200u);
}

int main(void)
{
    run_basic_device(usb_fixture_init_keyboard, BH_USB_CLASS_CATEGORY_HID, 1u);
    run_basic_device(usb_fixture_init_mouse, BH_USB_CLASS_CATEGORY_HID, 1u);
    run_basic_device(usb_fixture_init_mass_storage, BH_USB_CLASS_CATEGORY_MASS_STORAGE, 1u);
    run_basic_device(usb_fixture_init_serial_cdc, BH_USB_CLASS_CATEGORY_CDC, 2u);
    run_basic_device(usb_fixture_init_composite, BH_USB_CLASS_CATEGORY_HID, 2u);
    test_multi_config_selection();
    test_repeated_cycles_no_leaks();
    printf("PASS: test_enumeration\n");
    return 0;
}
