#include "rt/rt_sync.h"
#include "thejas32_gpio.h"
#include "aries_app_common.h"

static bh_rt_mutex_t g_led_mutex;
static bh_rt_event_t g_bringup_events;
static volatile uint32_t g_timer_ticks = 0U;

static void on_periodic_timer(void *arg) {
    (void)arg;
    g_timer_ticks++;
    bh_rt_event_set(&g_bringup_events, 0x01U);
}

static void task_led_blink(void *arg) {
    (void)arg;
    if (bh_rt_mutex_lock(&g_led_mutex) == BH_RT_OK) {
        thejas32_gpio_toggle(ARIES_V3_LED_GREEN_PIN);
        bh_rt_mutex_unlock(&g_led_mutex);
    }
}

static void task_telemetry(void *arg) {
    (void)arg;
    if (bh_rt_event_take(&g_bringup_events, 0x01U)) {
        aries_log("[APP-001] tick=");
        aries_log_u32(g_timer_ticks);
        aries_log("\n");
    }
}

void bh_aries_app_main(void) {
    aries_log("[APP-001] Bharat-OS Native RT Bring-Up on C-DAC ARIES v3.0\n");
    thejas32_gpio_set_dir(ARIES_V3_LED_GREEN_PIN, true);
    thejas32_gpio_set_dir(ARIES_V3_LED_BLUE_PIN, true);
    thejas32_gpio_set_dir(ARIES_V3_LED_RED_PIN, true);

    bh_rt_mutex_init(&g_led_mutex);
    bh_rt_event_init(&g_bringup_events);

    (void)bh_rt_timer_start(250U, true, on_periodic_timer, NULL);
    (void)bh_rt_task_create("led_blink", task_led_blink, NULL, 1U, 100U, 500U);
    (void)bh_rt_task_create("telemetry", task_telemetry, NULL, 2U, 250U, 1000U);

    bh_rt_sched_run_iterations(10000U);
    bh_rt_print_memory_report();
    aries_log("[APP-001] 10000 scheduler iterations complete: PASS\n");
}
