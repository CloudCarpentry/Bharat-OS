#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "bharat/stacks/modbus/energy_monitor.h"
#include "bharat/stacks/modbus/polling.h"
#include "energy_log.h"

typedef struct {
    bh_modbus_meter_sim_t sim;
    uint8_t resp[BH_MODBUS_TCP_MAX_ADU];
    size_t resp_len;
    size_t resp_pos;
    uint64_t clock_ns;
    uint64_t advance_on_recv_ns;
    bool drop_response;
    bool timeout_response;
    uint32_t invalidations;
} em_loopback_t;

static uint64_t em_now_ns(void *ctx) {
    return ((em_loopback_t *)ctx)->clock_ns;
}

static int em_send(void *ctx, const uint8_t *buf, size_t len) {
    em_loopback_t *lb = (em_loopback_t *)ctx;
    lb->resp_len = 0u;
    lb->resp_pos = 0u;
    if (lb->drop_response) {
        return 0;
    }
    bh_modbus_tcp_header_t hdr = {0};
    bh_modbus_pdu_t req = {0};
    assert(bh_modbus_tcp_decode(buf, len, &hdr, &req) == BH_MODBUS_OK);
    assert(req.fc == BH_MODBUS_FC_READ_INPUT_REGS);
    bh_modbus_pdu_t resp = {0};
    assert(bh_modbus_server_handle_pdu(&lb->sim.map, &req, &resp) == BH_MODBUS_OK);
    assert(bh_modbus_tcp_encode(hdr.transaction_id, hdr.unit_id, &resp,
                                lb->resp, sizeof(lb->resp), &lb->resp_len) == BH_MODBUS_OK);
    return 0;
}

static int em_recv(void *ctx, uint8_t *buf, size_t max_len, size_t *out_len, uint64_t deadline_ns) {
    em_loopback_t *lb = (em_loopback_t *)ctx;
    lb->clock_ns += lb->advance_on_recv_ns;
    if (lb->drop_response || lb->timeout_response || lb->clock_ns >= deadline_ns) {
        return -1;
    }
    const size_t remaining = lb->resp_len - lb->resp_pos;
    if (remaining > max_len) {
        return -1;
    }
    memcpy(buf, lb->resp + lb->resp_pos, remaining);
    lb->resp_pos = lb->resp_len;
    *out_len = remaining;
    return 0;
}

static void em_session_invalidate(void *ctx) {
    em_loopback_t *lb = (em_loopback_t *)ctx;
    lb->invalidations++;
    lb->resp_len = 0u;
    lb->resp_pos = 0u;
}

static bh_modbus_transport_t em_transport(em_loopback_t *lb) {
    bh_modbus_transport_t tr = {
        .send = em_send,
        .recv = em_recv,
        .now_ns = em_now_ns,
        .ctx = lb,
        .session_invalidate = em_session_invalidate,
    };
    return tr;
}

