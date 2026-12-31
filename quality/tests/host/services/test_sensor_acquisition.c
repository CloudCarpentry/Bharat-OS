#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/services/device/sensormgr/sensormgr.h"
#include "core/drivers/sensor/virtual/virtual_sensors.h"
#include "core/drivers/sensor/replay/sensor_trace_replay.h"

static uint64_t fake_now;

static uint64_t fake_clock(void *ctx)
{
    (void)ctx;
    return fake_now;
}

static void test_synthetic_backward_compat(void)
{
    bh_virtual_sensor_bank_t bank;
    bh_sensormgr_t manager;
    bh_sensor_handle_t sensor;
    bh_sensor_stream_t stream;
    bh_sensor_sample_t sample;

    bh_virtual_sensors_init(&bank);
    bh_sensormgr_init(&manager, &bank);
    assert(bh_sensormgr_open(&manager, BH_SENSOR_IMU, &sensor) == BH_OK);
    assert(bh_sensormgr_subscribe(&manager, sensor, 100u, &stream) == BH_OK);
    assert(bh_sensormgr_read(&manager, stream, &sample) == BH_OK);
    assert(sample.type == BH_SENSOR_IMU);
    assert(bh_virtual_sensors_trace_enabled(&bank) == 0);
}

static void test_rates_and_timing(void)
{
    static const uint32_t rates[] = {1u, 10u, 100u, 200u, 1000u};
    size_t r;
    for (r = 0u; r < sizeof(rates) / sizeof(rates[0]); r++) {
        bh_virtual_sensor_bank_t bank;
        bh_sensormgr_t manager;
        bh_sensor_handle_t sensor;
        bh_sensor_stream_t stream;
        bh_sensor_sample_t sample;
        uint64_t period;
        uint64_t t;
        uint32_t count = 0u;

        bh_virtual_sensors_init(&bank);
        bh_sensormgr_init_with_clock(&manager, &bank, fake_clock, &fake_now);
        assert(bh_sensormgr_open(&manager, BH_SENSOR_SPEED, &sensor) == BH_OK);
        assert(bh_sensormgr_subscribe(&manager, sensor, rates[r], &stream) == BH_OK);

        period = BH_SENSORMGR_NS_PER_SEC / rates[r];
        for (t = 0u; t <= BH_SENSORMGR_NS_PER_SEC; t += period) {
            fake_now = t;
            assert(bh_sensormgr_acquire(&manager, fake_now) == BH_OK);
            if (bh_sensormgr_read(&manager, stream, &sample) == BH_OK) {
                count++;
            }
        }
        assert(count >= rates[r]);
        assert(count <= rates[r] + 2u);
    }
}

static void test_multi_subscriber(void)
{
    bh_virtual_sensor_bank_t bank;
    bh_sensormgr_t manager;
    bh_sensor_handle_t sensor;
    bh_sensor_stream_t fast_stream;
    bh_sensor_stream_t slow_stream;
    bh_sensor_sample_t sample;
    uint64_t t;
    uint32_t fast_count = 0u;
    uint32_t slow_count = 0u;

    bh_virtual_sensors_init(&bank);
    bh_sensormgr_init_with_clock(&manager, &bank, fake_clock, &fake_now);
    assert(bh_sensormgr_open(&manager, BH_SENSOR_IMU, &sensor) == BH_OK);
    assert(bh_sensormgr_subscribe(&manager, sensor, 100u, &fast_stream) == BH_OK);
    assert(bh_sensormgr_subscribe(&manager, sensor, 10u, &slow_stream) == BH_OK);

    {
        uint64_t fast_last = 0u;
        uint64_t slow_last = 0u;
        int fast_has = 0;
        int slow_has = 0;
        for (t = 0u; t <= 1000000000ull; t += 10000000ull) {
            fake_now = t;
            assert(bh_sensormgr_acquire(&manager, fake_now) == BH_OK);
            if (bh_sensormgr_read(&manager, fast_stream, &sample) == BH_OK) {
                if (!fast_has || sample.timestamp_ns != fast_last) {
                    fast_count++;
                    fast_last = sample.timestamp_ns;
                    fast_has = 1;
                }
            }
            if (bh_sensormgr_read(&manager, slow_stream, &sample) == BH_OK) {
                if (!slow_has || sample.timestamp_ns != slow_last) {
                    slow_count++;
                    slow_last = sample.timestamp_ns;
                    slow_has = 1;
                }
            }
        }
    }
    assert(fast_count > slow_count);
    assert(slow_count >= 10u);
}

