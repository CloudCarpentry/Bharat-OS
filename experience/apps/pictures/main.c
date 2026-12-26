/* SPDX-License-Identifier: MIT */
/* One picture to move, turn and make larger, with fingers, mouse or keyboard. */
#include "bharat/ui/components.h"
#include "bharat/ui/images.h"
#include "bharat_lvgl.h"
#include <bharat/input/us_keyboard.h>
#include <bharat/runtime/runtime.h>
#include <bharat/uapi/bootstrap/service_launch.h>

#define WIDTH 300U
#define HEIGHT 300U
#define SCALE_MIN (LV_SCALE_NONE / 2)
#define SCALE_FIRST (LV_SCALE_NONE * 3 / 2)
#define SCALE_MAX (LV_SCALE_NONE * 6)
#define TURN_ALL 3600 /* tenths of a degree */

typedef struct {
  int32_t x, y; /* from the middle of the area */
  int32_t scale;
  int32_t turn;
} view_t;

static const view_t g_first = {.scale = SCALE_FIRST};
static lv_obj_t *g_area, *g_picture, *g_text;
static lv_group_t *g_group;
static view_t g_view = {.scale = SCALE_FIRST}, g_at_begin;

#define SIDE 96U
#define PALETTE_BYTES (256U * 4U)

/* LVGL reads a picture with a palette line by line, and then it can neither turn it nor change
 * its size. So this is the same picture with a colour for each pixel. */
static const lv_image_dsc_t *unpack(const lv_image_dsc_t *from) {
  static uint32_t pixels[SIDE * SIDE];
  static lv_image_dsc_t picture;
  const uint8_t *numbers = from->data + PALETTE_BYTES;

  LV_ASSERT(from->header.w == SIDE && from->header.h == SIDE &&
            from->header.cf == LV_COLOR_FORMAT_I8);
  for (uint32_t i = 0; i < SIDE * SIDE; ++i) {
    const uint32_t number = numbers[i / SIDE * from->header.stride + i % SIDE];
    lv_memcpy(&pixels[i], from->data + 4U * number, sizeof(pixels[i]));
  }
  picture.header = from->header;
  picture.header.cf = LV_COLOR_FORMAT_ARGB8888;
  picture.header.stride = SIDE * 4U;
  picture.data_size = sizeof(pixels);
  picture.data = (const uint8_t *)pixels;
  return &picture;
}

static void show(view_t view) {
  const int32_t most_x = lv_obj_get_content_width(g_area) / 2;
  const int32_t most_y = lv_obj_get_content_height(g_area) / 2;
  char line[48];

  view.x = LV_CLAMP(-most_x, view.x, most_x);
  view.y = LV_CLAMP(-most_y, view.y, most_y);
  view.scale = LV_CLAMP(SCALE_MIN, view.scale, SCALE_MAX);
  view.turn = (view.turn % TURN_ALL + TURN_ALL) % TURN_ALL;
  g_view = view;
  lv_obj_align(g_picture, LV_ALIGN_CENTER, view.x, view.y);
  lv_image_set_scale(g_picture, (uint32_t)view.scale);
  lv_image_set_rotation(g_picture, view.turn);
  lv_snprintf(line, sizeof(line), "%d %%, turned by %d", (int)(view.scale * 100 / LV_SCALE_NONE),
              (int)(view.turn / 10));
  bh_ui_set_text(g_text, line);
}

static void on_gesture(lv_event_t *event) {
  bharat_lvgl_input_t *input = lv_event_get_param(event);
  view_t view = g_at_begin;

  input->used = true;
  if (input->phase == BHARAT_LVGL_GESTURE_BEGIN) {
    g_at_begin = g_view;
    return;
  }
  view.x += input->moved.x;
  view.y += input->moved.y;
  /* So large that the product fits, whatever the fingers did */
  view.scale = view.scale * LV_MIN(input->scale, 100 * LV_SCALE_NONE) / LV_SCALE_NONE;
  view.turn += input->turn;
  show(view);
  if (input->phase == BHARAT_LVGL_GESTURE_END) {
    bharat_lvgl_log("PICTURES: GESTURE scale=%d turn=%d\n", (int)g_view.scale, (int)g_view.turn);
  }
}

