/* SPDX-License-Identifier: MIT */
#include "bharat_lvgl.h"
#include "bharat_shell.h"
#include <bharat/runtime/runtime.h>
#include <bharat/uapi/bootstrap/service_launch.h>

/* No service reports more than this yet, and the shell says so for the rest. */
static void read_system(bh_shell_system_info_t *info, void *context) {
  (void)context;
  info->known = BH_SHELL_KNOWS_UPTIME;
  info->uptime_seconds = bharat_lvgl_now_ms() / 1000U;
}

int main(int argc, char **argv) {
  (void)argc;
  (void)argv;
  bharat_lvgl_log("UI_NATIVE: START\n");
  (void)bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_BOUND, 0);

  /* The desktop: the whole screen, below the windows of all other programs */
  const bh_client_window_t *window = bharat_lvgl_window_open(NULL, 0, 0);
  if (window == NULL) {
    bharat_lvgl_log("UI_NATIVE: DISPLAY_UNAVAILABLE\n");
    (void)bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_FAILED, -1);
    return -1;
  }
  bharat_lvgl_log("[gui] display-ready width=%u height=%u\n",
                  (unsigned)window->width, (unsigned)window->height);
  bharat_lvgl_log("UI_NATIVE: DISPLAY_CONNECTED\n");
  /* init goes on with the boot while the first frame is drawn */
  (void)bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_READY, 0);

  /* Transition to branded splash screen */
  static const bh_shell_provider_t provider = {
      .source = BH_SHELL_DATA_LIVE, .system = read_system};
  bh_shell_set_provider(&provider);
  bh_shell_start();
  bharat_lvgl_window_set_group(bh_shell_navigation_group());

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