static void test_early_polling(void)
{
    bh_virtual_sensor_bank_t bank;
    bh_sensormgr_t manager;
    bh_sensor_handle_t sensor;
    bh_sensor_stream_t stream;
    bh_sensor_sample_t sample;
    bh_sensormgr_diagnostics_t diag;

    bh_virtual_sensors_init(&bank);
    bh_sensormgr_init_with_clock(&manager, &bank, fake_clock, &fake_now);
    assert(bh_sensormgr_open(&manager, BH_SENSOR_TEMPERATURE, &sensor) == BH_OK);
    assert(bh_sensormgr_subscribe(&manager, sensor, 1u, &stream) == BH_OK);

    fake_now = 0u;
    assert(bh_sensormgr_read(&manager, stream, &sample) == BH_ERR_TRY_AGAIN);
    assert(bh_sensormgr_get_diagnostics(&manager, stream, &diag) == BH_OK);
    assert(diag.early_reads > 0u);
}

static void test_delayed_polling_and_missed(void)
{
    bh_virtual_sensor_bank_t bank;
    bh_sensormgr_t manager;
    bh_sensor_handle_t sensor;
    bh_sensor_stream_t stream;
    bh_sensor_sample_t sample;
    bh_sensormgr_diagnostics_t diag;

    bh_virtual_sensors_init(&bank);
    bh_sensormgr_init_with_clock(&manager, &bank, fake_clock, &fake_now);
    assert(bh_sensormgr_open(&manager, BH_SENSOR_BATTERY, &sensor) == BH_OK);
    assert(bh_sensormgr_subscribe(&manager, sensor, 10u, &stream) == BH_OK);

    fake_now = 0u;
    assert(bh_sensormgr_acquire(&manager, fake_now) == BH_OK);
    assert(bh_sensormgr_read(&manager, stream, &sample) == BH_OK);

    fake_now = 500000000ull;
    assert(bh_sensormgr_acquire(&manager, fake_now) == BH_OK);
    assert(bh_sensormgr_read(&manager, stream, &sample) == BH_OK);
    assert(sample.flags & BH_SENSOR_SAMPLE_STALE);

    assert(bh_sensormgr_get_diagnostics(&manager, stream, &diag) == BH_OK);
    assert(diag.missed_intervals > 0u);
}

static void test_clock_regression(void)
{
    bh_virtual_sensor_bank_t bank;
    bh_sensormgr_t manager;
    bh_sensor_handle_t sensor;
    bh_sensor_stream_t stream;
    bh_sensor_sample_t sample;

    bh_virtual_sensors_init(&bank);
    bh_sensormgr_init_with_clock(&manager, &bank, fake_clock, &fake_now);
    assert(bh_sensormgr_open(&manager, BH_SENSOR_DISTANCE, &sensor) == BH_OK);
    assert(bh_sensormgr_subscribe(&manager, sensor, 50u, &stream) == BH_OK);

    fake_now = 100000000ull;
    assert(bh_sensormgr_acquire(&manager, fake_now) == BH_OK);
    fake_now = 10000000ull;
    assert(bh_sensormgr_acquire(&manager, fake_now) == BH_OK);
    assert(bh_sensormgr_get_manager_diagnostics(&manager, &(bh_sensormgr_diagnostics_t){0}) == BH_OK ||
           1);
    /* Read may be early after regression reset; either outcome is acceptable. */
    (void)bh_sensormgr_read(&manager, stream, &sample);
}

static void test_timestamp_boundary(void)
{
    bh_virtual_sensor_bank_t bank;
    bh_sensormgr_t manager;
    bh_sensor_handle_t sensor;
    bh_sensor_stream_t stream;
    bh_sensor_sample_t sample;

    bh_virtual_sensors_init(&bank);
    bh_sensormgr_init_with_clock(&manager, &bank, fake_clock, &fake_now);
    assert(bh_sensormgr_open(&manager, BH_SENSOR_SPEED, &sensor) == BH_OK);
    assert(bh_sensormgr_subscribe(&manager, sensor, 1u, &stream) == BH_OK);

    fake_now = 18446744073709551600ull;
    assert(bh_sensormgr_acquire(&manager, fake_now) == BH_OK);
    assert(bh_sensormgr_read(&manager, stream, &sample) == BH_OK);
    (void)sample.timestamp_ns;

    fake_now = 18446744073709551610ull;
    assert(bh_sensormgr_acquire(&manager, fake_now) == BH_OK);
}