static void on_wheel(lv_event_t *event) {
  bharat_lvgl_input_t *input = lv_event_get_param(event);
  view_t view = g_view;

  input->used = true;
  if (input->sideways) {
    view.turn += 100 * input->notches;
  } else {
    view.scale += view.scale / 8 * input->notches;
  }
  show(view);
}

static void on_button(lv_event_t *event) {
  bharat_lvgl_input_t *input = lv_event_get_param(event);

  input->used = true;
  if (input->button == BH_BUTTON_MIDDLE) {
    show(g_first);
  }
}

/* One finger, or the left button */
static void on_drag(lv_event_t *event) {
  view_t view = g_view;
  lv_point_t moved;

  (void)event;
  lv_indev_get_vect(lv_indev_active(), &moved);
  view.x += moved.x;
  view.y += moved.y;
  show(view);
}

static void on_key(lv_event_t *event) {
  view_t view = g_view;

  switch (lv_event_get_key(event)) {
  case LV_KEY_UP: view.scale += view.scale / 8; break;
  case LV_KEY_DOWN: view.scale -= view.scale / 8; break;
  case LV_KEY_LEFT: view.turn -= 100; break;
  case LV_KEY_RIGHT: view.turn += 100; break;
  case LV_KEY_ESC: view = g_first; break;
  default: return;
  }
  show(view);
}

static void build(void) {
  const bh_ui_theme_t *theme = bh_theme_get_active();
  lv_obj_t *screen = lv_screen_active();

  lv_obj_clean(screen);
  bh_ui_style_init(BH_UI_SIZE_NORMAL);
  bh_ui_screen(screen);
  lv_obj_set_flex_flow(screen, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_all(screen, bh_ui_gap(), 0);
  lv_obj_set_style_pad_row(screen, bh_ui_gap(), 0);

  g_area = lv_obj_create(screen);
  lv_obj_remove_style_all(g_area);
  lv_obj_set_width(g_area, LV_PCT(100));
  lv_obj_set_flex_grow(g_area, 1);
  lv_obj_set_style_bg_opa(g_area, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(g_area, lv_color_hex(theme->surface_color_rgb), 0);
  lv_obj_remove_flag(g_area, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_event_cb(g_area, on_drag, LV_EVENT_PRESSING, NULL);
  lv_obj_add_event_cb(g_area, on_key, LV_EVENT_KEY, NULL);
  lv_obj_add_event_cb(g_area, on_gesture, (lv_event_code_t)bharat_lvgl_events.gesture, NULL);
  lv_obj_add_event_cb(g_area, on_wheel, (lv_event_code_t)bharat_lvgl_events.wheel, NULL);
  lv_obj_add_event_cb(g_area, on_button, (lv_event_code_t)bharat_lvgl_events.button, NULL);
  lv_group_add_obj(g_group, g_area);

  g_picture = lv_image_create(g_area);
  lv_image_set_src(g_picture, unpack(&bh_image_anku_96x96_lvgl_i8));
  g_text = bh_ui_line(screen, BH_UI_TEXT_CAPTION, "");
  lv_obj_update_layout(screen);
  show(g_view);
}

int main(void) {
  (void)bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_BOUND, 0);
  if (bharat_lvgl_window_open("Pictures", WIDTH, HEIGHT) == NULL) {
    (void)bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_FAILED, -1);
    return 1;
  }
  g_group = lv_group_create();
  build();
  bharat_lvgl_window_set_group(g_group);
  bharat_lvgl_window_set_events(&(bharat_lvgl_window_events_t){.theme = build});
  (void)lv_timer_handler();
  bharat_lvgl_log("PICTURES: WINDOW_VISIBLE\n");
  (void)bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_READY, 0);

  bharat_lvgl_window_run();
  bharat_lvgl_log("PICTURES: CLOSED\n");
  return 0;
}
