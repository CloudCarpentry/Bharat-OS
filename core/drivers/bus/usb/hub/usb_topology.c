// SPDX-License-Identifier: MIT
#include "usb_topology.h"

static void zero_bytes(void *p, size_t n)
{
    uint8_t *q = (uint8_t *)p;
    for (size_t i = 0u; i < n; i++) q[i] = 0u;
}

static bh_usb_topo_node_t *find_slot(bh_usb_topology_t *topo)
{
    for (uint32_t i = 0u; i < BH_USB_TOPO_MAX_NODES; i++) {
        if (!topo->nodes[i].in_use) {
            return &topo->nodes[i];
        }
    }
    return NULL;
}

static bh_usb_topo_node_t *get_node_mut(bh_usb_topology_t *topo, uint32_t id)
{
    for (uint32_t i = 0u; i < BH_USB_TOPO_MAX_NODES; i++) {
        if (topo->nodes[i].in_use && topo->nodes[i].id == id) {
            return &topo->nodes[i];
        }
    }
    return NULL;
}

static const bh_usb_topo_node_t *get_node_const(const bh_usb_topology_t *topo, uint32_t id)
{
    for (uint32_t i = 0u; i < BH_USB_TOPO_MAX_NODES; i++) {
        if (topo->nodes[i].in_use && topo->nodes[i].id == id) {
            return &topo->nodes[i];
        }
    }
    return NULL;
}

bh_usb_topology_config_t bh_usb_topology_default_config(void)
{
    bh_usb_topology_config_t cfg;
    cfg.max_devices = 8u;
    cfg.max_hubs = 8u;
    cfg.max_depth = 4u;
    cfg.max_ports_per_hub = 8u;
    return cfg;
}

bh_usb_status_t bh_usb_topology_init(bh_usb_topology_t *topo,
                                     const bh_usb_topology_config_t *config)
{
    if (!topo) return BH_USB_ERR_INVALID_ARG;
    zero_bytes(topo, sizeof(*topo));

    bh_usb_topology_config_t cfg = config ? *config : bh_usb_topology_default_config();
    if (cfg.max_devices == 0u || cfg.max_hubs == 0u || cfg.max_depth == 0u ||
        cfg.max_ports_per_hub == 0u ||
        cfg.max_depth > BH_USB_TOPO_MAX_DEPTH ||
        cfg.max_ports_per_hub > BH_USB_TOPO_MAX_PORTS) {
        return BH_USB_ERR_INVALID_ARG;
    }
    if (cfg.max_devices + cfg.max_hubs + 1u > BH_USB_TOPO_MAX_NODES) {
        return BH_USB_ERR_LIMIT;
    }

    topo->config = cfg;
    bh_usb_status_t st = bh_usb_address_pool_init(&topo->addr_pool,
                                                  (uint8_t)(cfg.max_devices > 127u ? 127u : cfg.max_devices));
    if (st != BH_USB_OK) {
        return st;
    }
    topo->next_node_id = 1u;
    return BH_USB_OK;
}

bh_usb_address_pool_t *bh_usb_topology_get_address_pool(bh_usb_topology_t *topo)
{
    if (!topo) return NULL;
    if (topo->shared_addr_pool) return topo->shared_addr_pool;
    return &topo->addr_pool;
}

bh_usb_status_t bh_usb_topology_bind_address_pool(bh_usb_topology_t *topo,
                                                 bh_usb_address_pool_t *pool)
{
    if (!topo) return BH_USB_ERR_INVALID_ARG;
    topo->shared_addr_pool = pool;
    if (pool == NULL) {
        /* reinit local pool with current config */
        (void)bh_usb_address_pool_init(&topo->addr_pool,
            (uint8_t)(topo->config.max_devices > 127u ? 127u : topo->config.max_devices));
    }
    return BH_USB_OK;
}

static bool path_occupied(const bh_usb_topology_t *topo, uint32_t parent_id, uint8_t port)
{
    for (uint32_t i = 0u; i < BH_USB_TOPO_MAX_NODES; i++) {
        if (topo->nodes[i].in_use && topo->nodes[i].parent_id == parent_id &&
            topo->nodes[i].port_on_parent == port) {
            return true;
        }
    }
    return false;
}