static void test_energy_monitor_valid_and_conversions(void) {
    em_loopback_t lb = {0};
    bh_modbus_meter_sim_init(&lb.sim, 2310u, 5000u, 4998u, 285);
    lb.clock_ns = 1000000000ULL;
    bh_modbus_transport_t tr = em_transport(&lb);

    bh_energy_monitor_t mon;
    bh_energy_monitor_config_t cfg = {
        .unit_id = 1u,
        .poll_interval_ns = 100000000ULL,
        .stale_timeout_ns = 0u,
        .timeout_ns = 1000000000ULL,
    };
    assert(bh_energy_monitor_init(NULL, &cfg, &tr) == BH_MODBUS_ERR_INVALID_ARG);
    assert(bh_energy_monitor_init(&mon, NULL, &tr) == BH_MODBUS_ERR_INVALID_ARG);
    assert(bh_energy_monitor_init(&mon, &cfg, NULL) == BH_MODBUS_ERR_INVALID_ARG);
    bh_energy_monitor_config_t bad_cfg = cfg;
    bad_cfg.timeout_ns = 0u;
    assert(bh_energy_monitor_init(&mon, &bad_cfg, &tr) == BH_MODBUS_ERR_INVALID_ARG);
    assert(bh_energy_monitor_init(&mon, &cfg, &tr) == BH_MODBUS_OK);
    assert(mon.config.stale_timeout_ns == 300000000ULL);

    bh_energy_sample_t sample = {0};
    assert(bh_energy_monitor_poll(&mon, &sample) == BH_MODBUS_OK);
    assert(sample.valid && !sample.stale);
    assert(sample.sequence == 1u);
    assert(sample.timestamp_ns == 1000000000ULL);
    assert(sample.voltage_dv == 2310u && sample.current_ma == 5000u);
    assert(sample.active_power_w == 1131u && sample.apparent_power_va == 1155u);
    assert(sample.power_factor_centi == 98u && sample.frequency_chz == 4998u);
    assert(sample.temperature_dc == 285 && sample.status == 1u);
    assert(sample.quality == BH_ENERGY_QUALITY_VALID);
    assert(bh_energy_voltage_mv(sample.voltage_dv) == 231000u);
    assert(bh_energy_current_ua(sample.current_ma) == 5000000u);
    assert(bh_energy_frequency_mhz(sample.frequency_chz) == 49980u);
    assert(bh_energy_temperature_mc(sample.temperature_dc) == 28500);
    assert(bh_energy_pf_milli(sample.power_factor_centi) == 980u);
    assert(mon.successful_polls == 1u && mon.failed_polls == 0u);
    assert(mon.connection_errors == 0u && mon.validation_failures == 0u);

    /* Signed temperature decodes correctly from the meter register. */
    bh_modbus_meter_sim_init(&lb.sim, 2300u, 1000u, 5000u, -125);
    assert(bh_energy_monitor_poll(&mon, &sample) == BH_MODBUS_OK);
    assert(sample.valid && sample.temperature_dc == -125);
    assert(bh_energy_temperature_mc(sample.temperature_dc) == -12500);
    assert(sample.sequence == 2u);

    /* Last known sample freshness and stale detection. */
    assert(!bh_energy_monitor_is_stale(&mon, 1000000000ULL));
    assert(bh_energy_monitor_is_stale(&mon, 1000000000ULL + 300000000ULL));
    bh_energy_sample_t last = {0};
    assert(bh_energy_monitor_last_sample(&mon, 1000000000ULL + 300000000ULL, &last));
    assert(last.stale && !last.valid);
    assert((last.quality & BH_ENERGY_QUALITY_STALE) != 0u);
    assert((last.quality & BH_ENERGY_QUALITY_VALID) == 0u);
}

