/* SPDX-License-Identifier: MIT */
/* A window to type into. The text is gone when the window is closed: programs cannot save
 * files yet. */
#include "bharat/ui/components.h"
#include "bharat_lvgl.h"
#include <bharat/runtime/runtime.h>
#include <bharat/uapi/bootstrap/service_launch.h>

#define WIDTH 460U
#define HEIGHT 300U
#define MOST_CHARACTERS 2000U

static lv_obj_t *g_count;

static void changed(lv_event_t *event) {
  const lv_obj_t *text = lv_event_get_target(event);
  const char *content = lv_textarea_get_text(text);
  char line[32];

  lv_snprintf(line, sizeof(line), "%u of %u characters", (unsigned)lv_strlen(content),
              MOST_CHARACTERS);
  bh_ui_set_text(g_count, line);
}

/* A cursor only where the keys go */
static void style_cursor(lv_obj_t *text, lv_color_t color) {
  const lv_style_selector_t cursor =
      (lv_style_selector_t)LV_PART_CURSOR | (lv_style_selector_t)LV_STATE_FOCUSED;

  lv_obj_set_style_border_side(text, LV_BORDER_SIDE_LEFT, cursor);
  lv_obj_set_style_border_width(text, 2, cursor);
  lv_obj_set_style_border_color(text, color, cursor);
  lv_obj_set_style_anim_duration(text, 500, cursor);
}

static lv_obj_t *build(lv_group_t *group) {
  const bh_ui_theme_t *theme = bh_theme_get_active();
  lv_obj_t *screen = lv_screen_active();
  lv_obj_t *text;

  bh_ui_style_init(BH_UI_SIZE_NORMAL);
  bh_ui_screen(screen);
  lv_obj_set_flex_flow(screen, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_all(screen, bh_ui_gap(), 0);
  lv_obj_set_style_pad_row(screen, bh_ui_gap(), 0);

  text = lv_textarea_create(screen);
  lv_obj_set_width(text, LV_PCT(100));
  lv_obj_set_flex_grow(text, 1);
  lv_textarea_set_max_length(text, MOST_CHARACTERS);
  lv_textarea_set_placeholder_text(text, "Click here and type");
  lv_obj_set_style_bg_opa(text, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(text, lv_color_hex(theme->surface_color_rgb), 0);
  lv_obj_set_style_radius(text, 6, 0);
  lv_obj_set_style_pad_all(text, 10, 0);
  lv_obj_set_style_text_font(text, &lv_font_montserrat_16, 0);
  lv_obj_set_style_text_color(text, lv_color_hex(theme->text_dim_color_rgb),
                              LV_PART_TEXTAREA_PLACEHOLDER);
  style_cursor(text, lv_color_hex(theme->primary_color_rgb));
  lv_obj_add_event_cb(text, changed, LV_EVENT_VALUE_CHANGED, NULL);
  lv_group_add_obj(group, text);

  g_count = bh_ui_line(screen, BH_UI_TEXT_CAPTION, "");
  lv_obj_send_event(text, LV_EVENT_VALUE_CHANGED, NULL);
  return text;
}

int main(void) {
  (void)bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_BOUND, 0);
  if (bharat_lvgl_window_open("Notes", WIDTH, HEIGHT) == NULL) {
    (void)bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_FAILED, -1);
    return 1;
  }
  lv_group_t *group = lv_group_create();
  lv_group_focus_obj(build(group));
  bharat_lvgl_window_set_group(group);
  (void)lv_timer_handler();
  bharat_lvgl_log("NOTES: WINDOW_VISIBLE\n");
  (void)bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_READY, 0);

  bharat_lvgl_window_run();
  bharat_lvgl_log("NOTES: CLOSED\n");
  return 0;
}
