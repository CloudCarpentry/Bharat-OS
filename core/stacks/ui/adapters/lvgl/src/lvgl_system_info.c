/* SPDX-License-Identifier: MIT */
#include "bharat_lvgl.h"

#include <bharat/system_info/client.h>

static void (*g_changed)(void);

static void poll(lv_timer_t *timer) {
  const uint32_t before = bh_system_info_revision();

  lv_timer_set_period(timer, bh_system_info_poll(bharat_lvgl_now_ms()));
  if (bh_system_info_revision() != before && g_changed != NULL) {
    g_changed();
  }
}

void bharat_lvgl_system_info_start(void (*changed)(void)) {
  g_changed = changed;
  (void)lv_timer_create(poll, 1U, NULL);
}
