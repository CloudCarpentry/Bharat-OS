#include "rt/rt_sync.h"
#include "thejas32_display.h"
#include "thejas32_gpio.h"
#include "aries_app_common.h"

static uint8_t g_page = 0U;
static bool g_dirty = true;
static uint32_t g_flushes = 0U;

static void task_ui_input(void *arg) {
    (void)arg;
    if (thejas32_gpio_read(ARIES_V3_BTN_USER_PIN)) {
        g_page = (uint8_t)((g_page + 1U) % 3U);
        g_dirty = true;
    }
}

static void task_ui_render(void *arg) {
    (void)arg;
    if (!g_dirty) return;
    thejas32_dirty_rect_t rect = {0U, 0U, ARIES_DISP_WIDTH, 32U};
    thejas32_display_fill_rect(rect.x, rect.y, rect.w, rect.h, 0x001FU);
    thejas32_display_draw_text(8U, 8U, "ARIES v3 RT", 0xFFFFU, 0x001FU);
    thejas32_display_flush_dirty(&rect);
    g_flushes++;
    g_dirty = false;
}

int bh_aries_app_main(void) {
    aries_log("[APP-006] Embedded Display Dashboard (320B Scanline Buffer)\n");
    thejas32_gpio_set_dir(ARIES_V3_BTN_USER_PIN, false);
    thejas32_display_init();
    if (bh_rt_task_create("ui_btn", task_ui_input, NULL, 1U, 50U, 500U) < 0 ||
        bh_rt_task_create("ui_draw", task_ui_render, NULL, 2U, 100U, 500U) < 0) {
        return -1;
    }

    bh_rt_sched_run_for_ms(500U);
    if (g_flushes == 0U) {
        aries_log("[APP-006] FAIL: display flush did not execute\n");
        return -1;
    }
    aries_log("[APP-006] Display dashboard verified (flushes=");
    aries_log_u32(g_flushes);
    aries_log("): PASS\n");
    return 0;
}
