// SPDX-License-Identifier: MIT
#include "usb_hotplug.h"
#include "usb_enum.h"

static void zero_bytes(void *p, size_t n)
{
    uint8_t *q = (uint8_t *)p;
    for (size_t i = 0u; i < n; i++) q[i] = 0u;
}

static uint64_t read_now(const bh_usb_hotplug_manager_t *mgr)
{
    return mgr->clock->now_ns(mgr->clock_ctx);
}

static bh_usb_hotplug_port_t *get_port(bh_usb_hotplug_manager_t *mgr, uint32_t index)
{
    if (!mgr || index >= mgr->port_count) return NULL;
    return &mgr->ports[index];
}

const char *bh_usb_hotplug_state_string(bh_usb_hotplug_state_t state)
{
    switch (state) {
    case BH_USB_HP_DISCONNECTED: return "DISCONNECTED";
    case BH_USB_HP_ATTACHED: return "ATTACHED";
    case BH_USB_HP_DEBOUNCE: return "DEBOUNCE";
    case BH_USB_HP_RESET_ASSERT: return "RESET_ASSERT";
    case BH_USB_HP_RESET_RECOVERY: return "RESET_RECOVERY";
    case BH_USB_HP_ENUMERATING: return "ENUMERATING";
    case BH_USB_HP_ACTIVE: return "ACTIVE";
    case BH_USB_HP_FAILED: return "FAILED";
    case BH_USB_HP_CLEANUP_WAIT: return "CLEANUP_WAIT";
    case BH_USB_HP_OVERCURRENT: return "OVERCURRENT";
    }
    return "UNKNOWN";
}

bh_usb_status_t bh_usb_hotplug_init(bh_usb_hotplug_manager_t *mgr,
                                    const bh_usb_transport_ops_t *transport,
                                    void *transport_ctx,
                                    const bh_usb_clock_ops_t *clock,
                                    void *clock_ctx,
                                    bh_usb_topology_t *topology)
{
    if (!mgr || !transport || !clock) return BH_USB_ERR_INVALID_ARG;
    if (!transport->reset_port || !transport->port_status) return BH_USB_ERR_INVALID_ARG;
    zero_bytes(mgr, sizeof(*mgr));
    mgr->transport = transport;
    mgr->transport_ctx = transport_ctx;
    mgr->clock = clock;
    mgr->clock_ctx = clock_ctx;
    mgr->topology = topology;
    mgr->port_count = 0u;
    for (uint32_t i = 0u; i < BH_USB_HOTPLUG_MAX_PORTS; i++) {
        mgr->ports[i].port_id = i;
        mgr->ports[i].state = BH_USB_HP_DISCONNECTED;
    }
    return BH_USB_OK;
}

bh_usb_status_t bh_usb_hotplug_add_port(bh_usb_hotplug_manager_t *mgr,
                                        uint32_t parent_node_id,
                                        uint8_t port_number)
{
    if (!mgr || mgr->port_count >= BH_USB_HOTPLUG_MAX_PORTS || port_number == 0u) {
        return BH_USB_ERR_LIMIT;
    }
    bh_usb_hotplug_port_t *p = &mgr->ports[mgr->port_count++];
    zero_bytes(p, sizeof(*p));
    p->port_id = mgr->port_count - 1u;
    p->parent_node_id = parent_node_id;
    p->port_number = port_number;
    p->state = BH_USB_HP_DISCONNECTED;
    p->max_retries = 3u;
    p->debounce_ns = BH_USB_DEFAULT_DEBOUNCE_NS;
    p->reset_pulse_ns = BH_USB_DEFAULT_RESET_PULSE_NS;
    p->reset_recovery_ns = BH_USB_DEFAULT_RESET_RECOVERY_NS;
    p->transfer_timeout_ns = BH_USB_DEFAULT_TRANSFER_TIMEOUT_NS;
    return BH_USB_OK;
}

uint64_t bh_usb_hotplug_now_ns(const bh_usb_hotplug_manager_t *mgr)
{
    if (!mgr || !mgr->clock) return 0u;
    return mgr->clock->now_ns(mgr->clock_ctx);
}

