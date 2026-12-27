#include "thermal_policy_svc.h"
#include <string.h>

static bh_thermal_severity_t eval_zone_with_hysteresis(bh_thermal_severity_t prev,
                                                       int32_t temp_mc,
                                                       const bh_thermal_zone_cfg_t *cfg) {
    int32_t hyst = cfg->hysteresis_mc;

    if (temp_mc >= cfg->critical_mc) {
        return BH_THERMAL_SEV_CRITICAL;
    }
    if (prev == BH_THERMAL_SEV_CRITICAL && temp_mc > (cfg->critical_mc - hyst)) {
        return BH_THERMAL_SEV_CRITICAL;
    }

    if (temp_mc >= cfg->hot_mc) {
        return BH_THERMAL_SEV_HOT;
    }
    if (prev >= BH_THERMAL_SEV_HOT && temp_mc > (cfg->hot_mc - hyst)) {
        return BH_THERMAL_SEV_HOT;
    }

    if (temp_mc >= cfg->warm_mc) {
        return BH_THERMAL_SEV_WARM;
    }
    if (prev >= BH_THERMAL_SEV_WARM && temp_mc > (cfg->warm_mc - hyst)) {
        return BH_THERMAL_SEV_WARM;
    }

    return BH_THERMAL_SEV_NORMAL;
}

void bh_thermal_policy_svc_init(bh_thermal_policy_svc_t *svc,
                                const bh_thermal_zone_cfg_t cfgs[BH_THERMAL_MAX_ZONES]) {
    if (!svc) {
        return;
    }
    memset(svc, 0, sizeof(*svc));
    if (cfgs) {
        for (uint32_t i = 0U; i < BH_THERMAL_MAX_ZONES; ++i) {
            svc->zone_cfg[i] = cfgs[i];
        }
    } else {
        /* Default simulation-only profile thresholds when no board table supplied */
        for (uint32_t i = 0U; i < BH_THERMAL_MAX_ZONES; ++i) {
            svc->zone_cfg[i].warm_mc = 45000;
            svc->zone_cfg[i].hot_mc = 60000;
            svc->zone_cfg[i].critical_mc = 75000;
            svc->zone_cfg[i].hysteresis_mc = 3000;
        }
    }
}

bh_pwr_status_t bh_thermal_policy_svc_evaluate(bh_thermal_policy_svc_t *svc,
                                               const bh_power_backend_t *backend,
                                               bh_power_event_queue_t *events,
                                               uint64_t now_ns,
                                               bh_thermal_info_v1_t *out_info) {
    if (!svc || !backend || !backend->ops || !backend->ops->get_temperature || !out_info) {
        return BH_PWR_ERR_INVALID_ARG;
    }

    bh_thermal_info_v1_t info;
    memset(&info, 0, sizeof(info));
    info.zone_count = BH_THERMAL_MAX_ZONES;
    info.timestamp_ns = now_ns;
    info.max_freq_pct = 100U;
    info.charger_cap_pct = 100U;

    bh_thermal_severity_t overall = BH_THERMAL_SEV_NORMAL;
    uint8_t any_valid = 0U;

    for (uint32_t i = 0U; i < BH_THERMAL_MAX_ZONES; ++i) {
        bh_thermal_zone_reading_v1_t r;
        bh_pwr_status_t st = backend->ops->get_temperature(backend->ctx, (bh_thermal_zone_id_t)i, &r);
        if (st != BH_PWR_OK) {
            r.zone_id = (uint8_t)i;
            r.validity = BH_PWR_VAL_UNKNOWN;
            r.data_source = BH_PWR_SRC_NONE;
            r.severity = (uint8_t)svc->zone_sev[i];
            r.temp_mc = 0;
        } else if (r.validity == BH_PWR_VAL_AVAILABLE) {
            any_valid = 1U;
            info.data_source = r.data_source;
            svc->zone_sev[i] = eval_zone_with_hysteresis(svc->zone_sev[i], r.temp_mc, &svc->zone_cfg[i]);
            r.severity = (uint8_t)svc->zone_sev[i];
            if (svc->zone_sev[i] > overall) {
                overall = svc->zone_sev[i];
            }
        }
        info.zones[i] = r;
    }

    if (!any_valid) {
        info.overall_severity = (uint8_t)BH_THERMAL_SEV_NORMAL;
        *out_info = info;
        svc->last_info = info;
        return BH_PWR_OK;
    }

    info.overall_severity = (uint8_t)overall;
    switch (overall) {
        case BH_THERMAL_SEV_WARM:
            info.active_mitigations = BH_THERM_ACT_DIM_DISPLAY | BH_THERM_ACT_REDUCE_BACKGROUND | BH_THERM_ACT_LIMIT_CHARGING;
            info.max_freq_pct = 85U;
            info.charger_cap_pct = 75U;
            break;
        case BH_THERMAL_SEV_HOT:
            info.active_mitigations = BH_THERM_ACT_DIM_DISPLAY | BH_THERM_ACT_LIMIT_PERF |
                                      BH_THERM_ACT_REDUCE_BACKGROUND | BH_THERM_ACT_LIMIT_CHARGING |
                                      BH_THERM_ACT_SUSPEND_ACCEL | BH_THERM_ACT_NOTIFY_USER;
            info.max_freq_pct = 60U;
            info.charger_cap_pct = 40U;
            break;
        case BH_THERMAL_SEV_CRITICAL:
            info.active_mitigations = BH_THERM_ACT_DIM_DISPLAY | BH_THERM_ACT_LIMIT_PERF |
                                      BH_THERM_ACT_REDUCE_BACKGROUND | BH_THERM_ACT_LIMIT_CHARGING |
                                      BH_THERM_ACT_SUSPEND_ACCEL | BH_THERM_ACT_NOTIFY_USER |
                                      BH_THERM_ACT_GRACEFUL_SHUTDOWN;
            info.max_freq_pct = 35U;
            info.charger_cap_pct = 0U;
            break;
        case BH_THERMAL_SEV_NORMAL:
        default:
            info.active_mitigations = 0U;
            info.max_freq_pct = 100U;
            info.charger_cap_pct = 100U;
            break;
    }

    if (events && svc->last_overall_sev != overall) {
        bh_power_event_queue_push(events, BH_PWR_EVT_THERMAL_STATE_CHANGED, info.data_source,
                                  (uint8_t)overall, (int32_t)svc->last_overall_sev, (int32_t)overall, now_ns);
        if (overall == BH_THERMAL_SEV_CRITICAL) {
            bh_power_event_queue_push(events, BH_PWR_EVT_SHUTDOWN_RECOMMENDED, info.data_source,
                                      3U, (int32_t)BH_THERMAL_SEV_CRITICAL, 0, now_ns);
        }
    }

    svc->last_overall_sev = overall;
    svc->last_info = info;
    *out_info = info;
    return BH_PWR_OK;
}
