// SPDX-License-Identifier: MIT
#ifndef BHARAT_DRIVER_USB_HOTPLUG_H
#define BHARAT_DRIVER_USB_HOTPLUG_H

#include "usb_transport.h"
#include "usb_topology.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef BH_USB_HOTPLUG_MAX_PORTS
#define BH_USB_HOTPLUG_MAX_PORTS 32u
#endif

typedef enum {
    BH_USB_HP_DISCONNECTED = 0,
    BH_USB_HP_ATTACHED,
    BH_USB_HP_DEBOUNCE,
    BH_USB_HP_RESET_ASSERT,
    BH_USB_HP_RESET_RECOVERY,
    BH_USB_HP_ENUMERATING,
    BH_USB_HP_ACTIVE,
    BH_USB_HP_FAILED,
    BH_USB_HP_CLEANUP_WAIT,
    BH_USB_HP_OVERCURRENT
} bh_usb_hotplug_state_t;

typedef struct {
    uint32_t port_id;
    uint32_t parent_node_id;
    uint8_t port_number;
    bh_usb_hotplug_state_t state;
    bool connected;
    bool overcurrent;
    uint8_t retry_count;
    uint8_t max_retries;
    uint8_t address;
    bool address_owned;
    uint64_t deadline_ns;
    uint64_t debounce_ns;
    uint64_t reset_pulse_ns;
    uint64_t reset_recovery_ns;
    uint64_t transfer_timeout_ns;
    uint64_t active_tx_id;
    bool tx_in_flight;
    bool cancel_pending;
    bool detached_during_cleanup;
    uint64_t generation;
} bh_usb_hotplug_port_t;

typedef struct {
    const bh_usb_transport_ops_t *transport;
    void *transport_ctx;
    const bh_usb_clock_ops_t *clock;
    void *clock_ctx;
    bh_usb_topology_t *topology;
    bh_usb_hotplug_port_t ports[BH_USB_HOTPLUG_MAX_PORTS];
    uint32_t port_count;
    uint64_t next_generation;
    uint64_t stale_completions_ignored;
    uint64_t completed;
    uint64_t failed;
} bh_usb_hotplug_manager_t;

bh_usb_status_t bh_usb_hotplug_init(bh_usb_hotplug_manager_t *mgr,
                                    const bh_usb_transport_ops_t *transport,
                                    void *transport_ctx,
                                    const bh_usb_clock_ops_t *clock,
                                    void *clock_ctx,
                                    bh_usb_topology_t *topology);

bh_usb_status_t bh_usb_hotplug_add_port(bh_usb_hotplug_manager_t *mgr,
                                        uint32_t parent_node_id,
                                        uint8_t port_number);

uint64_t bh_usb_hotplug_now_ns(const bh_usb_hotplug_manager_t *mgr);

bh_usb_status_t bh_usb_hotplug_on_connect(bh_usb_hotplug_manager_t *mgr,
                                          uint32_t port_index,
                                          bh_usb_speed_t speed);

bh_usb_status_t bh_usb_hotplug_on_disconnect(bh_usb_hotplug_manager_t *mgr,
                                            uint32_t port_index);

bh_usb_status_t bh_usb_hotplug_on_overcurrent(bh_usb_hotplug_manager_t *mgr,
                                             uint32_t port_index);

bh_usb_status_t bh_usb_hotplug_tick(bh_usb_hotplug_manager_t *mgr);

bh_usb_status_t bh_usb_hotplug_on_completion(bh_usb_hotplug_manager_t *mgr,
                                            uint32_t port_index,
                                            bh_usb_status_t status);

const bh_usb_hotplug_port_t *bh_usb_hotplug_get_port(const bh_usb_hotplug_manager_t *mgr,
                                                     uint32_t port_index);

const char *bh_usb_hotplug_state_string(bh_usb_hotplug_state_t state);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_DRIVER_USB_HOTPLUG_H */