static void test_energy_monitor_bounds_and_status_quality(void) {
    em_loopback_t lb = {0};
    bh_modbus_meter_sim_init(&lb.sim, 2310u, 5000u, 4998u, 285);
    lb.clock_ns = 1000000ULL;
    bh_modbus_transport_t tr = em_transport(&lb);
    bh_energy_monitor_t mon;
    bh_energy_monitor_config_t cfg = {
        .unit_id = 1u,
        .poll_interval_ns = 1000000ULL,
        .stale_timeout_ns = 5000000ULL,
        .timeout_ns = 1000000ULL,
    };
    assert(bh_energy_monitor_init(&mon, &cfg, &tr) == BH_MODBUS_OK);

    /* Out-of-range voltage/current/frequency/temperature/power factor. */
    lb.sim.input_regs[BH_MODBUS_METER_REG_VOLTAGE_DV] = 6001u;
    lb.sim.input_regs[BH_MODBUS_METER_REG_CURRENT_MA] = 65001u;
    lb.sim.input_regs[BH_MODBUS_METER_REG_FREQ_CHZ] = 3999u;
    lb.sim.input_regs[BH_MODBUS_METER_REG_TEMP_DC] = bh_modbus_encode_temp_dc(-401);
    lb.sim.input_regs[BH_MODBUS_METER_REG_PF_CENTI] = 101u;
    lb.sim.input_regs[BH_MODBUS_METER_REG_STATUS] = 0u; /* mains lost + alarm bits clear */
    lb.sim.input_regs[BH_MODBUS_METER_REG_CALC_FLAGS] = BH_MODBUS_METER_CALC_P_SATURATED;
    bh_energy_sample_t sample = {0};
    assert(bh_energy_monitor_poll(&mon, &sample) == BH_MODBUS_OK);
    assert(!sample.valid && !sample.stale);
    assert((sample.quality & BH_ENERGY_QUALITY_VALID) == 0u);
    assert((sample.quality & BH_ENERGY_QUALITY_VOLTAGE_OUT_OF_RANGE) != 0u);
    assert((sample.quality & BH_ENERGY_QUALITY_CURRENT_OUT_OF_RANGE) != 0u);
    assert((sample.quality & BH_ENERGY_QUALITY_FREQ_OUT_OF_RANGE) != 0u);
    assert((sample.quality & BH_ENERGY_QUALITY_TEMP_OUT_OF_RANGE) != 0u);
    assert((sample.quality & BH_ENERGY_QUALITY_PF_OUT_OF_RANGE) != 0u);
    assert((sample.quality & BH_ENERGY_QUALITY_SATURATED) != 0u);
    assert((sample.quality & BH_ENERGY_QUALITY_MAINS_LOST) != 0u);
    assert(mon.successful_polls == 0u && mon.failed_polls == 1u);
    assert(mon.validation_failures == 1u && mon.connection_errors == 0u);

    /* Status alarm bits are quality warnings; in-range sample stays valid. */
    bh_modbus_meter_sim_init(&lb.sim, 2310u, 5000u, 4998u, 285);
    lb.sim.input_regs[BH_MODBUS_METER_REG_STATUS] =
        BH_MODBUS_METER_STATUS_MAINS_OK | BH_MODBUS_METER_STATUS_OVERTEMP;
    assert(bh_energy_monitor_poll(&mon, &sample) == BH_MODBUS_OK);
    assert(sample.valid);
    assert((sample.quality & BH_ENERGY_QUALITY_STATUS_ALARM) != 0u);
    assert((sample.quality & BH_ENERGY_QUALITY_VALID) != 0u);
    assert(mon.successful_polls == 1u);
}

static void test_energy_monitor_failures_and_stale(void) {
    em_loopback_t lb = {0};
    bh_modbus_meter_sim_init(&lb.sim, 2310u, 5000u, 4998u, 285);
    lb.clock_ns = 1000000ULL;
    bh_modbus_transport_t tr = em_transport(&lb);
    bh_energy_monitor_t mon;
    bh_energy_monitor_config_t cfg = {
        .unit_id = 1u,
        .poll_interval_ns = 1000000ULL,
        .stale_timeout_ns = 5000000ULL,
        .timeout_ns = 1000000ULL,
    };
    assert(bh_energy_monitor_init(&mon, &cfg, &tr) == BH_MODBUS_OK);
    bh_energy_sample_t sample = {0};

    /* Transport error before any valid sample: no last sample exists. */
    lb.drop_response = true;
    assert(bh_energy_monitor_poll(&mon, &sample) == BH_MODBUS_ERR_TRANSPORT);
    assert(!sample.valid);
    assert(mon.failed_polls == 1u && mon.connection_errors == 1u);
    assert(!bh_energy_monitor_last_sample(&mon, lb.clock_ns, &sample));

    /* Recover and produce a valid sample, then fail after the stale timeout. */
    lb.drop_response = false;
    assert(bh_energy_monitor_poll(&mon, &sample) == BH_MODBUS_OK);
    assert(sample.valid && mon.successful_polls == 1u);
    const uint64_t last_ts = sample.timestamp_ns;
    lb.clock_ns = last_ts + 6000000ULL;
    lb.drop_response = true;
    assert(bh_energy_monitor_poll(&mon, &sample) == BH_MODBUS_ERR_TRANSPORT);
    assert(!sample.valid && sample.stale);
    assert((sample.quality & BH_ENERGY_QUALITY_STALE) != 0u);
    assert(mon.failed_polls == 2u && mon.connection_errors == 2u);

    /* Timeout path counts as a connection error. */
    lb.drop_response = false;
    lb.timeout_response = true;
    lb.advance_on_recv_ns = cfg.timeout_ns * 2u;
    assert(bh_energy_monitor_poll(&mon, &sample) == BH_MODBUS_ERR_TIMEOUT);
    assert(mon.connection_errors == 3u && mon.failed_polls == 3u);
    lb.timeout_response = false;
    lb.advance_on_recv_ns = 0u;
    assert(bh_energy_monitor_poll(&mon, &sample) == BH_MODBUS_OK);
    assert(sample.valid && mon.successful_polls == 2u);
}

