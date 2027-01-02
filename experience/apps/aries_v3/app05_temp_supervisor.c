#include "rt/rt_sync.h"
#include "thejas32_pwm.h"
#include "aries_app_common.h"

static int32_t g_temp_c_x10 = 280;
static uint32_t g_fan_duty_pct = 20U;
static int g_super_task_id = -1;

static void task_temp_supervisor(void *arg) {
    (void)arg;
    /* Simulated thermal ramp + fault injection */
    g_temp_c_x10 += 15;
    if (g_temp_c_x10 > 750) {
        g_fan_duty_pct = 100U;
        aries_log("[APP-005] ALERT=OVERTEMP temp_x10=");
        aries_log_i32(g_temp_c_x10);
        aries_log(" cooling=100%\n");
        g_temp_c_x10 = 300;
    } else if (g_temp_c_x10 > 500) {
        g_fan_duty_pct = 60U;
    } else {
        g_fan_duty_pct = 20U;
    }
    (void)thejas32_pwm_set_duty_pct(1U, g_fan_duty_pct);
    bh_rt_task_heartbeat(g_super_task_id);
}

void bh_aries_app_main(void) {
    aries_log("[APP-005] Industrial Temperature Supervisor\n");
    (void)thejas32_pwm_config(1U, 10000U, 2000U);
    g_super_task_id = bh_rt_task_create("temp_super", task_temp_supervisor, NULL, 1U, 100U, 400U);

    bh_rt_sched_run_iterations(2000U);
    aries_log("[APP-005] Temperature supervisor complete: PASS\n");
}