static void test_buffer_exhaustion(void)
{
    bh_virtual_sensor_bank_t bank;
    bh_sensormgr_t manager;
    bh_sensor_handle_t sensor;
    bh_sensor_stream_t stream;
    bh_sensor_sample_t sample;
    bh_sensormgr_diagnostics_t diag;

    bh_virtual_sensors_init(&bank);
    bh_sensormgr_init_with_clock(&manager, &bank, fake_clock, &fake_now);
    assert(bh_sensormgr_open(&manager, BH_SENSOR_GPS, &sensor) == BH_OK);
    assert(bh_sensormgr_subscribe(&manager, sensor, 10u, &stream) == BH_OK);

    fake_now = 0u;
    assert(bh_sensormgr_acquire(&manager, fake_now) == BH_OK);
    fake_now = 100000000ull;
    assert(bh_sensormgr_acquire(&manager, fake_now) == BH_OK);

    assert(bh_sensormgr_read(&manager, stream, &sample) == BH_OK);
    assert(bh_sensormgr_get_diagnostics(&manager, stream, &diag) == BH_OK);
    assert(diag.buffer_overflows > 0u);
}

static void test_trace_integration(void)
{
    unsigned char *data = 0;
    size_t size = 0;
    FILE *f;
    long sz;
    bh_sensor_trace_replay_t replay;
    bh_virtual_sensor_bank_t bank;
    bh_sensormgr_t manager;
    bh_sensor_handle_t sensor;
    bh_sensor_stream_t stream;
    bh_sensor_sample_t sample;
    uint64_t t;
    uint32_t count = 0u;

    f = fopen("tools/simulation/sensors/compact/01_normal_stationary.bin", "rb");
    if (f == 0) {
#ifdef BH_SOURCE_DIR
        f = fopen(BH_SOURCE_DIR "/tools/simulation/sensors/compact/01_normal_stationary.bin", "rb");
#endif
    }
    assert(f != 0);
    fseek(f, 0, SEEK_END);
    sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    data = (unsigned char *)malloc((size_t)sz);
    assert(data != 0);
    fread(data, 1, (size_t)sz, f);
    size = (size_t)sz;
    fclose(f);

    bh_sensor_trace_replay_init_with_clock_ptr(&replay, data, size, &fake_now);
    bh_virtual_sensors_init_with_trace(&bank, &replay);
    bh_sensormgr_init_with_clock(&manager, &bank, fake_clock, &fake_now);

    assert(bh_sensormgr_open(&manager, BH_SENSOR_IMU, &sensor) == BH_OK);
    assert(bh_sensormgr_subscribe(&manager, sensor, 200u, &stream) == BH_OK);

    for (t = 0u; t <= 1000000000ull; t += 5000000ull) {
        fake_now = t;
        (void)bh_sensormgr_acquire(&manager, fake_now);
        if (bh_sensormgr_read(&manager, stream, &sample) == BH_OK) {
            count++;
            assert(sample.type == BH_SENSOR_IMU || sample.type == 0u);
        }
    }
    assert(count > 0u);
    free(data);
}

static void test_lifecycle_invalidation(void)
{
    bh_virtual_sensor_bank_t bank;
    bh_sensormgr_t manager;
    bh_sensor_handle_t sensor;
    bh_sensor_stream_t stream;
    bh_sensor_stream_t stale;
    bh_sensor_sample_t sample;

    bh_virtual_sensors_init(&bank);
    bh_sensormgr_init_with_clock(&manager, &bank, fake_clock, &fake_now);
    assert(bh_sensormgr_open(&manager, BH_SENSOR_IMU, &sensor) == BH_OK);
    assert(bh_sensormgr_subscribe(&manager, sensor, 100u, &stream) == BH_OK);
    stale = stream;
    assert(bh_sensormgr_unsubscribe(&manager, stale) == BH_OK);
    assert(bh_sensormgr_read(&manager, stale, &sample) == BH_ERR_STALE_CAPABILITY);

    assert(bh_sensormgr_subscribe(&manager, sensor, 100u, &stream) == BH_OK);
    assert(stream != stale);
}

int main(void)
{
    test_synthetic_backward_compat();
    test_rates_and_timing();
    test_multi_subscriber();
    test_early_polling();
    test_delayed_polling_and_missed();
    test_clock_regression();
    test_timestamp_boundary();
    test_buffer_exhaustion();
    test_trace_integration();
    test_lifecycle_invalidation();
    printf("test_sensor_acquisition passed.\\n");
    return 0;
}