static void test_energy_monitor_stale_overflow_and_clock_regression(void) {
    em_loopback_t lb = {0};
    bh_modbus_meter_sim_init(&lb.sim, 2310u, 5000u, 4998u, 285);
    lb.clock_ns = 5000000ULL;
    bh_modbus_transport_t tr = em_transport(&lb);

    /* Saturating stale timeout: 3 x poll interval never wraps. */
    bh_energy_monitor_t mon;
    bh_energy_monitor_config_t cfg = {
        .unit_id = 1u,
        .poll_interval_ns = UINT64_MAX / 2u,
        .stale_timeout_ns = 0u,
        .timeout_ns = 1000000ULL,
    };
    assert(bh_energy_monitor_init(&mon, &cfg, &tr) == BH_MODBUS_OK);
    assert(mon.config.stale_timeout_ns == UINT64_MAX);
    assert(mon.transport == BH_ENERGY_TRANSPORT_TCP);
    bh_energy_sample_t sample = {0};
    assert(bh_energy_monitor_poll(&mon, &sample) == BH_MODBUS_OK && sample.valid);

    /* Backward monotonic clock is reported and does not mark the sample
     * falsely stale (elapsed clamps to zero). */
    lb.clock_ns = 1000ULL;
    assert(bh_energy_monitor_poll(&mon, &sample) == BH_MODBUS_OK && sample.valid);
    assert(mon.clock_errors == 1u);
    assert(!bh_energy_monitor_is_stale(&mon, 500ULL));
}