bh_usb_status_t bh_usb_hotplug_on_connect(bh_usb_hotplug_manager_t *mgr,
                                          uint32_t port_index,
                                          bh_usb_speed_t speed)
{
    (void)speed;
    bh_usb_hotplug_port_t *p = get_port(mgr, port_index);
    if (!p) return BH_USB_ERR_INVALID_ARG;
    if (p->state == BH_USB_HP_CLEANUP_WAIT) return BH_USB_ERR_BUSY;
    if (p->state != BH_USB_HP_DISCONNECTED && p->state != BH_USB_HP_FAILED &&
        p->state != BH_USB_HP_OVERCURRENT) {
        return BH_USB_ERR_BUSY;
    }
    p->connected = true;
    p->overcurrent = false;
    p->state = BH_USB_HP_DEBOUNCE;
    p->deadline_ns = read_now(mgr) + p->debounce_ns;
    p->retry_count = 0u;
    p->cancel_pending = false;
    p->detached_during_cleanup = false;
    mgr->next_generation++;
    p->generation = mgr->next_generation;
    return BH_USB_OK;
}

bh_usb_status_t bh_usb_hotplug_on_disconnect(bh_usb_hotplug_manager_t *mgr,
                                            uint32_t port_index)
{
    bh_usb_hotplug_port_t *p = get_port(mgr, port_index);
    if (!p) return BH_USB_ERR_INVALID_ARG;
    if (p->state == BH_USB_HP_CLEANUP_WAIT) {
        p->detached_during_cleanup = true;
        return BH_USB_OK;
    }
    p->connected = false;
    /* remove device node if present */
    if (p->address_owned && p->address != 0u && mgr->topology) {
        /* find node by address? Remove by scanning */
        for (uint32_t i = 0u; i < BH_USB_TOPO_MAX_NODES; i++) {
            if (mgr->topology->nodes[i].in_use &&
                mgr->topology->nodes[i].type == BH_USB_TOPO_NODE_DEVICE &&
                mgr->topology->nodes[i].address == p->address) {
                (void)bh_usb_topology_remove_node(mgr->topology, mgr->topology->nodes[i].id);
                break;
            }
        }
    }
    p->address = 0u;
    p->address_owned = false;
    p->state = BH_USB_HP_DISCONNECTED;
    return BH_USB_OK;
}

bh_usb_status_t bh_usb_hotplug_on_overcurrent(bh_usb_hotplug_manager_t *mgr,
                                             uint32_t port_index)
{
    bh_usb_hotplug_port_t *p = get_port(mgr, port_index);
    if (!p) return BH_USB_ERR_INVALID_ARG;
    p->overcurrent = true;
    p->connected = false;
    if (p->address_owned && p->address != 0u && mgr->topology) {
        for (uint32_t i = 0u; i < BH_USB_TOPO_MAX_NODES; i++) {
            if (mgr->topology->nodes[i].in_use &&
                mgr->topology->nodes[i].type == BH_USB_TOPO_NODE_DEVICE &&
                mgr->topology->nodes[i].address == p->address) {
                (void)bh_usb_topology_remove_node(mgr->topology, mgr->topology->nodes[i].id);
                break;
            }
        }
    }
    p->address = 0u;
    p->address_owned = false;
    p->state = BH_USB_HP_OVERCURRENT;
    return BH_USB_OK;
}

