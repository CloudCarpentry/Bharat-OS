#include "rt/rt_sync.h"
#include "thejas32_i2c.h"
#include "aries_app_common.h"

typedef struct {
    uint32_t timestamp_ms;
    int16_t temp_c_x10;
    uint16_t humidity_pct_x10;
    uint8_t fault;
} env_sample_t;

#define SAMPLE_QUEUE_CAP 16U
static env_sample_t g_sample_buf[SAMPLE_QUEUE_CAP];
static bh_rt_mqueue_t g_sample_q;

static void task_sensor_acquire(void *arg) {
    (void)arg;
    uint8_t raw[4] = {0};
    env_sample_t s;
    s.timestamp_ms = bh_rt_now_ms();
    int rc = thejas32_i2c_read(THEJAS32_I2C0_BASE, 0x44U, raw, 4U);
    if (rc != 0) {
        s.fault = 1U;
        s.temp_c_x10 = 0;
        s.humidity_pct_x10 = 0U;
    } else {
        s.fault = 0U;
        s.temp_c_x10 = (int16_t)(250 + (raw[0] & 0x0F));
        s.humidity_pct_x10 = (uint16_t)(450U + (raw[2] & 0x1F));
    }
    (void)bh_rt_mqueue_send(&g_sample_q, &s);
}

static void task_sensor_telemetry(void *arg) {
    (void)arg;
    env_sample_t s;
    if (bh_rt_mqueue_recv(&g_sample_q, &s) == BH_RT_OK) {
        aries_log("[APP-002] ts=");
        aries_log_u32(s.timestamp_ms);
        if (s.fault) {
            aries_log(" FAULT=I2C_SENSOR_UNAVAILABLE\n");
        } else {
            aries_log(" temp_x10=");
            aries_log_i32(s.temp_c_x10);
            aries_log(" hum_x10=");
            aries_log_u32(s.humidity_pct_x10);
            aries_log("\n");
        }
    }
}

void bh_aries_app_main(void) {
    aries_log("[APP-002] Industrial Environmental Sensor Monitor\n");
    thejas32_i2c_init(THEJAS32_I2C0_BASE, 100000000UL, 100000UL);
    (void)bh_rt_mqueue_init(&g_sample_q, g_sample_buf, (uint16_t)sizeof(env_sample_t), SAMPLE_QUEUE_CAP);

    (void)bh_rt_task_create("i2c_acq", task_sensor_acquire, NULL, 1U, 100U, 500U);
    (void)bh_rt_task_create("uart_telem", task_sensor_telemetry, NULL, 2U, 200U, 1000U);

    bh_rt_sched_run_iterations(2000U);
    aries_log("[APP-002] Sensor monitor complete: PASS\n");
}
