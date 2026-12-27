/* SPDX-License-Identifier: MIT */
/* A window for the commands of the system shell. They only read: this program has no right to
 * change anything in the system. */
#include "bharat/ui/components.h"
#include "bharat_lvgl.h"
#include "terminal_commands.h"
#include <bharat/runtime/runtime.h>
#include <bharat/uapi/bootstrap/service_launch.h>

#define WIDTH 580U
#define HEIGHT 380U
#define MOST_CHARACTERS 120U
#define KEPT 4096U
#define PROMPT "> "

static lv_obj_t *g_output, *g_paper, *g_input;
static lv_group_t *g_group;
static char g_text[KEPT];  /* what is on the paper */
static char g_last[MOST_CHARACTERS + 1U];

static void append(const char *text) {
  const size_t length = lv_strlen(text);
  size_t used = lv_strlen(g_text);

  while (used + length >= sizeof(g_text) && used != 0U) {
    /* Forget the oldest line */
    const char *end = lv_strchr(g_text, '\n');
    const size_t line = end != NULL ? (size_t)(end - g_text) + 1U : used;

    lv_memmove(g_text, g_text + line, used - line + 1U);
    used -= line;
  }
  (void)lv_strlcpy(g_text + used, text, sizeof(g_text) - used);
}

static void show_text(void) {
  lv_label_set_text_static(g_paper, g_text);
  lv_obj_update_layout(g_output);
  lv_obj_scroll_to_y(g_output, LV_COORD_MAX, LV_ANIM_OFF);
}

static void entered(lv_event_t *event) {
  static char answer[TERMINAL_ANSWER_SIZE];

  (void)event;
  (void)lv_strlcpy(g_last, lv_textarea_get_text(g_input), sizeof(g_last));
  lv_textarea_set_text(g_input, "");
  if (lv_strcmp(g_last, "clear") == 0) {
    g_text[0] = '\0';
  } else {
    append(PROMPT);
    append(g_last);
    append("\n");
    terminal_run(g_last, bh_system_info_view(), bharat_lvgl_now_ms(), answer);
    append(answer);
  }
  show_text();
  bharat_lvgl_log("TERMINAL: ANSWERED characters=%u\n", (unsigned)lv_strlen(g_text));
}

/* Before the text field gets the key */
static void key_pressed(lv_event_t *event) {
  if (lv_event_get_key(event) == LV_KEY_UP) {
    lv_textarea_set_text(g_input, g_last);
    lv_event_stop_processing(event);
  }
}

static lv_obj_t *add_letters(lv_obj_t *parent) {
  lv_obj_t *label = lv_label_create(parent);

  lv_obj_set_style_text_font(label, &lv_font_unscii_16, 0);
  lv_obj_set_style_text_line_space(label, 4, 0);
  return label;
}

static void build(void) {
  static char typed[MOST_CHARACTERS + 1U]; /* before the theme changed */
  const bh_ui_theme_t *theme = bh_theme_get_active();
  const lv_style_selector_t cursor =
      (lv_style_selector_t)LV_PART_CURSOR | (lv_style_selector_t)LV_STATE_FOCUSED;
  lv_obj_t *screen = lv_screen_active();
  lv_obj_t *row, *prompt;

  if (g_input != NULL) {
    (void)lv_strlcpy(typed, lv_textarea_get_text(g_input), sizeof(typed));
  }
  lv_obj_clean(screen);
  bh_ui_style_init(BH_UI_SIZE_NORMAL);
  bh_ui_screen(screen);
  lv_obj_set_flex_flow(screen, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_all(screen, bh_ui_gap(), 0);
  lv_obj_set_style_pad_row(screen, bh_ui_gap() / 2, 0);

  g_output = bh_ui_column(screen);
  lv_obj_set_flex_grow(g_output, 1);
  lv_obj_add_flag(g_output, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(g_output, LV_DIR_VER);
  g_paper = add_letters(g_output);
  lv_obj_set_width(g_paper, LV_PCT(100));

  row = bh_ui_row(screen);
  lv_obj_set_style_pad_column(row, 0, 0);
  prompt = add_letters(row);
  lv_label_set_text_static(prompt, PROMPT);
  lv_obj_set_style_text_color(prompt, lv_color_hex(theme->primary_color_rgb), 0);
  g_input = lv_textarea_create(row);
  lv_textarea_set_one_line(g_input, true);
  lv_textarea_set_max_length(g_input, MOST_CHARACTERS);
  lv_textarea_set_text(g_input, typed);
  lv_obj_set_flex_grow(g_input, 1);
  lv_obj_set_style_text_font(g_input, &lv_font_unscii_16, 0);
  lv_obj_set_style_bg_opa(g_input, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(g_input, 0, 0);
  lv_obj_set_style_border_side(g_input, LV_BORDER_SIDE_LEFT, cursor);
  lv_obj_set_style_border_width(g_input, 2, cursor);
  lv_obj_set_style_border_color(g_input, lv_color_hex(theme->primary_color_rgb), cursor);
  lv_obj_set_style_anim_duration(g_input, 500, cursor);
  lv_obj_add_event_cb(g_input, entered, LV_EVENT_READY, NULL);
  lv_obj_add_event_cb(g_input, key_pressed,
                      (lv_event_code_t)((uint32_t)LV_EVENT_KEY | (uint32_t)LV_EVENT_PREPROCESS),
                      NULL);
  lv_group_add_obj(g_group, g_input);
  lv_group_focus_obj(g_input);
  show_text();
}

int main(void) {
  (void)bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_BOUND, 0);
  if (bharat_lvgl_window_open("Terminal", WIDTH, HEIGHT) == NULL) {
    (void)bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_FAILED, -1);
    return 1;
  }
  terminal_commands_init();
  g_group = lv_group_create();
  append("Bharat-OS terminal. Type help for the commands.\n");
  build();
  bharat_lvgl_system_info_start(NULL);
  bharat_lvgl_window_set_group(g_group);
  bharat_lvgl_window_set_events(&(bharat_lvgl_window_events_t){.theme = build});
  (void)lv_timer_handler();
  bharat_lvgl_log("TERMINAL: WINDOW_VISIBLE\n");
  (void)bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_READY, 0);

  bharat_lvgl_window_run();
  bharat_lvgl_log("TERMINAL: CLOSED\n");
  return 0;
}
