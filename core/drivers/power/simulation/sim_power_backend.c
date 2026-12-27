#include "sim_power_backend.h"
#include <string.h>

#define SIM_DEFAULT_FULL_UAH 4000000U
#define SIM_TEMP_MIN_VALID_MC (-60000)
#define SIM_TEMP_MAX_VALID_MC (150000)

static void sim_push_event(bh_sim_power_state_t *sim,
                           bh_power_event_type_t type,
                           uint8_t severity,
                           int32_t arg0,
                           int32_t arg1) {
    if (!sim) {
        return;
    }
    if (sim->eq_count >= BH_SIM_POWER_EVENT_QUEUE_CAP) {
        /* Bounded FIFO: drop oldest to preserve latest deterministic state */
        sim->eq_head = (sim->eq_head + 1U) % BH_SIM_POWER_EVENT_QUEUE_CAP;
        sim->eq_count--;
    }
    bh_power_event_v1_t *ev = &sim->event_queue[sim->eq_tail];
    ev->seq = ++sim->next_event_seq;
    ev->type = (uint8_t)type;
    ev->data_source = BH_PWR_SRC_SIMULATED;
    ev->severity = severity;
    ev->reserved = 0U;
    ev->arg0 = arg0;
    ev->arg1 = arg1;
    ev->timestamp_ns = bh_sim_power_now_ns(sim);
    sim->eq_tail = (sim->eq_tail + 1U) % BH_SIM_POWER_EVENT_QUEUE_CAP;
    sim->eq_count++;
}

static void sim_check_soc_thresholds(bh_sim_power_state_t *sim) {
    if (!sim || !sim->battery_present) {
        return;
    }
    if (sim->soc_percent <= sim->critical_threshold_pct) {
        if (!sim->critical_emitted) {
            sim->critical_emitted = 1U;
            sim_push_event(sim, BH_PWR_EVT_BATTERY_CRITICAL, 3U, (int32_t)sim->soc_percent, 0);
        }
    } else {
        sim->critical_emitted = 0U;
    }

    if (sim->soc_percent <= sim->low_threshold_pct) {
        if (!sim->low_emitted) {
            sim->low_emitted = 1U;
            sim_push_event(sim, BH_PWR_EVT_BATTERY_LOW, 2U, (int32_t)sim->soc_percent, 0);
        }
    } else {
        sim->low_emitted = 0U;
    }
}

uint64_t bh_sim_power_now_ns(const bh_sim_power_state_t *sim) {
    if (!sim) {
        return 0ULL;
    }
    if (sim->clock_fn) {
        return sim->clock_fn(sim->clock_ctx);
    }
    return sim->internal_now_ns;
}

void bh_sim_power_advance_ns(bh_sim_power_state_t *sim, uint64_t delta_ns) {
    if (!sim) {
        return;
    }
    sim->internal_now_ns += delta_ns;
}

void bh_sim_power_init(bh_sim_power_state_t *sim,
                       bh_sim_clock_now_ns_fn clock_fn,
                       void *clock_ctx) {
    if (!sim) {
        return;
    }
    memset(sim, 0, sizeof(*sim));
    sim->clock_fn = clock_fn;
    sim->clock_ctx = clock_ctx;
    sim->internal_now_ns = 1000000000ULL;
    sim->suspend_supported = 1U;
    sim->battery_present = 1U;
    sim->charging_enabled = 1U;
    sim->soc_percent = 76U;
    sim->soh_percent = 98U;
    sim->voltage_uv = 3950000;
    sim->current_ua = -450000;
    sim->charge_full_uah = SIM_DEFAULT_FULL_UAH;
    sim->charge_now_uah = (SIM_DEFAULT_FULL_UAH / 100U) * sim->soc_percent;
    sim->cycle_count = 42U;
    sim->charge_limit_pct = 100U;
    sim->max_charge_current_ua = 2000000U;
    sim->low_threshold_pct = 15U;
    sim->critical_threshold_pct = 5U;

    for (uint32_t i = 0U; i < BH_THERMAL_MAX_ZONES; ++i) {
        sim->zone_temp_mc[i] = 32000; /* 32.0 C nominal */
    }
}

bh_pwr_status_t bh_sim_power_set_battery_present(bh_sim_power_state_t *sim, uint8_t present) {
    if (!sim) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    sim->battery_present = present ? 1U : 0U;
    if (!sim->battery_present) {
        sim->soc_percent = 0U;
        sim->charge_now_uah = 0U;
        sim->current_ua = 0;
    }
    return BH_PWR_OK;
}

