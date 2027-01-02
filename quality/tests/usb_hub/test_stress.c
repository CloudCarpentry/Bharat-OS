// SPDX-License-Identifier: MIT
#include <assert.h>
#include <stdio.h>
#include "usb_hub.h"
#include "usb_topology.h"

int main(void)
{
    bh_usb_topology_t topo;
    bh_usb_topology_config_t cfg = bh_usb_topology_default_config();
    cfg.max_devices = 8u;
    cfg.max_hubs = 4u;
    cfg.max_ports_per_hub = 8u;
    assert(bh_usb_topology_init(&topo, &cfg) == BH_USB_OK);
    uint32_t root;
    assert(bh_usb_topology_add_root_hub(&topo, 8u, &root) == BH_USB_OK);

    /* 20000 operations */
    uint32_t counter = 0u;
    for (uint32_t i = 0u; i < 20000u; i++) {
        uint8_t port = (uint8_t)((i % 8u) + 1u);
        if ((i % 3u) == 0u) {
            uint32_t id;
            (void)bh_usb_topology_register_device(&topo, root, port, 0u, &id);
        } else if ((i % 3u) == 1u) {
            /* remove a device if exists on that port: find node */
            for (uint32_t n = 0u; n < BH_USB_TOPO_MAX_NODES; n++) {
                if (topo.nodes[n].in_use && topo.nodes[n].type == BH_USB_TOPO_NODE_DEVICE &&
                    topo.nodes[n].port_on_parent == port && topo.nodes[n].parent_id == root) {
                    (void)bh_usb_topology_remove_node(&topo, topo.nodes[n].id);
                    break;
                }
            }
        } else {
            /* path lookup stress */
            bh_usb_topo_path_t path;
            path.length = 1u;
            path.ports[0] = port;
            uint32_t id;
            (void)bh_usb_topology_find_by_path(&topo, &path, &id);
        }
        counter++;
    }
    assert(counter == 20000u);

    /* malformed descriptor inputs */
    uint8_t bad[16];
    for (size_t i = 0u; i < sizeof(bad); i++) bad[i] = (uint8_t)(i * 37u);
    bh_usb_hub_descriptor_t desc;
    /* should not crash */
    for (int i = 0; i < 1000; i++) {
        bad[0] = (uint8_t)(i % 256);
        (void)bh_usb_hub_parse_descriptor(bad, (size_t)((i % 16) + 1), &desc);
    }

    /* truncated change bitmap */
    uint8_t bmp[1] = { 0xFFu };
    bool changed[4];
    assert(bh_usb_hub_parse_change_bitmap(bmp, 1u, 8u, changed, 4u) == BH_USB_ERR_INVALID_ARG);

    printf("PASS: test_stress\n");
    return 0;
}
