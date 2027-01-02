#include "rt/rt_sync.h"
#include "thejas32_gpio.h"
#include "thejas32_timer.h"
#include "thejas32_irq.h"
#include "aries_app_common.h"

static bh_rt_mutex_t g_led_mutex;
static bh_rt_event_t g_bringup_events;
static volatile uint32_t g_timer_ticks = 0U;
static volatile uint32_t g_fast_cb_count = 0U;

static void on_periodic_100ms(void *arg) {
    (void)arg;
    g_fast_cb_count++;
}

static void on_periodic_250ms(void *arg) {
    (void)arg;
    g_timer_ticks++;
    bh_rt_event_set(&g_bringup_events, 0x01U);
}

static void task_led_blink(void *arg) {
    (void)arg;
    if (bh_rt_mutex_lock(&g_led_mutex) == BH_RT_OK) {
        thejas32_gpio_toggle(ARIES_V3_LED_GREEN_PIN);
        (void)bh_rt_mutex_unlock(&g_led_mutex);
    }
}

static void task_telemetry(void *arg) {
    (void)arg;
    if (bh_rt_event_take(&g_bringup_events, 0x01U)) {
        aries_log("[APP-001] hw_ms=");
        aries_log_u32(bh_rt_now_ms());
        aries_log(" timer250=");
        aries_log_u32(g_timer_ticks);
        aries_log(" timer100=");
        aries_log_u32(g_fast_cb_count);
        aries_log("\n");
    }
}

int bh_aries_app_main(void) {
    aries_log("[APP-001] Bharat-OS Native RT Bring-Up on C-DAC ARIES v3.0\n");
    thejas32_gpio_set_dir(ARIES_V3_LED_GREEN_PIN, true);
    thejas32_gpio_set_dir(ARIES_V3_LED_BLUE_PIN, true);
    thejas32_gpio_set_dir(ARIES_V3_LED_RED_PIN, true);

    bh_rt_mutex_init(&g_led_mutex);
    bh_rt_event_init(&g_bringup_events);

    int t1 = bh_rt_timer_start(100U, true, on_periodic_100ms, NULL);
    int t2 = bh_rt_timer_start(250U, true, on_periodic_250ms, NULL);
    int id_led = bh_rt_task_create("led_blink", task_led_blink, NULL, 1U, 100U, 500U);
    int id_tel = bh_rt_task_create("telemetry", task_telemetry, NULL, 2U, 250U, 1000U);
    if (t1 < 0 || t2 < 0 || id_led < 0 || id_tel < 0) {
        aries_log("[APP-001] FAIL: task/timer creation failed\n");
        return -1;
    }

    /* Run 1200 ms of real hardware-timer-driven execution */
    bh_rt_sched_run_for_ms(1200U);

    thejas32_irq_stats_t irq_st;
    thejas32_irq_get_stats(&irq_st);
    const bh_rt_task_t *led_info = bh_rt_task_info(id_led);
    const bh_rt_task_t *tel_info = bh_rt_task_info(id_tel);

    aries_log("[APP-001] hw_timer_irqs=");
    aries_log_u32((uint32_t)irq_st.timer_irqs);
    aries_log(" led_runs=");
    aries_log_u32(led_info ? led_info->run_count : 0U);
    aries_log(" tel_runs=");
    aries_log_u32(tel_info ? tel_info->run_count : 0U);
    aries_log("\n");

    if (irq_st.timer_irqs < 1000ULL || g_fast_cb_count < 10U || g_timer_ticks < 4U) {
        aries_log("[APP-001] FAIL: hardware timer interrupts or periodic callbacks did not fire as expected\n");
        return -1;
    }

    bh_rt_print_memory_report();
    aries_log("[APP-001] Hardware-driven RT bring-up verified: PASS\n");
    return 0;
}
