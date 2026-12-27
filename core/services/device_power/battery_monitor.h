#ifndef BHARAT_BATTERY_MONITOR_H
#define BHARAT_BATTERY_MONITOR_H

#include "power_backend.h"
#include "power_events.h"

typedef struct bh_battery_monitor_cfg {
    uint32_t low_soc_pct;
    uint32_t critical_soc_pct;
    uint64_t stale_threshold_ns;
} bh_battery_monitor_cfg_t;

typedef struct bh_battery_monitor {
    bh_battery_monitor_cfg_t cfg;
    bh_battery_info_v1_t last_info;
    uint8_t has_sample;
    uint8_t low_active;
    uint8_t critical_active;
    uint8_t last_ext_power;
    uint8_t last_charge_state;
} bh_battery_monitor_t;

void bh_battery_monitor_init(bh_battery_monitor_t *mon, const bh_battery_monitor_cfg_t *cfg);

bh_pwr_status_t bh_battery_monitor_poll(bh_battery_monitor_t *mon,
                                        const bh_power_backend_t *backend,
                                        bh_power_event_queue_t *events,
                                        uint64_t now_ns,
                                        bh_battery_info_v1_t *out_info);

#endif /* BHARAT_BATTERY_MONITOR_H */