bh_pwr_status_t bh_sim_power_set_soc(bh_sim_power_state_t *sim, uint32_t soc_pct) {
    if (!sim || soc_pct > 100U) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    if (!sim->battery_present) {
        return BH_PWR_ERR_UNAVAILABLE;
    }
    sim->soc_percent = soc_pct;
    sim->charge_now_uah = (sim->charge_full_uah / 100U) * soc_pct;
    sim->voltage_uv = 3300000 + (int32_t)(soc_pct * 9000U);
    sim_check_soc_thresholds(sim);
    return BH_PWR_OK;
}

bh_pwr_status_t bh_sim_power_step_discharge(bh_sim_power_state_t *sim, uint32_t delta_pct) {
    if (!sim || delta_pct > 100U) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    if (!sim->battery_present) {
        return BH_PWR_ERR_UNAVAILABLE;
    }
    uint32_t next = (sim->soc_percent > delta_pct) ? (sim->soc_percent - delta_pct) : 0U;
    sim->current_ua = -500000;
    return bh_sim_power_set_soc(sim, next);
}

bh_pwr_status_t bh_sim_power_step_charge(bh_sim_power_state_t *sim, uint32_t delta_pct) {
    if (!sim || delta_pct > 100U) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    if (!sim->battery_present) {
        return BH_PWR_ERR_UNAVAILABLE;
    }
    if (!sim->external_power || !sim->charging_enabled || sim->charger_fault != BH_CHARGER_FAULT_NONE) {
        return BH_PWR_ERR_BAD_STATE;
    }
    uint32_t cap = sim->charge_limit_pct > 0U ? sim->charge_limit_pct : 100U;
    uint32_t next = sim->soc_percent + delta_pct;
    if (next > cap) {
        next = cap;
    }
    sim->current_ua = (next >= cap) ? 0 : (int32_t)sim->max_charge_current_ua;
    return bh_sim_power_set_soc(sim, next);
}

bh_pwr_status_t bh_sim_power_set_external_power(bh_sim_power_state_t *sim, uint8_t connected, uint8_t charger_type) {
    if (!sim) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    uint8_t next_online = connected ? 1U : 0U;
    uint8_t changed = (sim->external_power != next_online);
    sim->external_power = next_online;
    sim->charger_type = next_online ? charger_type : (uint8_t)BH_CHARGER_TYPE_NONE;
    if (next_online && sim->charging_enabled && sim->charger_fault == BH_CHARGER_FAULT_NONE) {
        sim->current_ua = (sim->soc_percent >= sim->charge_limit_pct) ? 0 : (int32_t)sim->max_charge_current_ua;
    } else {
        sim->current_ua = sim->battery_present ? -450000 : 0;
    }
    if (changed) {
        sim_push_event(sim, BH_PWR_EVT_EXTERNAL_POWER_CHANGED, 1U, (int32_t)next_online, (int32_t)sim->charger_type);
        sim_push_event(sim, BH_PWR_EVT_CHARGING_STATE_CHANGED, 1U, (int32_t)next_online, (int32_t)sim->charging_enabled);
    }
    return BH_PWR_OK;
}

bh_pwr_status_t bh_sim_power_set_charger_fault(bh_sim_power_state_t *sim, uint8_t fault) {
    if (!sim || fault > BH_CHARGER_FAULT_HARDWARE) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    sim->charger_fault = fault;
    if (fault != BH_CHARGER_FAULT_NONE) {
        sim->charging_enabled = 0U;
        sim->current_ua = sim->battery_present ? -450000 : 0;
        sim_push_event(sim, BH_PWR_EVT_CHARGER_FAULT, 3U, (int32_t)fault, 0);
    }
    return BH_PWR_OK;
}

bh_pwr_status_t bh_sim_power_set_zone_temp(bh_sim_power_state_t *sim, bh_thermal_zone_id_t zone, int32_t temp_mc) {
    if (!sim || zone >= BH_THERMAL_MAX_ZONES) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    if (temp_mc < SIM_TEMP_MIN_VALID_MC || temp_mc > SIM_TEMP_MAX_VALID_MC) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    sim->sensor_disconnected[zone] = 0U;
    sim->zone_temp_mc[zone] = temp_mc;
    if (zone == BH_THERMAL_ZONE_BATTERY) {
        sim->bat_temp_sensor_disconnected = 0U;
    }
    return BH_PWR_OK;
}

