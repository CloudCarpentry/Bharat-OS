#include "battery_monitor.h"
#include <string.h>

void bh_battery_monitor_init(bh_battery_monitor_t *mon, const bh_battery_monitor_cfg_t *cfg) {
    if (!mon) {
        return;
    }
    memset(mon, 0, sizeof(*mon));
    if (cfg) {
        mon->cfg = *cfg;
    } else {
        mon->cfg.low_soc_pct = 15U;
        mon->cfg.critical_soc_pct = 5U;
        mon->cfg.stale_threshold_ns = 30000000000ULL; /* 30 seconds */
    }
}

bh_pwr_status_t bh_battery_monitor_poll(bh_battery_monitor_t *mon,
                                        const bh_power_backend_t *backend,
                                        bh_power_event_queue_t *events,
                                        uint64_t now_ns,
                                        bh_battery_info_v1_t *out_info) {
    if (!mon || !backend || !backend->ops || !backend->ops->get_battery_info || !out_info) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    bh_battery_info_v1_t info;
    bh_pwr_status_t st = backend->ops->get_battery_info(backend->ctx, &info);
    if (st != BH_PWR_OK) {
        return st;
    }

    /* Detect stale measurements when timestamp lags behind now_ns */
    if (mon->cfg.stale_threshold_ns > 0ULL &&
        now_ns > info.timestamp_ns &&
        (now_ns - info.timestamp_ns) > mon->cfg.stale_threshold_ns) {
        if (info.soc_validity == BH_PWR_VAL_AVAILABLE) {
            info.soc_validity = BH_PWR_VAL_STALE;
        }
        if (info.voltage_validity == BH_PWR_VAL_AVAILABLE) {
            info.voltage_validity = BH_PWR_VAL_STALE;
        }
        if (info.current_validity == BH_PWR_VAL_AVAILABLE) {
            info.current_validity = BH_PWR_VAL_STALE;
        }
        if (info.temp_validity == BH_PWR_VAL_AVAILABLE) {
            info.temp_validity = BH_PWR_VAL_STALE;
        }
        info.time_est_validity = BH_PWR_VAL_STALE;
    }

    /* Never fabricate time estimates when telemetry is unavailable or stale */
    if (info.soc_validity != BH_PWR_VAL_AVAILABLE || info.current_validity != BH_PWR_VAL_AVAILABLE) {
        info.time_est_validity = (info.soc_validity == BH_PWR_VAL_STALE) ? BH_PWR_VAL_STALE : BH_PWR_VAL_UNKNOWN;
        info.time_to_empty_sec = 0U;
        info.time_to_full_sec = 0U;
    }

    if (events) {
        if (mon->has_sample && mon->last_ext_power != info.external_power) {
            bh_power_event_queue_push(events, BH_PWR_EVT_EXTERNAL_POWER_CHANGED, info.data_source,
                                      1U, (int32_t)info.external_power, 0, now_ns);
        }
        if (mon->has_sample && mon->last_charge_state != info.charge_state) {
            bh_power_event_queue_push(events, BH_PWR_EVT_CHARGING_STATE_CHANGED, info.data_source,
                                      1U, (int32_t)info.charge_state, 0, now_ns);
        }
        if (info.present && info.soc_validity == BH_PWR_VAL_AVAILABLE) {
            uint8_t is_crit = (info.soc_percent <= mon->cfg.critical_soc_pct) ? 1U : 0U;
            uint8_t is_low = (info.soc_percent <= mon->cfg.low_soc_pct) ? 1U : 0U;
            if (is_crit && !mon->critical_active) {
                bh_power_event_queue_push(events, BH_PWR_EVT_BATTERY_CRITICAL, info.data_source,
                                          3U, (int32_t)info.soc_percent, 0, now_ns);
            }
            if (is_low && !mon->low_active) {
                bh_power_event_queue_push(events, BH_PWR_EVT_BATTERY_LOW, info.data_source,
                                          2U, (int32_t)info.soc_percent, 0, now_ns);
            }
            mon->critical_active = is_crit;
            mon->low_active = is_low;
        } else if (!info.present) {
            mon->critical_active = 0U;
            mon->low_active = 0U;
        }
    }

    mon->last_ext_power = info.external_power;
    mon->last_charge_state = info.charge_state;
    mon->last_info = info;
    mon->has_sample = 1U;
    *out_info = info;
    return BH_PWR_OK;
}
