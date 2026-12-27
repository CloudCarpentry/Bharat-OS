#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>

#include "sensor_hub.h"

static uint32_t g_deliveries = 0u;
static uint32_t g_last_sub = 0u;
static float g_last_val = 0.0f;
static bool g_last_valid = false;

static void on_reading(uint32_t sub_id, const bh_sensor_reading_t *r, void *ctx) {
    (void)ctx;
    g_deliveries++;
    g_last_sub = sub_id;
    g_last_val = r->value;
    g_last_valid = r->valid;
}

int main(void) {
    bh_sensor_hub_t hub;
    bh_sensor_hub_init(&hub);

    bh_sensor_caller_t admin = {
        .caller_id = 1u,
        .rights = BH_SENSOR_RIGHT_REGISTER | BH_SENSOR_RIGHT_CONFIGURE |
                  BH_SENSOR_RIGHT_PUBLISH | BH_SENSOR_RIGHT_SUBSCRIBE |
                  BH_SENSOR_RIGHT_FAULT_ADMIN
    };
    bh_sensor_caller_t reader = {
        .caller_id = 2u,
        .rights = BH_SENSOR_RIGHT_SUBSCRIBE
    };
    bh_sensor_caller_t unauth = { .caller_id = 0u, .rights = admin.rights };

    bh_sensor_config_t temp_cfg = {
        .sample_rate_hz = 10u,
        .staleness_timeout_ns = 100000000ULL,
        .min_valid = -40.0f,
        .max_valid = 125.0f,
        .check_bounds = true
    };

    /* 1. Fail closed on missing/zero identity and insufficient rights */
    assert(bh_sensor_hub_register(&hub, NULL, 10u, "temp", BH_SENSOR_BACKEND_I2C, BH_SENSOR_UNIT_CELSIUS, &temp_cfg) == BH_SENSOR_ERR_DENIED);
    assert(bh_sensor_hub_register(&hub, &unauth, 10u, "temp", BH_SENSOR_BACKEND_I2C, BH_SENSOR_UNIT_CELSIUS, &temp_cfg) == BH_SENSOR_ERR_DENIED);
    assert(bh_sensor_hub_register(&hub, &reader, 10u, "temp", BH_SENSOR_BACKEND_I2C, BH_SENSOR_UNIT_CELSIUS, &temp_cfg) == BH_SENSOR_ERR_DENIED);

    /* 2. Register sensor with unit/backend metadata; duplicate rejected */
    assert(bh_sensor_hub_register(&hub, &admin, 10u, "die_temp", BH_SENSOR_BACKEND_MODBUS, BH_SENSOR_UNIT_CELSIUS, &temp_cfg) == BH_SENSOR_OK);
    assert(bh_sensor_hub_register(&hub, &admin, 10u, "dup", BH_SENSOR_BACKEND_I2C, BH_SENSOR_UNIT_CELSIUS, &temp_cfg) == BH_SENSOR_ERR_EXISTS);
    assert(bh_sensor_hub_register(&hub, &admin, 11u, "bad_be", (bh_sensor_backend_t)99, BH_SENSOR_UNIT_NONE, &temp_cfg) == BH_SENSOR_ERR_UNSUPPORTED);

    /* 3. Calibration: raw -> 0.1 * raw - 10.0; reject NaN/Inf calibration */
    bh_sensor_calibration_t bad_cal = { .scale = NAN, .offset = 0.0f, .enabled = true };
    assert(bh_sensor_hub_set_calibration(&hub, &admin, 10u, &bad_cal) == BH_SENSOR_ERR_IMPLAUSIBLE);
    bh_sensor_calibration_t good_cal = { .scale = 0.1f, .offset = -10.0f, .enabled = true };
    assert(bh_sensor_hub_set_calibration(&hub, &reader, 10u, &good_cal) == BH_SENSOR_ERR_DENIED);
    assert(bh_sensor_hub_set_calibration(&hub, &admin, 10u, &good_cal) == BH_SENSOR_OK);

    /* 4. Subscriptions (exact + wildcard) */
    assert(bh_sensor_hub_subscribe(&hub, &reader, 10u, on_reading, NULL) == BH_SENSOR_OK);
    assert(bh_sensor_hub_subscribe(&hub, &admin, 0u, on_reading, NULL) == BH_SENSOR_OK);

    /* 5. Publish valid sample -> raw 350 => 25.0 C, delivered to both subscribers */
    bh_sensor_reading_t out;
    g_deliveries = 0u;
    assert(bh_sensor_hub_publish(&hub, &reader, 10u, 350.0f, 1000ULL, 2000ULL, &out) == BH_SENSOR_ERR_DENIED);
    assert(bh_sensor_hub_publish(&hub, &admin, 10u, 350.0f, 1000ULL, 2000ULL, &out) == BH_SENSOR_OK);
    assert(out.valid && fabsf(out.value - 25.0f) < 1e-4f && out.unit == BH_SENSOR_UNIT_CELSIUS);
    assert(g_deliveries == 2u && fabsf(g_last_val - 25.0f) < 1e-4f);

    /* 6. Freshness: future and stale timestamps rejected */
    assert(bh_sensor_hub_publish(&hub, &admin, 10u, 350.0f, 5000ULL, 2000ULL, &out) == BH_SENSOR_ERR_STALE);
    assert(out.fault == BH_SENSOR_FAULT_STALE);
    assert(bh_sensor_hub_publish(&hub, &admin, 10u, 350.0f, 0ULL, 200000000ULL, &out) == BH_SENSOR_ERR_STALE);

    /* 7. Plausibility: NaN, +Inf, and out-of-range calibrated value rejected */
    assert(bh_sensor_hub_publish(&hub, &admin, 10u, NAN, 2000ULL, 3000ULL, &out) == BH_SENSOR_ERR_IMPLAUSIBLE);
    assert(bh_sensor_hub_publish(&hub, &admin, 10u, INFINITY, 2000ULL, 3000ULL, &out) == BH_SENSOR_ERR_IMPLAUSIBLE);
    assert(bh_sensor_hub_publish(&hub, &admin, 10u, 2000.0f, 2000ULL, 3000ULL, &out) == BH_SENSOR_ERR_IMPLAUSIBLE); /* 190 C > 125 C */

    /* 8. Fault / disconnect reporting blocks publishing until cleared */
    assert(bh_sensor_hub_report_fault(&hub, &reader, 10u, BH_SENSOR_FAULT_DISCONNECTED, true) == BH_SENSOR_ERR_DENIED);
    assert(bh_sensor_hub_report_fault(&hub, &admin, 10u, BH_SENSOR_FAULT_DISCONNECTED, true) == BH_SENSOR_OK);
    assert(bh_sensor_hub_publish(&hub, &admin, 10u, 350.0f, 2000ULL, 3000ULL, &out) == BH_SENSOR_ERR_FAULT);
    assert(out.fault == BH_SENSOR_FAULT_DISCONNECTED);
    assert(bh_sensor_hub_report_fault(&hub, &admin, 10u, BH_SENSOR_FAULT_NONE, false) == BH_SENSOR_OK);

    /* 9. Bounded ring buffer wrap-around drops oldest and counts drops */
    assert(bh_sensor_hub_unsubscribe(&hub, &reader, 10u) == BH_SENSOR_OK);
    assert(bh_sensor_hub_unsubscribe(&hub, &admin, 0u) == BH_SENSOR_OK);
    bh_sensor_reading_t tmp;
    assert(bh_sensor_hub_pop_buffered(&hub, &tmp)); /* pop sample #1 (25.0 C) */
    for (uint32_t i = 0u; i < BH_SENSOR_HUB_RING_CAPACITY + 5u; i++) {
        assert(bh_sensor_hub_publish(&hub, &admin, 10u, (float)(300u + i), 1001ULL + i, 2000ULL + i, NULL) == BH_SENSOR_OK);
    }
    assert(hub.ring_count == BH_SENSOR_HUB_RING_CAPACITY);
    assert(hub.dropped_samples == 5u);
    assert(bh_sensor_hub_pop_buffered(&hub, &tmp));
    assert(fabsf(tmp.raw_value - 305.0f) < 1e-4f);

    /* Descriptor preserves unit, backend, and fault counter */
    const bh_sensor_descriptor_t *desc = bh_sensor_hub_get_descriptor(&hub, 10u);
    assert(desc != NULL && desc->backend == BH_SENSOR_BACKEND_MODBUS && desc->fault_count >= 7u);

    /* 10. A sample that is not newer than the last one is refused */
    const uint64_t ms = 1000000ULL;
    assert(bh_sensor_hub_publish(&hub, &admin, 10u, 350.0f, 20u * ms, 21u * ms, &out) == BH_SENSOR_OK);
    assert(bh_sensor_hub_publish(&hub, &admin, 10u, 350.0f, 20u * ms, 22u * ms, &out) == BH_SENSOR_ERR_REPLAYED);
    assert(bh_sensor_hub_publish(&hub, &admin, 10u, 350.0f, 19u * ms, 22u * ms, &out) == BH_SENSOR_ERR_REPLAYED);
    assert(!out.valid && out.fault == BH_SENSOR_FAULT_REPLAYED);

    /* 11. The right to publish is only for the publisher of this sensor */
    const bh_sensor_caller_t other = { .caller_id = 3u, .rights = BH_SENSOR_RIGHT_PUBLISH };
    assert(bh_sensor_hub_publish(&hub, &other, 10u, 350.0f, 30u * ms, 30u * ms, &out) == BH_SENSOR_ERR_DENIED);
    assert(bh_sensor_hub_set_publisher(&hub, &other, 10u, 3u) == BH_SENSOR_ERR_DENIED);
    assert(bh_sensor_hub_set_publisher(&hub, &admin, 10u, 3u) == BH_SENSOR_OK);
    assert(bh_sensor_hub_publish(&hub, &other, 10u, 350.0f, 30u * ms, 30u * ms, &out) == BH_SENSOR_OK);
    assert(bh_sensor_hub_publish(&hub, &admin, 10u, 350.0f, 31u * ms, 31u * ms, &out) == BH_SENSOR_ERR_DENIED);

    /* 12. A sensor that stops is noticed once, and samples that are refused do not count */
    assert(bh_sensor_hub_subscribe(&hub, &reader, 10u, on_reading, NULL) == BH_SENSOR_OK);
    g_deliveries = 0u;
    assert(bh_sensor_hub_check_silence(&hub, 130u * ms) == 0u);
    assert(bh_sensor_hub_publish(&hub, &other, 10u, NAN, 130u * ms, 130u * ms, &out) == BH_SENSOR_ERR_IMPLAUSIBLE);
    assert(bh_sensor_hub_check_silence(&hub, 131u * ms) == 1u);
    assert(g_deliveries == 1u && !g_last_valid && desc->last_fault == BH_SENSOR_FAULT_SILENT);
    assert(bh_sensor_hub_check_silence(&hub, 300u * ms) == 0u && g_deliveries == 1u);
    assert(bh_sensor_hub_publish(&hub, &other, 10u, 350.0f, 301u * ms, 301u * ms, &out) == BH_SENSOR_OK);
    assert(g_last_valid && bh_sensor_hub_check_silence(&hub, 402u * ms) == 1u);

    /* 13. So is one that never sent */
    assert(bh_sensor_hub_register(&hub, &admin, 12u, "never", BH_SENSOR_BACKEND_VIRTUAL, BH_SENSOR_UNIT_NONE, &temp_cfg) == BH_SENSOR_OK);
    assert(bh_sensor_hub_check_silence(&hub, 500u * ms) == 0u);
    assert(bh_sensor_hub_check_silence(&hub, 601u * ms) == 1u);

    printf("PASS: test_sensor_hub_universal\n");
    return 0;
}
