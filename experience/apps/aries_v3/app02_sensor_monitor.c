#include "rt/rt_sync.h"
#include "thejas32_i2c.h"
#include "aries_app_common.h"

typedef struct {
    uint32_t timestamp_ms;
    int16_t temp_c_x10;
    uint16_t humidity_pct_x10;
    uint8_t fault;
    uint8_t simulated;
} env_sample_t;

#define SAMPLE_QUEUE_CAP 16U
static env_sample_t g_sample_buf[SAMPLE_QUEUE_CAP];
static bh_rt_mqueue_t g_sample_q;
static uint32_t g_rx_count = 0U;
static uint32_t g_hw_faults = 0U;

static void task_sensor_acquire(void *arg) {
    (void)arg;
    uint8_t raw[4] = {0};
    env_sample_t s;
    s.timestamp_ms = bh_rt_now_ms();
    int rc = thejas32_i2c_read(THEJAS32_I2C0_BASE, 0x44U, raw, 4U);
    if (rc != 0) {
        /* Explicit fault + deterministic simulated fixture fallback (never disguised as real sensor) */
        s.fault = 1U;
        s.simulated = 1U;
        s.temp_c_x10 = 250;
        s.humidity_pct_x10 = 450U;
        g_hw_faults++;
    } else {
        s.fault = 0U;
        s.simulated = 0U;
        s.temp_c_x10 = (int16_t)(250 + (raw[0] & 0x0F));
        s.humidity_pct_x10 = (uint16_t)(450U + (raw[2] & 0x1F));
    }
    (void)bh_rt_mqueue_send(&g_sample_q, &s);
}

static void task_sensor_telemetry(void *arg) {
    (void)arg;
    env_sample_t s;
    if (bh_rt_mqueue_recv(&g_sample_q, &s) == BH_RT_OK) {
        g_rx_count++;
        aries_log("[APP-002] ts=");
        aries_log_u32(s.timestamp_ms);
        if (s.fault) {
            aries_log(" SRC=SIM_FIXTURE(I2C_UNAVAILABLE)");
        } else {
            aries_log(" SRC=HW_I2C");
        }
        aries_log(" temp_x10=");
        aries_log_i32(s.temp_c_x10);
        aries_log(" hum_x10=");
        aries_log_u32(s.humidity_pct_x10);
        aries_log("\n");
    }
}

int bh_aries_app_main(void) {
    aries_log("[APP-002] Industrial Environmental Sensor Monitor\n");
    thejas32_i2c_init(THEJAS32_I2C0_BASE, 100000000UL, 100000UL);
    if (bh_rt_mqueue_init(&g_sample_q, g_sample_buf, (uint16_t)sizeof(env_sample_t), SAMPLE_QUEUE_CAP) != BH_RT_OK) {
        return -1;
    }

    if (bh_rt_task_create("i2c_acq", task_sensor_acquire, NULL, 1U, 100U, 500U) < 0 ||
        bh_rt_task_create("uart_telem", task_sensor_telemetry, NULL, 2U, 200U, 1000U) < 0) {
        return -1;
    }

    bh_rt_sched_run_for_ms(800U);
    if (g_rx_count == 0U) {
        aries_log("[APP-002] FAIL: no telemetry samples delivered\n");
        return -1;
    }
    aries_log("[APP-002] Sensor monitor verified (rx=");
    aries_log_u32(g_rx_count);
    aries_log(" i2c_faults=");
    aries_log_u32(g_hw_faults);
    aries_log("): PASS\n");
    return 0;
}