bh_usb_status_t bh_usb_topology_add_root_hub(bh_usb_topology_t *topo,
                                            uint8_t port_count,
                                            uint32_t *out_id)
{
    if (!topo || port_count == 0u || port_count > topo->config.max_ports_per_hub) {
        return BH_USB_ERR_INVALID_ARG;
    }
    if (topo->hub_count >= topo->config.max_hubs) {
        return BH_USB_ERR_NO_SPACE;
    }
    if (topo->root_id != 0u) {
        return BH_USB_ERR_BAD_STATE;
    }

    bh_usb_topo_node_t *slot = find_slot(topo);
    if (!slot) return BH_USB_ERR_NO_SPACE;

    zero_bytes(slot, sizeof(*slot));
    slot->in_use = true;
    slot->id = topo->next_node_id++;
    slot->type = BH_USB_TOPO_NODE_ROOT_HUB;
    slot->path.length = 0u;
    slot->parent_id = 0u;
    slot->port_on_parent = 0u;
    slot->depth = 0u;
    slot->port_count = port_count;
    slot->connected = true;
    slot->address = 0u;
    slot->address_owned = false;
    topo->next_generation++;
    slot->generation = topo->next_generation;

    topo->root_id = slot->id;
    topo->hub_count++;
    topo->node_count++;
    if (out_id) *out_id = slot->id;
    return BH_USB_OK;
}

bh_usb_status_t bh_usb_topology_add_hub(bh_usb_topology_t *topo,
                                        uint32_t parent_id,
                                        uint8_t port_on_parent,
                                        uint8_t port_count,
                                        uint32_t *out_id)
{
    if (!topo || port_count == 0u || port_count > topo->config.max_ports_per_hub ||
        port_on_parent == 0u) {
        return BH_USB_ERR_INVALID_ARG;
    }
    if (topo->hub_count >= topo->config.max_hubs) {
        return BH_USB_ERR_NO_SPACE;
    }

    bh_usb_topo_node_t *parent = get_node_mut(topo, parent_id);
    if (!parent) return BH_USB_ERR_NO_DEVICE;
    if (parent->type != BH_USB_TOPO_NODE_ROOT_HUB && parent->type != BH_USB_TOPO_NODE_HUB) {
        return BH_USB_ERR_BAD_STATE;
    }
    if (port_on_parent > parent->port_count) {
        return BH_USB_ERR_INVALID_ARG;
    }
    if (path_occupied(topo, parent_id, port_on_parent)) {
        return BH_USB_ERR_BUSY;
    }
    if ((uint32_t)(parent->depth + 1u) > topo->config.max_depth) {
        return BH_USB_ERR_LIMIT;
    }

    bh_usb_topo_node_t *slot = find_slot(topo);
    if (!slot) return BH_USB_ERR_NO_SPACE;

    zero_bytes(slot, sizeof(*slot));
    slot->in_use = true;
    slot->id = topo->next_node_id++;
    slot->type = BH_USB_TOPO_NODE_HUB;
    /* path = parent path + port_on_parent */
    slot->path = parent->path;
    if (slot->path.length < BH_USB_TOPO_MAX_DEPTH) {
        slot->path.ports[slot->path.length++] = port_on_parent;
    } else {
        /* undo */
        slot->in_use = false;
        return BH_USB_ERR_LIMIT;
    }
    slot->parent_id = parent_id;
    slot->port_on_parent = port_on_parent;
    slot->depth = (uint8_t)(parent->depth + 1u);
    slot->port_count = port_count;
    slot->connected = true;
    slot->address = 0u;
    slot->address_owned = false;
    topo->next_generation++;
    slot->generation = topo->next_generation;

    /* register child */
    if (parent->child_count < BH_USB_TOPO_MAX_PORTS) {
        parent->children[parent->child_count++] = slot->id;
    }

    topo->hub_count++;
    topo->node_count++;
    if (out_id) *out_id = slot->id;
    return BH_USB_OK;
}

