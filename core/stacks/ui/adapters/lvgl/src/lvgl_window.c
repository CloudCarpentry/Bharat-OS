/* SPDX-License-Identifier: MIT */
#include "bharat_lvgl.h"

#include "bharat/ui/theme.h"
#include <bharat/uapi/display/bharat_display_broker_v2_types.h>

_Static_assert(BH_WINDOW_THEME_COUNT == BH_THEME_COUNT &&
                   (int)BH_WINDOW_THEME_LIGHT == BH_THEME_LIGHT &&
                   (int)BH_WINDOW_THEME_HIGH_CONTRAST == BH_THEME_HIGH_CONTRAST &&
                   (int)BH_WINDOW_THEME_MONOCHROME == BH_THEME_MONOCHROME,
               "the broker and the programs mean the same themes");

static bh_client_window_t g_window;
static lv_indev_t *g_keyboard, *g_pointer;
/* LVGL reads its devices again and again only for so long after an event */
#define READ_ON_MS UINT32_C(500)
static uint32_t g_last_event_ms;
static bool g_close_asked;
static bool g_wants_text; /* what the broker was told */
static bharat_lvgl_window_events_t g_events;
static bool g_windows_changed, g_menu_asked, g_theme_changed;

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
  g_pointer = bharat_lvgl_pointer_create();
  g_last_event_ms = bharat_lvgl_now_ms();
  if (g_pointer == NULL || g_keyboard == NULL) {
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

static void set_reading(bool on) {
  lv_indev_t *const devices[] = {g_pointer, g_keyboard};

  for (uint32_t i = 0; i < 2U; ++i) {
    lv_timer_t *timer = devices[i] != NULL ? lv_indev_get_read_timer(devices[i]) : NULL;
    if (timer != NULL && on) {
      lv_timer_resume(timer);
      lv_timer_ready(timer);
    } else if (timer != NULL) {
      lv_timer_pause(timer);
    }
  }
}

bool bh_lvgl_window_wait(uint32_t delay_ms) {
  if (!bharat_lvgl_window_is_open()) {
    return false;
  }
  if (bh_lvgl_wants_text() != g_wants_text &&
      bh_client_window_set_text_input(&g_window, !g_wants_text) == BH_DISPLAY_RESULT_OK) {
    g_wants_text = !g_wants_text;
  }
  if (bh_client_wait_for_events(delay_ms)) {
    g_last_event_ms = bharat_lvgl_now_ms();
    set_reading(true);
  }
  return true;
}

void bharat_lvgl_window_run(void) {
  while (bharat_lvgl_window_is_open()) {
    bharat_lvgl_wait_ms(lv_timer_handler());
  }
  (void)bh_client_window_close(&g_window);
}

void bharat_lvgl_window_set_events(const bharat_lvgl_window_events_t *events) {
  g_events = *events;
}

/* Later, because LVGL is just reading its input devices when an event comes */
static void tell_program(void *unused) {
  const bool theme = g_theme_changed, windows = g_windows_changed, menu = g_menu_asked;

  (void)unused;
  g_theme_changed = g_windows_changed = g_menu_asked = false;
  if (theme && g_events.theme != NULL) {
    g_events.theme();
  }
  if (windows && g_events.windows != NULL) {
    g_events.windows();
  }
  if (menu && g_events.menu != NULL) {
    g_events.menu();
  }
}

static void take_window_event(const bh_input_service_event_t *event) {
  const bool told = g_theme_changed || g_windows_changed || g_menu_asked;

  switch (event->code) {
  case BH_WINDOW_EVENT_CLOSE:
    g_close_asked = true;
    return;
  case BH_WINDOW_EVENT_THEME:
    if (bh_theme_selected() == (bh_theme_id_t)event->value ||
        bh_theme_select((bh_theme_id_t)event->value) != 0) {
      return;
    }
    g_theme_changed = true;
    break;
  case BH_WINDOW_EVENT_LIST_CHANGED: g_windows_changed = true; break;
  case BH_WINDOW_EVENT_MENU: g_menu_asked = true; break;
  default: return;
  }
  if (!told) {
    (void)lv_async_call(tell_program, NULL);
  }
}

int bh_input_client_drain(bh_input_service_event_t *out_events, int max_events) {
  uint32_t count = 0;
  int kept = 0;

  if (!bharat_lvgl_window_is_open() || max_events <= 0) {
    return 0;
  }
  if (bh_client_window_events(&g_window, out_events, (uint32_t)max_events, &count) ==
      BH_DISPLAY_RESULT_NOT_FOUND) {
    g_close_asked = true; /* the broker has already removed it */
  }
  if (count != 0U) {
    g_last_event_ms = bharat_lvgl_now_ms();
  } else if (bharat_lvgl_now_ms() - g_last_event_ms >= READ_ON_MS && !bh_lvgl_input_is_busy() &&
             (g_pointer == NULL || lv_indev_get_scroll_obj(g_pointer) == NULL)) {
    set_reading(false); /* until bh_lvgl_window_wait() hears of an event */
  }
  for (uint32_t i = 0; i < count; ++i) {
    if (out_events[i].type != BH_WINDOW_EVENT) {
      out_events[kept++] = out_events[i];
    } else {
      take_window_event(&out_events[i]);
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
