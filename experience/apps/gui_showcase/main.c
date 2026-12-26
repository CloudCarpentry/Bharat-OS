/* SPDX-License-Identifier: MIT */
#include "bharat/uapi/display/bharat_display_broker_v2_types.h"
#include "bharat/uapi/display/display_v2.h"
#include "bharat_lvgl.h"
#include "bharat_shell.h"
#include "bharat_display_client.h"
#include "lvgl.h"
#include <bharat/runtime/runtime.h>
#include <bharat/uapi/bootstrap/service_launch.h>

// Forward declarations for adapters
extern lv_display_t *bharat_lvgl_display_create(bh_display_lease_handle_t lease,
                                                uint32_t width,
                                                uint32_t height);
extern lv_indev_t *bharat_lvgl_pointer_create(void);
extern lv_indev_t *bharat_lvgl_keyboard_create(void);
static int g_input_marker_emitted;

void bh_lvgl_input_observed(void) {
  if (!g_input_marker_emitted) {
    g_input_marker_emitted = 1;
    bharat_lvgl_log("[gui] input-observed\n");
  }
}

/* No service reports more than this yet, and the shell says so for the rest. */
static void read_system(bh_shell_system_info_t *info, void *context) {
  (void)context;
  info->known = BH_SHELL_KNOWS_UPTIME;
  info->uptime_seconds = bharat_lvgl_now_ms() / 1000U;
}

int main(int argc, char **argv) {
  bh_showcase_display_session_t display_session;
  bh_display_result_t display_result;

  (void)argc;
  (void)argv;
  bharat_lvgl_log("UI_NATIVE: START\n");
  (void)bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_BOUND, 0);

  /* Initialize LVGL */
  lv_init();
  bharat_lvgl_tick_init();
  bharat_lvgl_log("UI_NATIVE: LVGL_READY\n");

  display_result = bh_showcase_display_open(&display_session);
  if (display_result != BH_DISPLAY_RESULT_OK) {
    bharat_lvgl_log("UI_NATIVE: DISPLAY_UNAVAILABLE result=%u\n",
           (unsigned)display_result);
    (void)bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_FAILED, -1);
    return -1;
  }
  bharat_lvgl_log("[gui] display-ready width=%u height=%u refresh=%u\n",
         display_session.width, display_session.height,
         display_session.refresh_hz);

  /* Create a native LVGL display adapter wrapping the broker buffers */
  lv_display_t *disp = bharat_lvgl_display_create(
      display_session.lease, display_session.width, display_session.height);
  if (!disp) {
    bharat_lvgl_log("UI_NATIVE: DISPLAY_UNAVAILABLE\n");
    (void)bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_FAILED, -1);
    return -1;
  }
  bharat_lvgl_log("UI_NATIVE: DISPLAY_CONNECTED\n");
  /* init goes on with the boot while the first frame is drawn */
  (void)bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_READY, 0);

  /* Create input devices mapped to our input manager */
  lv_indev_t *pointer = bharat_lvgl_pointer_create();
  if (pointer) {
    bharat_lvgl_log("UI_NATIVE: POINTER_READY\n");
  } else {
    bharat_lvgl_log("UI_NATIVE: INPUT_DEGRADED\n");
  }

  lv_indev_t *keyboard = bharat_lvgl_keyboard_create();
  if (keyboard) {
    bharat_lvgl_log("UI_NATIVE: KEYBOARD_READY\n");
  } else {
    bharat_lvgl_log("UI_NATIVE: INPUT_DEGRADED\n");
  }

  /* Transition to branded splash screen */
  static const bh_shell_provider_t provider = {
      .source = BH_SHELL_DATA_LIVE, .system = read_system};
  bh_shell_set_provider(&provider);
  bh_shell_start();
  if (keyboard != NULL) {
    lv_indev_set_group(keyboard, bh_shell_navigation_group());
  }

  /* Ensure the screen is actually rendered */
  lv_timer_handler();
  bharat_lvgl_log("UI_NATIVE: SPLASH_VISIBLE\n");

  /* The shell leaves the splash screen by itself when the boot is done. */
  bool home_reported = false;
  bh_shell_screen_id_t shown = bh_shell_current_screen();
  for (;;) {
    uint32_t delay = lv_timer_handler();
    if (!home_reported && bh_shell_current_screen() == BH_SHELL_SCREEN_LAUNCHER) {
      lv_refr_now(NULL);
      bharat_lvgl_log("UI_NATIVE: HOME_VISIBLE\n");
      home_reported = true;
    } else if (home_reported && bh_shell_current_screen() != shown) {
      lv_refr_now(NULL);
      bharat_lvgl_log("[gui] screen=%u\n", (unsigned)bh_shell_current_screen());
    }
    shown = bh_shell_current_screen();
    bharat_lvgl_wait_ms(delay);
  }
}