static void test_polling_deadlines_health_gating_and_recovery(void) {
    em_loopback_t lb = {0};
    bh_modbus_meter_sim_init(&lb.sim, 2310u, 5000u, 4998u, 285);
    lb.clock_ns = 100u;
    bh_modbus_transport_t tr = em_transport(&lb);
    bh_energy_monitor_t mon;
    bh_energy_monitor_config_t cfg = {
        .unit_id = 1u,
        .poll_interval_ns = 10u,
        .stale_timeout_ns = 100u,
        .timeout_ns = 1u,
        .failure_threshold = 1u,
        .offline_threshold = 2u,
        .recovery_threshold = 2u,
        .recovery_interval_ns = 30u,
    };
    assert(bh_energy_monitor_init(&mon, &cfg, &tr) == BH_MODBUS_OK);

    bh_energy_polling_t polling;
    assert(!bh_energy_polling_init(&polling, 0u, lb.clock_ns));
    assert(bh_energy_polling_init(&polling, cfg.poll_interval_ns, lb.clock_ns));
    assert(bh_energy_polling_next_deadline(&polling) == 110u);
    bh_energy_sample_t sample = {0};
    bh_modbus_status_t poll_status = BH_MODBUS_OK;

    assert(bh_energy_polling_step(&polling, &mon, 109u, &sample, &poll_status) ==
           BH_ENERGY_POLL_STEP_WAIT);
    lb.clock_ns = 110u;
    assert(bh_energy_polling_step(&polling, &mon, lb.clock_ns, &sample, &poll_status) ==
           BH_ENERGY_POLL_STEP_COMPLETED);
    assert(poll_status == BH_MODBUS_OK && sample.valid);
    assert(bh_energy_monitor_health_state(&mon) == BH_ENERGY_HEALTH_HEALTHY);

    lb.drop_response = true;
    lb.clock_ns = 120u;
    assert(bh_energy_polling_step(&polling, &mon, lb.clock_ns, &sample, &poll_status) ==
           BH_ENERGY_POLL_STEP_COMPLETED);
    assert(poll_status != BH_MODBUS_OK);
    assert(bh_energy_monitor_health_state(&mon) == BH_ENERGY_HEALTH_DEGRADED);
    lb.clock_ns = 130u;
    assert(bh_energy_polling_step(&polling, &mon, lb.clock_ns, &sample, &poll_status) ==
           BH_ENERGY_POLL_STEP_COMPLETED);
    assert(bh_energy_monitor_health_state(&mon) == BH_ENERGY_HEALTH_OFFLINE);
    assert(mon.health.next_recovery_ns == 160u);

    const uint64_t attempts_offline = mon.poll_attempts;
    lb.clock_ns = 140u;
    assert(bh_energy_polling_step(&polling, &mon, lb.clock_ns, &sample, &poll_status) ==
           BH_ENERGY_POLL_STEP_RECOVERY_WAIT);
    assert(bh_energy_polling_next_deadline(&polling) == 160u);
    assert(mon.poll_attempts == attempts_offline);
    assert(bh_energy_polling_step(&polling, &mon, 150u, &sample, &poll_status) ==
           BH_ENERGY_POLL_STEP_WAIT);
    assert(mon.poll_attempts == attempts_offline);

    lb.clock_ns = 160u;
    assert(bh_energy_polling_step(&polling, &mon, lb.clock_ns, &sample, &poll_status) ==
           BH_ENERGY_POLL_STEP_COMPLETED);
    assert(bh_energy_monitor_health_state(&mon) == BH_ENERGY_HEALTH_OFFLINE);
    assert(mon.health.next_recovery_ns == 190u);
    assert(bh_energy_polling_step(&polling, &mon, 170u, &sample, &poll_status) ==
           BH_ENERGY_POLL_STEP_RECOVERY_WAIT);
    lb.drop_response = false;

    lb.clock_ns = 190u;
    assert(bh_energy_polling_step(&polling, &mon, lb.clock_ns, &sample, &poll_status) ==
           BH_ENERGY_POLL_STEP_COMPLETED);
    assert(poll_status == BH_MODBUS_OK && sample.valid);
    assert(bh_energy_monitor_health_state(&mon) == BH_ENERGY_HEALTH_RECOVERING);
    lb.clock_ns = 200u;
    assert(bh_energy_polling_step(&polling, &mon, lb.clock_ns, &sample, &poll_status) ==
           BH_ENERGY_POLL_STEP_COMPLETED);
    assert(bh_energy_monitor_health_state(&mon) == BH_ENERGY_HEALTH_HEALTHY);
    assert(mon.health.recovery_events == 1u);

    /* A delayed caller polls once, accounts skipped periods, and never catches up. */
    const uint64_t attempts_before_delay = mon.poll_attempts;
    lb.clock_ns = 255u;
    assert(bh_energy_polling_step(&polling, &mon, lb.clock_ns, &sample, &poll_status) ==
           BH_ENERGY_POLL_STEP_COMPLETED);
    assert(mon.poll_attempts == attempts_before_delay + 1u);
    assert(mon.missed_poll_intervals == 4u);
    assert(bh_energy_polling_next_deadline(&polling) == 260u);
    assert(bh_energy_polling_step(&polling, &mon, 256u, &sample, &poll_status) ==
           BH_ENERGY_POLL_STEP_WAIT);
    assert(mon.poll_attempts == attempts_before_delay + 1u);
    lb.clock_ns = 260u;
    assert(bh_energy_polling_step(&polling, &mon, lb.clock_ns, &sample, &poll_status) ==
           BH_ENERGY_POLL_STEP_COMPLETED);
    assert(mon.poll_attempts == attempts_before_delay + 2u);

    /* Clock regression rebases the next deadline rather than wrapping or polling early. */
    lb.clock_ns = 240u;
    assert(bh_energy_polling_step(&polling, &mon, lb.clock_ns, &sample, &poll_status) ==
           BH_ENERGY_POLL_STEP_CLOCK_RESET);
    assert(polling.clock_regressions == 1u);
    assert(bh_energy_polling_next_deadline(&polling) == 250u);
    assert(bh_energy_polling_step(&polling, &mon, 249u, &sample, &poll_status) ==
           BH_ENERGY_POLL_STEP_WAIT);
    lb.clock_ns = 250u;
    assert(bh_energy_polling_step(&polling, &mon, lb.clock_ns, &sample, &poll_status) ==
           BH_ENERGY_POLL_STEP_COMPLETED);
}

