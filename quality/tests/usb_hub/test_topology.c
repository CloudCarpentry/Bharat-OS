// SPDX-License-Identifier: MIT
#include <assert.h>
#include <stdio.h>
#include "usb_topology.h"

int main(void)
{
    bh_usb_topology_t topo;
    bh_usb_topology_config_t cfg = bh_usb_topology_default_config();
    cfg.max_depth = 1u;
    cfg.max_ports_per_hub = 4u;
    cfg.max_devices = 4u;
    cfg.max_hubs = 4u;
    assert(bh_usb_topology_init(&topo, &cfg) == BH_USB_OK);

    uint32_t root;
    assert(bh_usb_topology_add_root_hub(&topo, 4u, &root) == BH_USB_OK);

    /* nested hub */
    uint32_t hub;
    assert(bh_usb_topology_add_hub(&topo, root, 1u, 4u, &hub) == BH_USB_OK);

    /* depth exceeded: hub under hub would be depth 2, device under that depth 3 > max 2 */
    uint32_t hub2;
    assert(bh_usb_topology_add_hub(&topo, hub, 1u, 2u, &hub2) == BH_USB_ERR_LIMIT);

    /* register devices */
    uint32_t dev1, dev2;
    assert(bh_usb_topology_register_device(&topo, root, 2u, 0u, &dev1) == BH_USB_OK);
    assert(bh_usb_topology_register_device(&topo, hub, 2u, 0u, &dev2) == BH_USB_OK);

    /* duplicate port busy */
    uint32_t devx;
    assert(bh_usb_topology_register_device(&topo, root, 2u, 0u, &devx) == BH_USB_ERR_BUSY);

    /* duplicate address prevention */
    bh_usb_topo_node_t *n1 = bh_usb_topology_get_node(&topo, dev1);
    assert(n1 && n1->address != 0u);
    assert(bh_usb_topology_register_device(&topo, root, 3u, n1->address, &devx) != BH_USB_OK);

    /* path equality */
    bh_usb_topo_path_t p2;
    assert(bh_usb_topology_get_path(&topo, dev2, &p2) == BH_USB_OK);
    assert(p2.length == 2u && p2.ports[0] == 1u && p2.ports[1] == 2u);

    /* find by path */
    uint32_t found;
    assert(bh_usb_topology_find_by_path(&topo, &p2, &found) == BH_USB_OK);
    assert(found == dev2);

    /* remove hub removes downstream device */
    assert(bh_usb_topology_remove_node(&topo, hub) == BH_USB_OK);
    assert(bh_usb_topology_get_node(&topo, dev2) == NULL);
    assert(bh_usb_topology_get_node(&topo, hub) == NULL);

    /* max devices exhaustion */
    bh_usb_topology_t topo2;
    bh_usb_topology_config_t cfg2 = bh_usb_topology_default_config();
    cfg2.max_devices = 1u;
    cfg2.max_hubs = 1u;
    assert(bh_usb_topology_init(&topo2, &cfg2) == BH_USB_OK);
    uint32_t r2;
    assert(bh_usb_topology_add_root_hub(&topo2, 2u, &r2) == BH_USB_OK);
    uint32_t d;
    assert(bh_usb_topology_register_device(&topo2, r2, 1u, 0u, &d) == BH_USB_OK);
    uint32_t d2;
    assert(bh_usb_topology_register_device(&topo2, r2, 2u, 0u, &d2) == BH_USB_ERR_NO_SPACE);

    printf("PASS: test_topology\n");
    return 0;
}
