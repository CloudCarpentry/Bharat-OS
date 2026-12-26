/* SPDX-License-Identifier: MIT */
/* A window to type into. Two fingers, or the menu of the right button or a long press, change
 * the size of the letters. The text is gone when the window is closed: programs cannot save
 * files yet. */
#include "bharat/ui/components.h"
#include "bharat_lvgl.h"
#include <bharat/input/us_keyboard.h>
#include <bharat/runtime/runtime.h>
#include <bharat/uapi/bootstrap/service_launch.h>

#define WIDTH 460U
#define HEIGHT 300U
#define MOST_CHARACTERS 2000U

static const lv_font_t *const g_fonts[] = {&lv_font_montserrat_14, &lv_font_montserrat_16,
                                           &lv_font_montserrat_20, &lv_font_montserrat_28};
#define FONTS ((int32_t)(sizeof(g_fonts) / sizeof(g_fonts[0])))

static lv_obj_t *g_text, *g_count;
static lv_group_t *g_group;
static int32_t g_font = 1, g_font_at_begin;

static void changed(lv_event_t *event) {
  const lv_obj_t *text = lv_event_get_target(event);
  const char *content = lv_textarea_get_text(text);
  char line[32];

  lv_snprintf(line, sizeof(line), "%u of %u characters", (unsigned)lv_strlen(content),
              MOST_CHARACTERS);
  bh_ui_set_text(g_count, line);
}

static void set_font(int32_t font) {
  g_font = LV_CLAMP(0, font, FONTS - 1);
  lv_obj_set_style_text_font(g_text, g_fonts[g_font], 0);
}

enum { MENU_LARGER, MENU_SMALLER, MENU_CLEAR, MENU_ITEMS };

static void menu_chosen(lv_event_t *event) {
  switch (bh_ui_menu_choice(event)) {
  case MENU_LARGER: set_font(g_font + 1); break;
  case MENU_SMALLER: set_font(g_font - 1); break;
  default: lv_textarea_set_text(g_text, ""); break;
  }
}

static void open_menu(lv_point_t at) {
  static const char *const items[MENU_ITEMS] = {"Larger text", "Smaller text", "Clear all"};

  bh_ui_menu(at, items, MENU_ITEMS, menu_chosen, NULL);
  bharat_lvgl_log("NOTES: MENU_OPEN\n");
}

static void on_button(lv_event_t *event) {
  bharat_lvgl_input_t *input = lv_event_get_param(event);

  input->used = true;
  if (input->button == BH_BUTTON_RIGHT) {
    open_menu(input->at);
  }
}

static void on_long_press(lv_event_t *event) {
  lv_point_t at;

  (void)event;
  lv_indev_get_point(lv_indev_active(), &at);
  open_menu(at);
}

static void on_gesture(lv_event_t *event) {
  bharat_lvgl_input_t *input = lv_event_get_param(event);

  input->used = true;
  if (input->phase == BHARAT_LVGL_GESTURE_BEGIN) {
    g_font_at_begin = g_font;
    return;
  }
  /* A step for each half that the fingers go apart, or come together */
  set_font(g_font_at_begin + (input->scale >= LV_SCALE_NONE
                                  ? (input->scale - LV_SCALE_NONE) * 2 / LV_SCALE_NONE
                                  : -(LV_SCALE_NONE - input->scale) * 4 / LV_SCALE_NONE));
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

static void build(void) {
  static char kept[MOST_CHARACTERS + 1U]; /* what was written before the theme changed */
  const bh_ui_theme_t *theme = bh_theme_get_active();
  lv_obj_t *screen = lv_screen_active();
  lv_obj_t *text;
  uint32_t cursor = 0;

  if (g_text != NULL) {
    (void)lv_strlcpy(kept, lv_textarea_get_text(g_text), sizeof(kept));
    cursor = lv_textarea_get_cursor_pos(g_text);
  }
  lv_obj_clean(screen);
  lv_obj_clean(lv_layer_top()); /* an open menu */
  bh_ui_style_init(BH_UI_SIZE_NORMAL);
  bh_ui_screen(screen);
  lv_obj_set_flex_flow(screen, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_all(screen, bh_ui_gap(), 0);
  lv_obj_set_style_pad_row(screen, bh_ui_gap(), 0);

  g_text = text = lv_textarea_create(screen);
  lv_obj_set_width(text, LV_PCT(100));
  lv_obj_set_flex_grow(text, 1);
  lv_textarea_set_max_length(text, MOST_CHARACTERS);
  lv_textarea_set_text(text, kept);
  lv_textarea_set_cursor_pos(text, (int32_t)cursor);
  lv_textarea_set_placeholder_text(text, "Click here and type");
  lv_obj_set_style_bg_opa(text, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(text, lv_color_hex(theme->surface_color_rgb), 0);
  lv_obj_set_style_radius(text, 6, 0);
  lv_obj_set_style_pad_all(text, 10, 0);
  set_font(g_font);
  lv_obj_set_style_text_color(text, lv_color_hex(theme->text_dim_color_rgb),
                              LV_PART_TEXTAREA_PLACEHOLDER);
  style_cursor(text, lv_color_hex(theme->primary_color_rgb));
  lv_obj_add_event_cb(text, changed, LV_EVENT_VALUE_CHANGED, NULL);
  lv_obj_add_event_cb(text, on_button, (lv_event_code_t)bharat_lvgl_events.button, NULL);
  lv_obj_add_event_cb(text, on_long_press, LV_EVENT_LONG_PRESSED, NULL);
  lv_obj_add_event_cb(text, on_gesture, (lv_event_code_t)bharat_lvgl_events.gesture, NULL);
  lv_group_add_obj(g_group, text);
  lv_group_focus_obj(text);

  g_count = bh_ui_line(screen, BH_UI_TEXT_CAPTION, "");
  lv_obj_send_event(text, LV_EVENT_VALUE_CHANGED, NULL);
}

int main(void) {
  (void)bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_BOUND, 0);
  if (bharat_lvgl_window_open("Notes", WIDTH, HEIGHT) == NULL) {
    (void)bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_FAILED, -1);
    return 1;
  }
  g_group = lv_group_create();
  build();
  bharat_lvgl_window_set_group(g_group);
  bharat_lvgl_window_set_events(&(bharat_lvgl_window_events_t){.theme = build});
  (void)lv_timer_handler();
  bharat_lvgl_log("NOTES: WINDOW_VISIBLE\n");
  (void)bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_READY, 0);

  bharat_lvgl_window_run();
  bharat_lvgl_log("NOTES: CLOSED\n");
  return 0;
}