bh_pwr_status_t bh_sim_power_set_zone_disconnected(bh_sim_power_state_t *sim, bh_thermal_zone_id_t zone, uint8_t disconnected) {
    if (!sim || zone >= BH_THERMAL_MAX_ZONES) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    sim->sensor_disconnected[zone] = disconnected ? 1U : 0U;
    if (zone == BH_THERMAL_ZONE_BATTERY) {
        sim->bat_temp_sensor_disconnected = disconnected ? 1U : 0U;
    }
    if (disconnected) {
        sim_push_event(sim, BH_PWR_EVT_SENSOR_UNAVAILABLE, 2U, (int32_t)zone, 0);
    }
    return BH_PWR_OK;
}

bh_pwr_status_t bh_sim_power_set_backend_failed(bh_sim_power_state_t *sim, uint8_t failed) {
    if (!sim) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    sim->backend_failed = failed ? 1U : 0U;
    return BH_PWR_OK;
}

bh_pwr_status_t bh_sim_power_set_suspend_supported(bh_sim_power_state_t *sim, uint8_t supported) {
    if (!sim) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    sim->suspend_supported = supported ? 1U : 0U;
    return BH_PWR_OK;
}

/* Backend ops implementation */
static bh_pwr_status_t sim_op_probe(void *ctx) {
    bh_sim_power_state_t *sim = (bh_sim_power_state_t *)ctx;
    if (!sim) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    if (sim->backend_failed) {
        return BH_PWR_ERR_FAULT;
    }
    return BH_PWR_OK;
}

static bh_pwr_status_t sim_op_get_caps(void *ctx, bh_power_capabilities_v1_t *out) {
    bh_sim_power_state_t *sim = (bh_sim_power_state_t *)ctx;
    if (!sim || !out) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    if (sim->backend_failed) {
        return BH_PWR_ERR_UNAVAILABLE;
    }
    out->abi_version = BH_POWER_ABI_VERSION;
    out->backend_caps = BH_BACKEND_CAP_BATTERY | BH_BACKEND_CAP_CHARGER |
                        BH_BACKEND_CAP_THERMAL | BH_BACKEND_CAP_CHARGING_CONTROL |
                        BH_BACKEND_CAP_SIMULATION;
    if (sim->suspend_supported) {
        out->backend_caps |= BH_BACKEND_CAP_SUSPEND;
    }
    out->data_source = BH_PWR_SRC_SIMULATED;
    out->physical_pmic_present = 0U;
    out->hardware_suspend_supported = 0U; /* Simulated only */
    out->hardware_charging_ctrl = 0U;     /* Simulated only */
    out->supported_profiles_mask = (1U << BH_PWR_PROFILE_PERFORMANCE) |
                                   (1U << BH_PWR_PROFILE_BALANCED) |
                                   (1U << BH_PWR_PROFILE_BATTERY_SAVER) |
                                   (1U << BH_PWR_PROFILE_ULTRA_SAVER) |
                                   (1U << BH_PWR_PROFILE_CHARGING) |
                                   (1U << BH_PWR_PROFILE_THERMAL_LIMITED) |
                                   (1U << BH_PWR_PROFILE_SUSPENDED);
    out->supported_wake_sources_mask = (1U << BH_WAKE_SRC_POWER_BUTTON) |
                                       (1U << BH_WAKE_SRC_RTC_TIMER) |
                                       (1U << BH_WAKE_SRC_CHARGER) |
                                       (1U << BH_WAKE_SRC_USER_INPUT);
    out->thermal_zone_count = BH_THERMAL_MAX_ZONES;
    return BH_PWR_OK;
}