bh_usb_status_t bh_usb_topology_register_device(bh_usb_topology_t *topo,
                                                uint32_t parent_id,
                                                uint8_t port_on_parent,
                                                uint8_t address,
                                                uint32_t *out_id)
{
    if (!topo || port_on_parent == 0u) return BH_USB_ERR_INVALID_ARG;

    if (topo->device_count >= topo->config.max_devices) {
        return BH_USB_ERR_NO_SPACE;
    }

    bh_usb_topo_node_t *parent = get_node_mut(topo, parent_id);
    if (!parent) return BH_USB_ERR_NO_DEVICE;
    if (parent->type != BH_USB_TOPO_NODE_ROOT_HUB && parent->type != BH_USB_TOPO_NODE_HUB) {
        return BH_USB_ERR_BAD_STATE;
    }
    if (port_on_parent > parent->port_count) {
        return BH_USB_ERR_INVALID_ARG;
    }
    if (path_occupied(topo, parent_id, port_on_parent)) {
        return BH_USB_ERR_BUSY;
    }
    /* Address handling. */
    uint8_t addr = address;
    bool allocated_here = false;
    if (addr == 0u) {
        bh_usb_status_t st = bh_usb_address_pool_alloc(bh_usb_topology_get_address_pool(topo), &addr);
        if (st != BH_USB_OK) return st;
        allocated_here = true;
    } else {
        if (addr < BH_USB_MIN_DEVICE_ADDR || addr > BH_USB_MAX_DEVICE_ADDR) {
            return BH_USB_ERR_INVALID_ARG;
        }
        if (bh_usb_topology_has_address(topo, addr)) {
            return BH_USB_ERR_BAD_STATE; /* duplicate */
        }
        /* ensure pool marks it allocated */
        /* We cannot directly set pool bitmap; attempt alloc hint? Simpler: mark by acquiring? 
           The pool has no "reserve specific address" API. We'll just track in topology and not pool. */
    }

    /* If address provided externally, ensure not duplicate in pool too. */
    if (!allocated_here) {
        /* best effort: if pool says allocated, duplicate */
        if (bh_usb_address_pool_is_allocated(bh_usb_topology_get_address_pool(topo), addr) ||
            bh_usb_address_pool_is_retiring(bh_usb_topology_get_address_pool(topo), addr)) {
            return BH_USB_ERR_BAD_STATE;
        }
    }

    bh_usb_topo_node_t *slot = find_slot(topo);
    if (!slot) {
        if (allocated_here) bh_usb_address_pool_release(bh_usb_topology_get_address_pool(topo), addr);
        return BH_USB_ERR_NO_SPACE;
    }

    zero_bytes(slot, sizeof(*slot));
    slot->in_use = true;
    slot->id = topo->next_node_id++;
    slot->type = BH_USB_TOPO_NODE_DEVICE;
    slot->path = parent->path;
    if (slot->path.length < BH_USB_TOPO_MAX_DEPTH) {
        slot->path.ports[slot->path.length++] = port_on_parent;
    } else {
        slot->in_use = false;
        if (allocated_here) bh_usb_address_pool_release(bh_usb_topology_get_address_pool(topo), addr);
        return BH_USB_ERR_LIMIT;
    }
    slot->parent_id = parent_id;
    slot->port_on_parent = port_on_parent;
    slot->depth = (uint8_t)(parent->depth + 1u);
    slot->port_count = 0u;
    slot->connected = true;
    slot->address = addr;
    slot->address_owned = true;
    topo->next_generation++;
    slot->generation = topo->next_generation;

    if (parent->child_count < BH_USB_TOPO_MAX_PORTS) {
        parent->children[parent->child_count++] = slot->id;
    }

    topo->device_count++;
    topo->node_count++;
    if (out_id) *out_id = slot->id;
    return BH_USB_OK;
}

/* Recursive removal. */
static void remove_subtree(bh_usb_topology_t *topo, uint32_t node_id)
{
    bh_usb_topo_node_t *node = get_node_mut(topo, node_id);
    if (!node || !node->in_use) return;

    /* remove children first */
    /* snapshot child ids */
    uint32_t kids[BH_USB_TOPO_MAX_PORTS];
    uint8_t kc = node->child_count;
    for (uint8_t i = 0u; i < kc && i < BH_USB_TOPO_MAX_PORTS; i++) {
        kids[i] = node->children[i];
    }
    for (uint8_t i = 0u; i < kc; i++) {
        remove_subtree(topo, kids[i]);
    }

    /* release address */
    if (node->type == BH_USB_TOPO_NODE_DEVICE && node->address_owned && node->address != 0u) {
        (void)bh_usb_address_pool_release(bh_usb_topology_get_address_pool(topo), node->address);
    }

    /* unlink from parent */
    if (node->parent_id != 0u) {
        bh_usb_topo_node_t *parent = get_node_mut(topo, node->parent_id);
        if (parent) {
            for (uint8_t i = 0u; i < parent->child_count; i++) {
                if (parent->children[i] == node_id) {
                    for (uint8_t j = i; j + 1u < parent->child_count; j++) {
                        parent->children[j] = parent->children[j + 1u];
                    }
                    parent->child_count--;
                    break;
                }
            }
        }
    }

    if (node->type == BH_USB_TOPO_NODE_DEVICE) {
        if (topo->device_count > 0u) topo->device_count--;
    } else if (node->type == BH_USB_TOPO_NODE_HUB || node->type == BH_USB_TOPO_NODE_ROOT_HUB) {
        if (topo->hub_count > 0u) topo->hub_count--;
        if (node->id == topo->root_id) topo->root_id = 0u;
    }

    zero_bytes(node, sizeof(*node));
    if (topo->node_count > 0u) topo->node_count--;
}

bh_usb_status_t bh_usb_topology_remove_node(bh_usb_topology_t *topo,
                                            uint32_t node_id)
{
    if (!topo || node_id == 0u) return BH_USB_ERR_INVALID_ARG;
    bh_usb_topo_node_t *node = get_node_mut(topo, node_id);
    if (!node) return BH_USB_ERR_NO_DEVICE;
    remove_subtree(topo, node_id);
    return BH_USB_OK;
}