static void test_polling_overflow_counters_and_history_quality(void) {
    em_loopback_t lb = {0};
    bh_modbus_meter_sim_init(&lb.sim, 2310u, 5000u, 4998u, 285);
    lb.clock_ns = UINT64_MAX - 100u;
    bh_modbus_transport_t tr = em_transport(&lb);
    bh_energy_monitor_t mon;
    bh_energy_monitor_config_t cfg = {
        .unit_id = 1u,
        .poll_interval_ns = 10u,
        .stale_timeout_ns = UINT64_MAX,
        .timeout_ns = 1u,
    };
    assert(bh_energy_monitor_init(&mon, &cfg, &tr) == BH_MODBUS_OK);

    bh_energy_polling_t polling;
    assert(bh_energy_polling_init(&polling, 10u, UINT64_MAX - 5u));
    assert(bh_energy_polling_next_deadline(&polling) == UINT64_MAX);
    bh_energy_sample_t sample = {0};
    bh_modbus_status_t poll_status = BH_MODBUS_OK;
    lb.clock_ns = UINT64_MAX - 1u;
    assert(bh_energy_polling_step(&polling, &mon, UINT64_MAX - 1u, &sample, &poll_status) ==
           BH_ENERGY_POLL_STEP_WAIT);
    assert(bh_energy_polling_step(&polling, &mon, UINT64_MAX, &sample, &poll_status) ==
           BH_ENERGY_POLL_STEP_COMPLETED);
    assert(polling.exhausted);
    assert(bh_energy_polling_step(&polling, &mon, UINT64_MAX, &sample, &poll_status) ==
           BH_ENERGY_POLL_STEP_ERROR);
    assert(bh_energy_polling_init(&polling, UINT64_MAX, 1u));
    assert(bh_energy_polling_next_deadline(&polling) == UINT64_MAX);

    bh_device_health_t health;
    const bh_device_health_config_t health_cfg = {
        .failure_threshold = 1u,
        .offline_threshold = 1u,
        .recovery_threshold = 1u,
        .recovery_interval_ns = 10u,
    };
    bh_device_health_init(&health, &health_cfg, UINT64_MAX - 5u);
    health.state = BH_DEVICE_HEALTH_STATE_DEGRADED;
    bh_device_health_record_failure(&health, UINT64_MAX - 5u,
                                    BH_DEVICE_HEALTH_REASON_TIMEOUT,
                                    false, false, true);
    assert(health.next_recovery_ns == UINT64_MAX);
    health.poll_attempts = UINT64_MAX;
    health.timeout_events = UINT64_MAX;
    health.state_transitions = UINT64_MAX;
    bh_device_health_observe(&health, false, BH_DEVICE_HEALTH_REASON_TIMEOUT,
                             false, false, true, UINT64_MAX);
    assert(health.poll_attempts == UINT64_MAX);
    assert(health.timeout_events == UINT64_MAX);
    assert(health.state_transitions == UINT64_MAX);

    bh_energy_log_t history;
    bh_energy_log_init(&history);
    assert(sample.valid && bh_energy_log_append(&history, &sample));
    bh_energy_sample_t rejected = sample;
    rejected.valid = false;
    assert(!bh_energy_log_append(&history, &rejected));
    rejected = sample;
    rejected.stale = true;
    assert(!bh_energy_log_append(&history, &rejected));
    rejected = sample;
    rejected.quality &= ~BH_ENERGY_QUALITY_VALID;
    assert(!bh_energy_log_append(&history, &rejected));

    const uint32_t capacity = bh_energy_log_capacity(&history);
    for (uint32_t i = 1u; i < capacity + 3u; ++i) {
        sample.sequence = i + 1u;
        assert(bh_energy_log_append(&history, &sample));
    }
    assert(bh_energy_log_count(&history) == capacity);
    assert(history.appended == (uint64_t)capacity + 3u);
    assert(history.dropped == 3u);
    assert(bh_energy_log_get(&history, capacity - 1u, &rejected));
    assert(rejected.sequence == (uint64_t)capacity + 3u);

    history.appended = UINT64_MAX;
    history.dropped = UINT64_MAX;
    assert(bh_energy_log_append(&history, &sample));
    assert(history.appended == UINT64_MAX && history.dropped == UINT64_MAX);
}