static bh_pwr_status_t sim_op_get_battery(void *ctx, bh_battery_info_v1_t *out) {
    bh_sim_power_state_t *sim = (bh_sim_power_state_t *)ctx;
    if (!sim || !out) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    if (sim->backend_failed) {
        return BH_PWR_ERR_UNAVAILABLE;
    }
    memset(out, 0, sizeof(*out));
    out->data_source = BH_PWR_SRC_SIMULATED;
    out->timestamp_ns = bh_sim_power_now_ns(sim);
    out->external_power = sim->external_power;
    out->present = sim->battery_present;

    if (!sim->battery_present) {
        out->charge_state = BH_BAT_STATE_UNKNOWN;
        out->health = BH_BAT_HEALTH_UNKNOWN;
        out->soc_validity = BH_PWR_VAL_UNSUPPORTED;
        out->voltage_validity = BH_PWR_VAL_UNSUPPORTED;
        out->current_validity = BH_PWR_VAL_UNSUPPORTED;
        out->temp_validity = BH_PWR_VAL_UNSUPPORTED;
        out->capacity_validity = BH_PWR_VAL_UNSUPPORTED;
        out->cycle_validity = BH_PWR_VAL_UNSUPPORTED;
        out->time_est_validity = BH_PWR_VAL_UNSUPPORTED;
        return BH_PWR_OK;
    }

    if (sim->external_power && sim->charging_enabled && sim->charger_fault == BH_CHARGER_FAULT_NONE) {
        out->charge_state = (sim->soc_percent >= sim->charge_limit_pct)
                                ? (uint8_t)BH_BAT_STATE_FULL
                                : (uint8_t)BH_BAT_STATE_CHARGING;
    } else if (sim->external_power) {
        out->charge_state = (uint8_t)BH_BAT_STATE_NOT_CHARGING;
    } else {
        out->charge_state = (uint8_t)BH_BAT_STATE_DISCHARGING;
    }

    int32_t bat_temp = sim->zone_temp_mc[BH_THERMAL_ZONE_BATTERY];
    if (sim->bat_temp_sensor_disconnected) {
        out->health = BH_BAT_HEALTH_UNKNOWN;
        out->temp_validity = BH_PWR_VAL_UNKNOWN;
    } else {
        out->temp_validity = BH_PWR_VAL_AVAILABLE;
        out->temp_mc = bat_temp;
        if (bat_temp >= 60000) {
            out->health = BH_BAT_HEALTH_OVERHEAT;
        } else if (bat_temp <= 0) {
            out->health = BH_BAT_HEALTH_COLD;
        } else {
            out->health = BH_BAT_HEALTH_GOOD;
        }
    }

    out->soc_validity = BH_PWR_VAL_AVAILABLE;
    out->voltage_validity = BH_PWR_VAL_AVAILABLE;
    out->current_validity = BH_PWR_VAL_AVAILABLE;
    out->capacity_validity = BH_PWR_VAL_AVAILABLE;
    out->cycle_validity = BH_PWR_VAL_AVAILABLE;

    out->soc_percent = sim->soc_percent;
    out->soh_percent = sim->soh_percent;
    out->voltage_uv = sim->voltage_uv;
    out->current_ua = sim->current_ua;
    out->charge_now_uah = sim->charge_now_uah;
    out->charge_full_uah = sim->charge_full_uah;
    out->cycle_count = sim->cycle_count;

    if (sim->current_ua < 0) {
        uint32_t draw = (uint32_t)(-sim->current_ua);
        out->time_to_empty_sec = (uint32_t)(((uint64_t)sim->charge_now_uah * 3600ULL) / draw);
        out->time_est_validity = BH_PWR_VAL_AVAILABLE;
    } else if (sim->current_ua > 0 && sim->charge_full_uah > sim->charge_now_uah) {
        uint32_t rem = sim->charge_full_uah - sim->charge_now_uah;
        out->time_to_full_sec = (uint32_t)(((uint64_t)rem * 3600ULL) / (uint32_t)sim->current_ua);
        out->time_est_validity = BH_PWR_VAL_AVAILABLE;
    } else {
        out->time_est_validity = BH_PWR_VAL_UNKNOWN;
    }

    return BH_PWR_OK;
}

static bh_pwr_status_t sim_op_get_charger(void *ctx, bh_charger_info_v1_t *out) {
    bh_sim_power_state_t *sim = (bh_sim_power_state_t *)ctx;
    if (!sim || !out) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    if (sim->backend_failed) {
        return BH_PWR_ERR_UNAVAILABLE;
    }
    memset(out, 0, sizeof(*out));
    out->online = sim->external_power;
    out->charger_type = sim->charger_type;
    out->charging_enabled = (sim->external_power && sim->charging_enabled && sim->charger_fault == BH_CHARGER_FAULT_NONE) ? 1U : 0U;
    out->fault = sim->charger_fault;
    out->validity = BH_PWR_VAL_AVAILABLE;
    out->data_source = BH_PWR_SRC_SIMULATED;
    out->max_input_uv = sim->external_power ? 5000000U : 0U;
    out->max_input_ua = sim->external_power ? sim->max_charge_current_ua : 0U;
    out->charge_limit_pct = sim->charge_limit_pct;
    out->requested_current_ua = sim->max_charge_current_ua;
    out->timestamp_ns = bh_sim_power_now_ns(sim);
    return BH_PWR_OK;
}

