#ifndef BHARAT_SIM_POWER_BACKEND_H
#define BHARAT_SIM_POWER_BACKEND_H

/*
 * Deterministic Power, Battery, Charger, and Thermal Simulator (BH-MOB-040)
 *
 * Uses an injectable monotonic clock, bounded FIFO event queue, and explicit
 * BH_PWR_SRC_SIMULATED provenance on all measurements.
 */

#include "power_backend.h"

#define BH_SIM_POWER_EVENT_QUEUE_CAP 32U

typedef uint64_t (*bh_sim_clock_now_ns_fn)(void *ctx);

typedef struct bh_sim_power_state {
    bh_sim_clock_now_ns_fn clock_fn;
    void *clock_ctx;
    uint64_t internal_now_ns;

    uint8_t backend_failed;
    uint8_t suspend_supported;
    uint8_t suspended;
    uint8_t battery_present;

    uint8_t external_power;
    uint8_t charging_enabled;
    uint8_t charger_type;
    uint8_t charger_fault;

    uint32_t soc_percent;
    uint32_t soh_percent;
    int32_t  voltage_uv;
    int32_t  current_ua;
    uint32_t charge_now_uah;
    uint32_t charge_full_uah;
    uint32_t cycle_count;
    uint32_t charge_limit_pct;
    uint32_t max_charge_current_ua;

    uint8_t  sensor_disconnected[BH_THERMAL_MAX_ZONES];
    int32_t  zone_temp_mc[BH_THERMAL_MAX_ZONES];
    uint8_t  bat_temp_sensor_disconnected;

    uint32_t low_threshold_pct;
    uint32_t critical_threshold_pct;
    uint8_t  low_emitted;
    uint8_t  critical_emitted;

    bh_power_event_v1_t event_queue[BH_SIM_POWER_EVENT_QUEUE_CAP];
    uint32_t eq_head;
    uint32_t eq_tail;
    uint32_t eq_count;
    uint32_t next_event_seq;
} bh_sim_power_state_t;

void bh_sim_power_init(bh_sim_power_state_t *sim,
                       bh_sim_clock_now_ns_fn clock_fn,
                       void *clock_ctx);

void bh_sim_power_advance_ns(bh_sim_power_state_t *sim, uint64_t delta_ns);
uint64_t bh_sim_power_now_ns(const bh_sim_power_state_t *sim);

/* Deterministic scenario injection helpers (for host tests & privileged CLI) */
bh_pwr_status_t bh_sim_power_set_battery_present(bh_sim_power_state_t *sim, uint8_t present);
bh_pwr_status_t bh_sim_power_set_soc(bh_sim_power_state_t *sim, uint32_t soc_pct);
bh_pwr_status_t bh_sim_power_step_discharge(bh_sim_power_state_t *sim, uint32_t delta_pct);
bh_pwr_status_t bh_sim_power_step_charge(bh_sim_power_state_t *sim, uint32_t delta_pct);
bh_pwr_status_t bh_sim_power_set_external_power(bh_sim_power_state_t *sim, uint8_t connected, uint8_t charger_type);
bh_pwr_status_t bh_sim_power_set_charger_fault(bh_sim_power_state_t *sim, uint8_t fault);
bh_pwr_status_t bh_sim_power_set_zone_temp(bh_sim_power_state_t *sim, bh_thermal_zone_id_t zone, int32_t temp_mc);
bh_pwr_status_t bh_sim_power_set_zone_disconnected(bh_sim_power_state_t *sim, bh_thermal_zone_id_t zone, uint8_t disconnected);
bh_pwr_status_t bh_sim_power_set_backend_failed(bh_sim_power_state_t *sim, uint8_t failed);
bh_pwr_status_t bh_sim_power_set_suspend_supported(bh_sim_power_state_t *sim, uint8_t supported);

void bh_sim_power_bind_backend(bh_sim_power_state_t *sim, bh_power_backend_t *out_backend);

#endif /* BHARAT_SIM_POWER_BACKEND_H */
