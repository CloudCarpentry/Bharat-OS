/* SPDX-License-Identifier: MIT */
/* A window that changes by itself, and a program that can crash on request, to see that the
 * other programs go on. */
#include "bharat/ui/components.h"
#include "bharat_lvgl.h"
#include <bharat/runtime/runtime.h>
#include <bharat/uapi/bootstrap/service_launch.h>

#define WIDTH 320U
#define HEIGHT 210U

static lv_obj_t *g_time;
static lv_group_t *g_group;

static void show_time(lv_timer_t *timer) {
  const uint32_t seconds = bharat_lvgl_now_ms() / 1000U;
  char line[32];

  (void)timer;
  lv_snprintf(line, sizeof(line), "%02u:%02u:%02u", (unsigned)(seconds / 3600U),
              (unsigned)(seconds / 60U % 60U), (unsigned)(seconds % 60U));
  bh_ui_set_text(g_time, line);
}

static void crash(lv_event_t *event) {
  (void)event;
  bharat_lvgl_log("UPTIME: CRASHING_ON_REQUEST\n");
  /* The kernel ends a program that writes to a page that it does not have */
  *(volatile uint32_t *)(uintptr_t)16U = 1U;
}

static void build(void) {
  lv_obj_t *screen = lv_screen_active();
  lv_obj_t *button;

  lv_obj_clean(screen);
  bh_ui_style_init(BH_UI_SIZE_NORMAL);
  bh_ui_screen(screen);
  lv_obj_set_flex_flow(screen, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(screen, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER,
                        LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_all(screen, bh_ui_gap(), 0);
  (void)bh_ui_label(screen, BH_UI_TEXT_CAPTION, "This system has been running for");
  g_time = bh_ui_label(screen, BH_UI_TEXT_TITLE, "");
  show_time(NULL);
  button = bh_ui_button(screen, "Crash this program", false, crash, NULL);
  lv_group_add_obj(g_group, button);
}

int main(void) {
  (void)bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_BOUND, 0);
  if (bharat_lvgl_window_open("Uptime", WIDTH, HEIGHT) == NULL) {
    (void)bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_FAILED, -1);
    return 1;
  }
  g_group = lv_group_create();
  build();
  (void)lv_timer_create(show_time, 200U, NULL);
  bharat_lvgl_window_set_group(g_group);
  bharat_lvgl_window_set_events(&(bharat_lvgl_window_events_t){.theme = build});
  (void)lv_timer_handler();
  bharat_lvgl_log("UPTIME: WINDOW_VISIBLE\n");
  (void)bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_READY, 0);

  bharat_lvgl_window_run();
  bharat_lvgl_log("UPTIME: CLOSED\n");
  return 0;
}
