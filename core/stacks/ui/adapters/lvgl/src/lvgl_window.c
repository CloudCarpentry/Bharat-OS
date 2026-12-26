/* SPDX-License-Identifier: MIT */
#include "bharat_lvgl.h"

#include <bharat/uapi/display/bharat_display_broker_v2_types.h>

static bh_client_window_t g_window;
static lv_indev_t *g_keyboard;
static bool g_close_asked;
static bool g_wants_text; /* what the broker was told */

const bh_client_window_t *bharat_lvgl_window_open(const char *title, uint32_t width,
                                                  uint32_t height) {
  bh_display_result_t result;

  lv_init();
  bharat_lvgl_tick_init();
  result = bh_client_window_open(title, width, height, &g_window);
  if (result != BH_DISPLAY_RESULT_OK) {
    bharat_lvgl_log("[gui] no-window result=%u\n", (unsigned)result);
    return NULL;
  }
  if (bharat_lvgl_display_create(&g_window) == NULL) {
    bharat_lvgl_log("[gui] no-buffer\n");
    (void)bh_client_window_close(&g_window);
    return NULL;
  }
  g_keyboard = bharat_lvgl_keyboard_create();
  if (bharat_lvgl_pointer_create() == NULL || g_keyboard == NULL) {
    /* The window is useful to look at without them */
    bharat_lvgl_log("[gui] no-input\n");
  }
  return &g_window;
}

void bharat_lvgl_window_set_group(lv_group_t *group) {
  if (g_keyboard != NULL) {
    lv_indev_set_group(g_keyboard, group);
  }
}

bool bharat_lvgl_window_is_open(void) {
  return g_window.handle != BH_GUI_HANDLE_INVALID && !g_close_asked;
}

void bharat_lvgl_window_run(void) {
  while (bharat_lvgl_window_is_open()) {
    bharat_lvgl_wait_ms(lv_timer_handler());
  }
  (void)bh_client_window_close(&g_window);
}

int bh_input_client_drain(bh_input_service_event_t *out_events, int max_events) {
  uint32_t count = 0;
  int kept = 0;

  if (!bharat_lvgl_window_is_open() || max_events <= 0) {
    return 0;
  }
  if (bh_lvgl_wants_text() != g_wants_text &&
      bh_client_window_set_text_input(&g_window, !g_wants_text) == BH_DISPLAY_RESULT_OK) {
    g_wants_text = !g_wants_text;
  }
  if (bh_client_window_events(&g_window, out_events, (uint32_t)max_events, &count) ==
      BH_DISPLAY_RESULT_NOT_FOUND) {
    g_close_asked = true; /* the broker has already removed it */
  }
  for (uint32_t i = 0; i < count; ++i) {
    if (out_events[i].type != BH_WINDOW_EVENT) {
      out_events[kept++] = out_events[i];
    } else if (out_events[i].code == BH_WINDOW_EVENT_CLOSE) {
      g_close_asked = true;
    }
  }
  return kept;
}

void bh_lvgl_input_observed(void) {
  static bool logged;

  if (!logged) {
    logged = true;
    bharat_lvgl_log("[gui] input-observed\n");
  }
}