static bh_pwr_status_t sim_op_get_temp(void *ctx, bh_thermal_zone_id_t zone, bh_thermal_zone_reading_v1_t *out) {
    bh_sim_power_state_t *sim = (bh_sim_power_state_t *)ctx;
    if (!sim || !out || zone >= BH_THERMAL_MAX_ZONES) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    if (sim->backend_failed) {
        return BH_PWR_ERR_UNAVAILABLE;
    }
    memset(out, 0, sizeof(*out));
    out->zone_id = (uint8_t)zone;
    out->data_source = BH_PWR_SRC_SIMULATED;
    if (sim->sensor_disconnected[zone]) {
        out->validity = BH_PWR_VAL_UNKNOWN;
        out->temp_mc = 0;
        return BH_PWR_OK;
    }
    out->validity = BH_PWR_VAL_AVAILABLE;
    out->temp_mc = sim->zone_temp_mc[zone];
    return BH_PWR_OK;
}

static bh_pwr_status_t sim_op_get_source(void *ctx, bh_power_source_info_t *out) {
    bh_sim_power_state_t *sim = (bh_sim_power_state_t *)ctx;
    if (!sim || !out) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    if (sim->backend_failed) {
        return BH_PWR_ERR_UNAVAILABLE;
    }
    out->external_power_online = sim->external_power;
    out->battery_present = sim->battery_present;
    out->validity = BH_PWR_VAL_AVAILABLE;
    out->data_source = BH_PWR_SRC_SIMULATED;
    out->timestamp_ns = bh_sim_power_now_ns(sim);
    return BH_PWR_OK;
}

static bh_pwr_status_t sim_op_get_event(void *ctx, bh_power_event_v1_t *out) {
    bh_sim_power_state_t *sim = (bh_sim_power_state_t *)ctx;
    if (!sim || !out) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    if (sim->eq_count == 0U) {
        return BH_PWR_ERR_NOT_FOUND;
    }
    *out = sim->event_queue[sim->eq_head];
    sim->eq_head = (sim->eq_head + 1U) % BH_SIM_POWER_EVENT_QUEUE_CAP;
    sim->eq_count--;
    return BH_PWR_OK;
}

static bh_pwr_status_t sim_op_req_policy(void *ctx, const bh_charging_policy_req_v1_t *req) {
    bh_sim_power_state_t *sim = (bh_sim_power_state_t *)ctx;
    if (!sim || !req) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    if (sim->backend_failed) {
        return BH_PWR_ERR_UNAVAILABLE;
    }
    if (req->charge_limit_pct < 50U || req->charge_limit_pct > 100U) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    if (sim->charger_fault != BH_CHARGER_FAULT_NONE && req->enable_charging) {
        return BH_PWR_ERR_REJECTED;
    }
    sim->charging_enabled = req->enable_charging ? 1U : 0U;
    sim->charge_limit_pct = req->charge_limit_pct;
    if (req->max_current_ua > 0U && req->max_current_ua <= 3000000U) {
        sim->max_charge_current_ua = req->max_current_ua;
    }
    sim_push_event(sim, BH_PWR_EVT_CHARGING_STATE_CHANGED, 1U, (int32_t)sim->charging_enabled, (int32_t)sim->charge_limit_pct);
    return BH_PWR_OK;
}

static bh_pwr_status_t sim_op_suspend(void *ctx, uint8_t target_state) {
    bh_sim_power_state_t *sim = (bh_sim_power_state_t *)ctx;
    (void)target_state;
    if (!sim) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    if (sim->backend_failed) {
        return BH_PWR_ERR_UNAVAILABLE;
    }
    if (!sim->suspend_supported) {
        return BH_PWR_ERR_UNSUPPORTED;
    }
    sim->suspended = 1U;
    return BH_PWR_OK;
}

static bh_pwr_status_t sim_op_resume(void *ctx, uint8_t wake_source) {
    bh_sim_power_state_t *sim = (bh_sim_power_state_t *)ctx;
    (void)wake_source;
    if (!sim) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    if (!sim->suspend_supported) {
        return BH_PWR_ERR_UNSUPPORTED;
    }
    sim->suspended = 0U;
    return BH_PWR_OK;
}

static const bh_power_backend_ops_t g_sim_ops = {
    .probe = sim_op_probe,
    .get_capabilities = sim_op_get_caps,
    .get_battery_info = sim_op_get_battery,
    .get_charger_info = sim_op_get_charger,
    .get_temperature = sim_op_get_temp,
    .get_power_source = sim_op_get_source,
    .get_event = sim_op_get_event,
    .request_power_policy = sim_op_req_policy,
    .suspend = sim_op_suspend,
    .resume = sim_op_resume
};

void bh_sim_power_bind_backend(bh_sim_power_state_t *sim, bh_power_backend_t *out_backend) {
    if (!out_backend) {
        return;
    }
    out_backend->name = "simulated-power";
    out_backend->family = BH_PMIC_FAMILY_SIMULATED;
    out_backend->ops = &g_sim_ops;
    out_backend->ctx = sim;
}
