#include "rt/rt_sync.h"
#include "thejas32_pwm.h"
#include "aries_app_common.h"

typedef struct {
    int32_t encoder_ticks;
    uint32_t last_update_ms;
    bool safe_state;
} robot_state_t;

static robot_state_t g_robot = {0, 0U, false};

static void task_encoder_poll(void *arg) {
    (void)arg;
    uint32_t now = bh_rt_now_ms();
    /* Simulate encoder tick updates and freshness check */
    if (now < 1200U) {
        g_robot.encoder_ticks += 12;
        g_robot.last_update_ms = now;
    }
    if ((now - g_robot.last_update_ms) > 300U && !g_robot.safe_state) {
        g_robot.safe_state = true;
        thejas32_pwm_disable(0U);
        aries_log("[APP-004] FAULT=STALE_ENCODER -> SAFE_STATE\n");
    }
}

static void task_actuator_ctrl(void *arg) {
    (void)arg;
    if (!g_robot.safe_state) {
        (void)thejas32_pwm_set_duty_pct(0U, 40U);
    }
}

void bh_aries_app_main(void) {
    aries_log("[APP-004] Robotics Subsystem Bench Safe-State Demo\n");
    (void)thejas32_pwm_config(0U, 10000U, 0U);
    (void)bh_rt_task_create("enc_poll", task_encoder_poll, NULL, 1U, 50U, 200U);
    (void)bh_rt_task_create("act_ctrl", task_actuator_ctrl, NULL, 2U, 100U, 300U);

    bh_rt_sched_run_iterations(2000U);
    aries_log("[APP-004] Robotics safe-state demo complete: PASS\n");
}
