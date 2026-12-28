#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "bharat/stacks/modbus/energy_monitor.h"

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

int main(void) {
    test_energy_monitor_valid_and_conversions();
    test_energy_monitor_bounds_and_status_quality();
    test_energy_monitor_failures_and_stale();
    test_energy_monitor_stale_overflow_and_clock_regression();
    printf("PASS: test_energy_monitor (conversion, signed temp, overflow, bounds, stale, clock regression, counters)\n");
    return 0;
}
