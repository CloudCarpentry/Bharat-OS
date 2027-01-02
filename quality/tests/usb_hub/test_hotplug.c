// SPDX-License-Identifier: MIT
#include <assert.h>
#include <stdio.h>
#include "usb_test_fixtures.h"
#include "usb_virtual_hcd.h"
#include "usb_hub.h"
#include "usb_topology.h"
#include "usb_hotplug.h"

int main(void)
{
    bh_usb_vhcd_t hcd;
    bh_usb_vhcd_init(&hcd);
    bh_usb_enumerator_t en;
    assert(bh_usb_enum_init(&en, NULL, &hcd.transport_ops, &hcd,
                            &hcd.clock_ops, &hcd) == BH_USB_OK);

    bh_usb_topology_t topo;
    bh_usb_topology_config_t tcfg = bh_usb_topology_default_config();
    assert(bh_usb_topology_init(&topo, &tcfg) == BH_USB_OK);
    uint32_t root;
    assert(bh_usb_topology_add_root_hub(&topo, 4u, &root) == BH_USB_OK);

    bh_usb_hotplug_manager_t mgr;
    assert(bh_usb_hotplug_init(&mgr, &hcd.transport_ops, &hcd,
                               &hcd.clock_ops, &hcd, &topo) == BH_USB_OK);
    assert(bh_usb_hotplug_add_port(&mgr, root, 1u) == BH_USB_OK);

    bh_usb_vdev_t vdev;
    usb_fixture_init_keyboard(&vdev);

    /* attach device to virtual HCD port 0 */
    assert(bh_usb_vhcd_attach(&hcd, &en, 1u, &vdev) == BH_USB_OK);
    /* hotplug manager uses its own port index; trigger connect */
    assert(bh_usb_hotplug_on_connect(&mgr, 0u, vdev.speed) == BH_USB_OK);

    /* run ticks to settle */
    for (int i = 0; i < 60; i++) {
        bh_usb_vhcd_advance_ns(&hcd, &en, 5000000ULL);
        (void)bh_usb_hotplug_tick(&mgr);
    }
    const bh_usb_hotplug_port_t *p = bh_usb_hotplug_get_port(&mgr, 0u);
    assert(p);
    /* state should be active or enumerating */
    assert(p->state == BH_USB_HP_ACTIVE || p->state == BH_USB_HP_ENUMERATING ||
           p->state == BH_USB_HP_RESET_RECOVERY);

    /* disconnect */
    assert(bh_usb_hotplug_on_disconnect(&mgr, 0u) == BH_USB_OK);
    p = bh_usb_hotplug_get_port(&mgr, 0u);
    assert(p->state == BH_USB_HP_DISCONNECTED);

    /* overcurrent */
    assert(bh_usb_hotplug_on_connect(&mgr, 0u, vdev.speed) == BH_USB_OK);
    assert(bh_usb_hotplug_on_overcurrent(&mgr, 0u) == BH_USB_OK);
    p = bh_usb_hotplug_get_port(&mgr, 0u);
    assert(p->state == BH_USB_HP_OVERCURRENT);

    printf("PASS: test_hotplug\n");
    return 0;
}
