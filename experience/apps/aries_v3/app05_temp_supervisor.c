#include "rt/rt_sync.h"
#include "thejas32_pwm.h"
#include "aries_app_common.h"

static int32_t g_temp_c_x10 = 280;
static uint32_t g_fan_duty_pct = 20U;
static int g_super_task_id = -1;
static uint32_t g_overtemp_alerts = 0U;
static bool g_pwm_err = false;

static void task_temp_supervisor(void *arg) {
    (void)arg;
    /* Simulated thermal ramp + fault injection */
    g_temp_c_x10 += 50;
    if (g_temp_c_x10 > 750) {
        g_fan_duty_pct = 100U;
        g_overtemp_alerts++;
        aries_log("[APP-005] ALERT=OVERTEMP temp_x10=");
        aries_log_i32(g_temp_c_x10);
        aries_log(" cooling=100%\n");
        g_temp_c_x10 = 300;
    } else if (g_temp_c_x10 > 500) {
        g_fan_duty_pct = 60U;
    } else {
        g_fan_duty_pct = 20U;
    }
    if (thejas32_pwm_set_duty_pct(1U, g_fan_duty_pct) != 0) {
        g_pwm_err = true;
    }
    bh_rt_task_heartbeat(g_super_task_id);
}

int bh_aries_app_main(void) {
    aries_log("[APP-005] Industrial Temperature Supervisor\n");
    if (thejas32_pwm_config(1U, 10000U, 2000U) != 0) {
        aries_log("[APP-005] FAIL: PWM channel 1 config failed\n");
        return -1;
    }
    g_super_task_id = bh_rt_task_create("temp_super", task_temp_supervisor, NULL, 1U, 50U, 400U);
    if (g_super_task_id < 0) return -1;

    bh_rt_sched_run_for_ms(700U);
    if (g_pwm_err || g_overtemp_alerts == 0U) {
        aries_log("[APP-005] FAIL: thermal threshold or PWM verification failed\n");
        return -1;
    }
    aries_log("[APP-005] Temperature supervisor verified: PASS\n");
    return 0;
}
