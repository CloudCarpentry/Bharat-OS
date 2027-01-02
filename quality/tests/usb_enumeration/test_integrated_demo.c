// SPDX-License-Identifier: MIT
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "usb_test_fixtures.h"
#include "usb_virtual_hcd.h"
#include "usb_interface.h"
#include "usb_class_driver.h"

static int probe_count = 0;
static bh_usb_status_t demo_probe(void *ctx, bh_usb_device_t *dev, uint8_t iface_idx, void **out)
{
    (void)ctx; (void)dev; (void)iface_idx;
    probe_count++;
    *out = (void *)(size_t)probe_count;
    return BH_USB_OK;
}
static void demo_remove(void *ctx, void *inst) { (void)ctx; (void)inst; }

int main(void)
{
    bh_usb_vhcd_t hcd;
    bh_usb_enumerator_t en;
    bh_usb_vdev_t vdev;

    bh_usb_vhcd_init(&hcd);
    usb_fixture_init_composite(&vdev);
    assert(bh_usb_enum_init(&en, NULL, &hcd.transport_ops, &hcd,
                            &hcd.clock_ops, &hcd) == BH_USB_OK);
    assert(bh_usb_vhcd_attach(&hcd, &en, 0u, &vdev) == BH_USB_OK);
    bh_usb_vhcd_run_until_settled(&hcd, &en, UINT64_C(5000000), 100u);

    const bh_usb_device_t *dev = bh_usb_enum_get_device(&en, 0u);
    assert(dev && dev->state == BH_USB_DEV_CONFIGURED);
    assert(dev->iface_mgr.valid);
    assert(dev->iface_mgr.interface_count == 2u);

    /* interface 0 HID, interface 1 MSC */
    const bh_usb_iface_t *i0 = bh_usb_iface_manager_find_const(&dev->iface_mgr, 0u);
    const bh_usb_iface_t *i1 = bh_usb_iface_manager_find_const(&dev->iface_mgr, 1u);
    assert(i0 && i0->alts[0].desc.bInterfaceClass == 0x03u);
    assert(i1 && i1->alts[0].desc.bInterfaceClass == 0x08u);

    /* class driver binding */
    bh_usb_classdrv_registry_t reg;
    assert(bh_usb_classdrv_registry_init(&reg) == BH_USB_OK);
    bh_usb_classdrv_registration_t hid = { .match_class = 0x03, .match_subclass = -1,
        .match_protocol = -1, .name = "hid", .probe = demo_probe, .remove = demo_remove, .ctx = NULL };
    bh_usb_classdrv_registration_t msc = { .match_class = 0x08, .match_subclass = 6,
        .match_protocol = 0x50, .name = "msc", .probe = demo_probe, .remove = demo_remove, .ctx = NULL };
    assert(bh_usb_classdrv_register(&reg, &hid) == BH_USB_OK);
    assert(bh_usb_classdrv_register(&reg, &msc) == BH_USB_OK);

    bh_usb_classdrv_binding_list_t bindings;
    memset(&bindings, 0, sizeof(bindings));
    bh_usb_device_t *devmut = (bh_usb_device_t *)dev;
    assert(bh_usb_classdrv_bind_device(&reg, devmut, (bh_usb_interface_manager_t *)&dev->iface_mgr, &bindings) == BH_USB_OK);
    assert(bindings.count == 2u);

    /* unbind */
    assert(bh_usb_classdrv_unbind_device(&reg, devmut, &bindings) == BH_USB_OK);
    assert(bindings.count == 0u);

    /* individual disconnect */
    assert(bh_usb_vhcd_detach(&hcd, &en, 0u) == BH_USB_OK);
    assert(bh_usb_enum_get_device(&en, 0u) == NULL);

    printf("PASS: test_integrated_demo\\n");
    return 0;
}