bh_usb_status_t bh_usb_hotplug_tick(bh_usb_hotplug_manager_t *mgr)
{
    if (!mgr) return BH_USB_ERR_INVALID_ARG;
    uint64_t now = read_now(mgr);
    for (uint32_t i = 0u; i < mgr->port_count; i++) {
        bh_usb_hotplug_port_t *p = &mgr->ports[i];
        if (p->state == BH_USB_HP_DISCONNECTED || p->state == BH_USB_HP_ACTIVE ||
            p->state == BH_USB_HP_FAILED || p->state == BH_USB_HP_OVERCURRENT ||
            p->state == BH_USB_HP_CLEANUP_WAIT) {
            continue;
        }
        if (now < p->deadline_ns) continue;

        if (p->state == BH_USB_HP_DEBOUNCE) {
            bh_usb_port_status_t pst;
            zero_bytes(&pst, sizeof(pst));
            bh_usb_status_t st = mgr->transport->port_status(mgr->transport_ctx, p->port_number, &pst);
            if (st != BH_USB_OK || !pst.connected) {
                p->connected = false;
                p->state = BH_USB_HP_DISCONNECTED;
                continue;
            }
            bh_usb_status_t rst = mgr->transport->reset_port(mgr->transport_ctx, p->port_number, true);
            if (rst != BH_USB_OK && rst != BH_USB_IN_PROGRESS) {
                p->state = BH_USB_HP_FAILED;
                continue;
            }
            p->state = BH_USB_HP_RESET_ASSERT;
            p->deadline_ns = now + p->reset_pulse_ns;
        } else if (p->state == BH_USB_HP_RESET_ASSERT) {
            (void)mgr->transport->reset_port(mgr->transport_ctx, p->port_number, false);
            p->state = BH_USB_HP_RESET_RECOVERY;
            p->deadline_ns = now + p->reset_recovery_ns;
        } else if (p->state == BH_USB_HP_RESET_RECOVERY) {
            bh_usb_port_status_t pst;
            zero_bytes(&pst, sizeof(pst));
            bh_usb_status_t st = mgr->transport->port_status(mgr->transport_ctx, p->port_number, &pst);
            if (st != BH_USB_OK || !pst.connected) {
                p->connected = false;
                p->state = BH_USB_HP_DISCONNECTED;
                continue;
            }
            if (pst.speed == BH_USB_SPEED_UNKNOWN) {
                p->state = BH_USB_HP_FAILED;
                continue;
            }
            /* register device in topology */
            if (mgr->topology) {
                uint32_t node_id = 0u;
                bh_usb_status_t rst = bh_usb_topology_register_device(mgr->topology, p->parent_node_id,
                                                                    p->port_number, 0u, &node_id);
                if (rst == BH_USB_OK) {
                    bh_usb_topo_node_t *node = bh_usb_topology_get_node(mgr->topology, node_id);
                    if (node) {
                        p->address = node->address;
                        p->address_owned = true;
                    }
                } else {
                    /* address exhaustion or capacity */
                    p->state = BH_USB_HP_FAILED;
                    continue;
                }
            }
            p->state = BH_USB_HP_ENUMERATING;
            p->deadline_ns = now;
        } else if (p->state == BH_USB_HP_ENUMERATING) {
            p->state = BH_USB_HP_ACTIVE;
            mgr->completed++;
        } else if (p->state == BH_USB_HP_FAILED) {
            if (p->retry_count < p->max_retries) {
                p->retry_count++;
                p->state = BH_USB_HP_DEBOUNCE;
                p->deadline_ns = now + p->debounce_ns;
            }
        }
    }
    return BH_USB_OK;
}

bh_usb_status_t bh_usb_hotplug_on_completion(bh_usb_hotplug_manager_t *mgr,
                                            uint32_t port_index,
                                            bh_usb_status_t status)
{
    bh_usb_hotplug_port_t *p = get_port(mgr, port_index);
    if (!p) return BH_USB_ERR_INVALID_ARG;
    if (p->state != BH_USB_HP_CLEANUP_WAIT) {
        mgr->stale_completions_ignored++;
        return BH_USB_ERR_STALE;
    }
    bool detached = p->detached_during_cleanup;
    if (detached) {
        p->state = BH_USB_HP_DISCONNECTED;
        p->connected = false;
    } else {
        p->state = (status == BH_USB_OK) ? BH_USB_HP_FAILED : BH_USB_HP_FAILED;
        mgr->failed++;
    }
    p->address = 0u;
    p->address_owned = false;
    p->tx_in_flight = false;
    p->cancel_pending = false;
    p->active_tx_id = 0u;
    return BH_USB_OK;
}

const bh_usb_hotplug_port_t *bh_usb_hotplug_get_port(const bh_usb_hotplug_manager_t *mgr,
                                                     uint32_t port_index)
{
    if (!mgr || port_index >= mgr->port_count) return NULL;
    return &mgr->ports[port_index];
}