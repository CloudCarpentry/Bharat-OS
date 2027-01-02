// SPDX-License-Identifier: MIT
#ifndef BHARAT_DRIVER_USB_TOPOLOGY_H
#define BHARAT_DRIVER_USB_TOPOLOGY_H

#include "usb_transport.h"
#include "usb_address_pool.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef BH_USB_TOPO_MAX_NODES
#define BH_USB_TOPO_MAX_NODES 128u
#endif

#ifndef BH_USB_TOPO_MAX_PORTS
#define BH_USB_TOPO_MAX_PORTS 32u
#endif

#ifndef BH_USB_TOPO_MAX_DEPTH
#define BH_USB_TOPO_MAX_DEPTH 8u
#endif

typedef enum {
    BH_USB_TOPO_NODE_ROOT_HUB = 0,
    BH_USB_TOPO_NODE_HUB,
    BH_USB_TOPO_NODE_DEVICE
} bh_usb_topo_node_type_t;

typedef struct {
    uint8_t length;
    uint8_t ports[BH_USB_TOPO_MAX_DEPTH];
} bh_usb_topo_path_t;

typedef struct {
    bool in_use;
    uint32_t id;
    bh_usb_topo_node_type_t type;
    bh_usb_topo_path_t path;
    uint32_t parent_id;
    uint8_t port_on_parent;
    uint8_t depth;
    uint8_t address;
    uint8_t port_count;
    uint32_t children[BH_USB_TOPO_MAX_PORTS];
    uint8_t child_count;
    bool connected;
    bool overcurrent;
    bool address_owned;
    uint64_t generation;
} bh_usb_topo_node_t;

typedef struct {
    uint32_t max_devices;
    uint32_t max_hubs;
    uint32_t max_depth;
    uint32_t max_ports_per_hub;
} bh_usb_topology_config_t;

typedef struct {
    bh_usb_topology_config_t config;
    bh_usb_address_pool_t addr_pool;
    /* Optional externally-owned authoritative address pool (overrides addr_pool). */
    bh_usb_address_pool_t *shared_addr_pool;
    bh_usb_topo_node_t nodes[BH_USB_TOPO_MAX_NODES];
    uint32_t node_count;
    uint32_t next_node_id;
    uint64_t next_generation;
    uint32_t root_id;
    uint32_t device_count;
    uint32_t hub_count;
} bh_usb_topology_t;

bh_usb_topology_config_t bh_usb_topology_default_config(void);

bh_usb_status_t bh_usb_topology_init(bh_usb_topology_t *topo,
                                     const bh_usb_topology_config_t *config);

/*
 * Attach an externally-owned authoritative address pool (one per USB bus).
 * All address allocation and duplicate checks then go through this pool.
 * Pass NULL to return to the topology-local pool.
 */
bh_usb_status_t bh_usb_topology_bind_address_pool(bh_usb_topology_t *topo,
                                                 bh_usb_address_pool_t *pool);

bh_usb_address_pool_t *bh_usb_topology_get_address_pool(bh_usb_topology_t *topo);

bh_usb_status_t bh_usb_topology_add_root_hub(bh_usb_topology_t *topo,
                                            uint8_t port_count,
                                            uint32_t *out_id);

bh_usb_status_t bh_usb_topology_add_hub(bh_usb_topology_t *topo,
                                        uint32_t parent_id,
                                        uint8_t port_on_parent,
                                        uint8_t port_count,
                                        uint32_t *out_id);

bh_usb_status_t bh_usb_topology_register_device(bh_usb_topology_t *topo,
                                                uint32_t parent_id,
                                                uint8_t port_on_parent,
                                                uint8_t address,
                                                uint32_t *out_id);

bh_usb_status_t bh_usb_topology_remove_node(bh_usb_topology_t *topo,
                                            uint32_t node_id);

bh_usb_topo_node_t *bh_usb_topology_get_node(bh_usb_topology_t *topo,
                                            uint32_t node_id);

const bh_usb_topo_node_t *bh_usb_topology_get_node_const(const bh_usb_topology_t *topo,
                                                         uint32_t node_id);

bh_usb_status_t bh_usb_topology_get_path(const bh_usb_topology_t *topo,
                                        uint32_t node_id,
                                        bh_usb_topo_path_t *out_path);

bh_usb_status_t bh_usb_topology_find_by_path(const bh_usb_topology_t *topo,
                                            const bh_usb_topo_path_t *path,
                                            uint32_t *out_id);

bool bh_usb_topology_has_address(const bh_usb_topology_t *topo, uint8_t address);

bh_usb_status_t bh_usb_topology_release_address(bh_usb_topology_t *topo,
                                               uint8_t address);

bool bh_usb_topology_path_equal(const bh_usb_topo_path_t *a,
                               const bh_usb_topo_path_t *b);

bh_usb_status_t bh_usb_topology_path_to_string(const bh_usb_topo_path_t *path,
                                              char *buf, size_t buf_size);

bh_usb_status_t bh_usb_topology_set_overcurrent(bh_usb_topology_t *topo,
                                               uint32_t node_id,
                                               bool overcurrent);

uint32_t bh_usb_topology_child_count(const bh_usb_topology_t *topo,
                                     uint32_t node_id);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_DRIVER_USB_TOPOLOGY_H */