static void test_energy_polling_long_deterministic_run(void) {
    em_loopback_t lb = {0};
    bh_modbus_meter_sim_init(&lb.sim, 2310u, 5000u, 4998u, 285);
    lb.clock_ns = 100u;
    bh_modbus_transport_t tr = em_transport(&lb);
    bh_energy_monitor_t mon;
    bh_energy_monitor_config_t cfg = {
        .unit_id = 1u,
        .poll_interval_ns = 10u,
        .stale_timeout_ns = 100u,
        .timeout_ns = 1u,
        .failure_threshold = 2u,
        .offline_threshold = 5u,
        .recovery_threshold = 2u,
        .recovery_interval_ns = 30u,
    };
    assert(bh_energy_monitor_init(&mon, &cfg, &tr) == BH_MODBUS_OK);
    bh_energy_polling_t polling;
    assert(bh_energy_polling_init(&polling, cfg.poll_interval_ns, lb.clock_ns));
    bh_energy_sample_t sample = {0};
    bh_modbus_status_t poll_status = BH_MODBUS_OK;
    uint64_t completed = 0u;

    for (uint64_t i = 1u; i <= 1000u; ++i) {
        uint64_t now = bh_energy_polling_next_deadline(&polling);
        if (i % 137u == 0u) now += 60u;
        lb.clock_ns = now;
        const uint64_t before = mon.poll_attempts;
        const bh_energy_poll_step_result_t step =
            bh_energy_polling_step(&polling, &mon, now, &sample, &poll_status);
        if (step == BH_ENERGY_POLL_STEP_RECOVERY_WAIT) {
            assert(mon.poll_attempts == before);
            continue;
        }
        assert(step == BH_ENERGY_POLL_STEP_COMPLETED);
        assert(mon.poll_attempts == before + 1u);
        completed++;
    }
    assert(completed == 1000u);
    assert(mon.successful_polls == 1000u);
    assert(mon.missed_poll_intervals >= 4u * 7u);
}

int main(void) {
    test_energy_monitor_valid_and_conversions();
    test_energy_monitor_bounds_and_status_quality();
    test_energy_monitor_failures_and_stale();
    test_energy_monitor_stale_overflow_and_clock_regression();
    test_polling_deadlines_health_gating_and_recovery();
    test_polling_overflow_counters_and_history_quality();
    test_energy_polling_long_deterministic_run();
    printf("PASS: test_energy_monitor (poll scheduling, health gating, recovery, overflow, history, 1000-step run)\n");
    return 0;
}
