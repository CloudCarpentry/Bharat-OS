/* SPDX-License-Identifier: MIT */
#include "bharat_lvgl.h"
#include "bharat_shell.h"
#include <bharat/runtime/runtime.h>
#include <bharat/uapi/bootstrap/service_launch.h>
#include <bharat/uapi/display/bharat_display_broker_v2_types.h>

/* No service reports more than this yet, and the shell says so for the rest. */
static void read_system(bh_shell_system_info_t *info, void *context) {
  (void)context;
  info->known = BH_SHELL_KNOWS_UPTIME;
  info->uptime_seconds = bharat_lvgl_now_ms() / 1000U;
}

#ifdef BHARAT_GUI_WINDOWS
static size_t list_windows(bh_shell_window_t *out, void *context) {
  bh_client_other_window_t windows[BH_WINDOW_PLACES];
  const uint32_t count = bh_client_list_windows(context, windows);

  _Static_assert(BH_WINDOW_PLACES <= BH_SHELL_MAX_WINDOWS, "every window has a button");
  for (uint32_t i = 0; i < count; ++i) {
    out[i].handle = windows[i].handle;
    out[i].focused = (windows[i].state & BH_WINDOW_STATE_FOCUSED) != 0U;
    out[i].minimized = (windows[i].state & BH_WINDOW_STATE_MINIMIZED) != 0U;
    out[i].closing = (windows[i].state & BH_WINDOW_STATE_CLOSING) != 0U;
    lv_memcpy(out[i].title, windows[i].title, sizeof(out[i].title));
  }
  return count;
}

static void control_window(uint64_t handle, bh_shell_window_action_t action, void *context) {
  const bh_client_window_t *desktop = context;

  /* It may have closed since the list was made, and then there is nothing to do */
  (void)bh_client_control_window(
      desktop, handle == BH_SHELL_DESKTOP_WINDOW ? desktop->handle : handle,
      action == BH_SHELL_WINDOW_MINIMIZE ? BH_WINDOW_ACTION_MINIMIZE : BH_WINDOW_ACTION_ACTIVATE);
}

static bool start_program(int32_t program, void *context) {
  (void)context;
  if (bharat_bootstrap_ask_start(program) != 0) {
    return false;
  }
  bharat_lvgl_log("[gui] start program=%d\n", (int)program);
  return true;
}

static void set_front(uint32_t panel_height, const bh_shell_area_t *menu, void *context) {
  bh_client_region_t region = {0};

  if (menu != NULL) {
    region = (bh_client_region_t){.x = menu->x, .y = menu->y, .width = menu->width,
                                  .height = menu->height};
    lv_refr_now(NULL); /* the broker shows what is there */
  }
  if (bh_client_set_desktop_front(context, panel_height, &region) != BH_DISPLAY_RESULT_OK) {
    bharat_lvgl_log("[gui] front-refused\n");
  }
  bharat_lvgl_log("[gui] front panel=%u menu=%u,%u,%u,%u\n", (unsigned)panel_height,
                  (unsigned)region.x, (unsigned)region.y, (unsigned)region.width,
                  (unsigned)region.height);
}

static void set_theme(uint32_t theme, void *context) {
  (void)bh_client_set_theme(context, theme);
}

static void offer_windows(const bh_client_window_t *window) {
  bh_shell_set_desktop(&(bh_shell_desktop_t){.context = (void *)(uintptr_t)window,
                                             .windows = list_windows,
                                             .control = control_window,
                                             .start = start_program,
                                             .set_front = set_front,
                                             .set_theme = set_theme});
  bharat_lvgl_window_set_events(&(bharat_lvgl_window_events_t){
      .theme = bh_shell_reload, .windows = bh_shell_windows_changed, .menu = bh_shell_toggle_menu});
}
#endif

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
#ifdef BHARAT_GUI_WINDOWS
  offer_windows(window);
#endif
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