bh_usb_topo_node_t *bh_usb_topology_get_node(bh_usb_topology_t *topo,
                                            uint32_t node_id)
{
    return get_node_mut(topo, node_id);
}

const bh_usb_topo_node_t *bh_usb_topology_get_node_const(const bh_usb_topology_t *topo,
                                                         uint32_t node_id)
{
    return get_node_const(topo, node_id);
}

bh_usb_status_t bh_usb_topology_get_path(const bh_usb_topology_t *topo,
                                        uint32_t node_id,
                                        bh_usb_topo_path_t *out_path)
{
    if (!topo || !out_path) return BH_USB_ERR_INVALID_ARG;
    const bh_usb_topo_node_t *node = get_node_const(topo, node_id);
    if (!node) return BH_USB_ERR_NO_DEVICE;
    *out_path = node->path;
    return BH_USB_OK;
}

bh_usb_status_t bh_usb_topology_find_by_path(const bh_usb_topology_t *topo,
                                            const bh_usb_topo_path_t *path,
                                            uint32_t *out_id)
{
    if (!topo || !path || !out_id) return BH_USB_ERR_INVALID_ARG;
    for (uint32_t i = 0u; i < BH_USB_TOPO_MAX_NODES; i++) {
        if (topo->nodes[i].in_use) {
            if (bh_usb_topology_path_equal(&topo->nodes[i].path, path)) {
                *out_id = topo->nodes[i].id;
                return BH_USB_OK;
            }
        }
    }
    return BH_USB_ERR_NO_DEVICE;
}

bool bh_usb_topology_has_address(const bh_usb_topology_t *topo, uint8_t address)
{
    if (!topo || address == 0u) return false;
    for (uint32_t i = 0u; i < BH_USB_TOPO_MAX_NODES; i++) {
        if (topo->nodes[i].in_use && topo->nodes[i].type == BH_USB_TOPO_NODE_DEVICE &&
            topo->nodes[i].address == address) {
            return true;
        }
    }
    return false;
}

bh_usb_status_t bh_usb_topology_release_address(bh_usb_topology_t *topo,
                                               uint8_t address)
{
    if (!topo || address == 0u) return BH_USB_ERR_INVALID_ARG;
    return bh_usb_address_pool_release(bh_usb_topology_get_address_pool(topo), address);
}

bool bh_usb_topology_path_equal(const bh_usb_topo_path_t *a,
                               const bh_usb_topo_path_t *b)
{
    if (!a || !b) return false;
    if (a->length != b->length) return false;
    for (uint8_t i = 0u; i < a->length; i++) {
        if (a->ports[i] != b->ports[i]) return false;
    }
    return true;
}

bh_usb_status_t bh_usb_topology_path_to_string(const bh_usb_topo_path_t *path,
                                              char *buf, size_t buf_size)
{
    if (!path || !buf || buf_size == 0u) return BH_USB_ERR_INVALID_ARG;
    size_t pos = 0u;
    buf[0] = '\0';
    const char prefix[] = "root";
    for (size_t i = 0u; prefix[i] != '\0' && pos + 1u < buf_size; i++) {
        buf[pos++] = prefix[i];
    }
    for (uint8_t i = 0u; i < path->length; i++) {
        /* append "/<port>" */
        if (pos + 1u >= buf_size) break;
        buf[pos++] = '/';
        /* convert port number */
        char num[4];
        uint8_t v = path->ports[i];
        int ni = 0;
        if (v == 0u) {
            num[ni++] = '0';
        } else {
            char tmp[4];
            int ti = 0;
            uint8_t x = v;
            while (x > 0u && ti < 3) {
                tmp[ti++] = (char)('0' + (x % 10u));
                x /= 10u;
            }
            while (ti > 0) {
                num[ni++] = tmp[--ti];
            }
        }
        num[ni] = '\0';
        for (int j = 0; j < ni && pos + 1u < buf_size; j++) {
            buf[pos++] = num[j];
        }
    }
    buf[pos] = '\0';
    return BH_USB_OK;
}

bh_usb_status_t bh_usb_topology_set_overcurrent(bh_usb_topology_t *topo,
                                               uint32_t node_id,
                                               bool overcurrent)
{
    if (!topo) return BH_USB_ERR_INVALID_ARG;
    bh_usb_topo_node_t *node = get_node_mut(topo, node_id);
    if (!node) return BH_USB_ERR_NO_DEVICE;
    node->overcurrent = overcurrent;
    return BH_USB_OK;
}

uint32_t bh_usb_topology_child_count(const bh_usb_topology_t *topo,
                                     uint32_t node_id)
{
    if (!topo) return 0u;
    const bh_usb_topo_node_t *node = get_node_const(topo, node_id);
    if (!node) return 0u;
    return node->child_count;
}