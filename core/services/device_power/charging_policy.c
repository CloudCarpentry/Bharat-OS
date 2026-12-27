#include "charging_policy.h"
#include <string.h>

#define BH_DEFAULT_MAX_CHARGE_UA 2000000U

void bh_charging_policy_init(bh_charging_policy_t *pol) {
    if (!pol) {
        return;
    }
    memset(pol, 0, sizeof(*pol));
    pol->user_charging_enabled = 1U;
    pol->charge_limit_pct = 100U;
    pol->user_max_current_ua = BH_DEFAULT_MAX_CHARGE_UA;
    pol->thermal_cap_pct = 100U;
}

static bh_pwr_status_t push_effective_policy(bh_charging_policy_t *pol, const bh_power_backend_t *backend) {
    if (!backend || !backend->ops || !backend->ops->request_power_policy) {
        return BH_PWR_ERR_UNSUPPORTED;
    }
    bh_charging_policy_req_v1_t eff;
    eff.enable_charging = (pol->user_charging_enabled && pol->thermal_cap_pct > 0U) ? 1U : 0U;
    eff.charge_limit_pct = pol->charge_limit_pct;
    eff.reserved = 0U;
    uint32_t base_ua = pol->user_max_current_ua > 0U ? pol->user_max_current_ua : BH_DEFAULT_MAX_CHARGE_UA;
    eff.max_current_ua = (uint32_t)(((uint64_t)base_ua * pol->thermal_cap_pct) / 100ULL);
    if (eff.enable_charging && eff.max_current_ua == 0U) {
        eff.max_current_ua = 100000U; /* Minimum trickle floor when enabled */
    }
    return backend->ops->request_power_policy(backend->ctx, &eff);
}

bh_pwr_status_t bh_charging_policy_apply(bh_charging_policy_t *pol,
                                         const bh_power_backend_t *backend,
                                         const bh_charging_policy_req_v1_t *req) {
    if (!pol || !backend || !req) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    if (req->charge_limit_pct < 50U || req->charge_limit_pct > 100U) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    pol->user_charging_enabled = req->enable_charging ? 1U : 0U;
    pol->charge_limit_pct = req->charge_limit_pct;
    if (req->max_current_ua > 0U) {
        pol->user_max_current_ua = req->max_current_ua;
    }
    return push_effective_policy(pol, backend);
}

bh_pwr_status_t bh_charging_policy_set_thermal_cap(bh_charging_policy_t *pol,
                                                   const bh_power_backend_t *backend,
                                                   uint32_t cap_pct) {
    if (!pol || !backend || cap_pct > 100U) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    if (pol->thermal_cap_pct == cap_pct) {
        return BH_PWR_OK;
    }
    pol->thermal_cap_pct = cap_pct;
    return push_effective_policy(pol, backend);
}

bh_pwr_status_t bh_charging_policy_poll(bh_charging_policy_t *pol,
                                        const bh_power_backend_t *backend,
                                        bh_power_event_queue_t *events,
                                        uint64_t now_ns,
                                        bh_charger_info_v1_t *out_info) {
    if (!pol || !backend || !backend->ops || !backend->ops->get_charger_info || !out_info) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    bh_charger_info_v1_t info;
    bh_pwr_status_t st = backend->ops->get_charger_info(backend->ctx, &info);
    if (st != BH_PWR_OK) {
        return st;
    }
    info.thermal_throttled = (pol->thermal_cap_pct < 100U) ? 1U : 0U;
    if (events && (!pol->has_sample || pol->last_charger.fault != info.fault) && info.fault != BH_CHARGER_FAULT_NONE) {
        bh_power_event_queue_push(events, BH_PWR_EVT_CHARGER_FAULT, info.data_source,
                                  3U, (int32_t)info.fault, 0, now_ns);
    }
    pol->last_charger = info;
    pol->has_sample = 1U;
    *out_info = info;
    return BH_PWR_OK;
}
