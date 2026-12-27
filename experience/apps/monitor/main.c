/* SPDX-License-Identifier: MIT */
/* What the system does now: the load, the memory and the programs. It only shows them, and has no
 * right to end a program. */
#include "bharat/ui/components.h"
#include "bharat_lvgl.h"
#include <bharat/runtime/runtime.h>
#include <bharat/system_info/client.h>
#include <bharat/uapi/bootstrap/service_launch.h>

#define WIDTH 420U
#define HEIGHT 400U

typedef struct {
  lv_obj_t *row, *name, *memory;
} line_t;

static lv_obj_t *g_load, *g_memory, *g_heading;
static line_t g_lines[BH_SYSTEM_INFO_PROGRAMS];
static lv_obj_t *g_list;
static uint32_t g_shown; /* lines */

static void show_line(uint32_t number, const bh_system_program_t *program) {
  line_t *line = &g_lines[number];
  char text[24];

  if (line->row == NULL) {
    line->row = bh_ui_info_row(g_list, "", "");
    line->name = lv_obj_get_child(line->row, 0);
    line->memory = lv_obj_get_child(line->row, 1);
  }
  lv_obj_set_flag(line->row, LV_OBJ_FLAG_HIDDEN, program == NULL);
  if (program != NULL) {
    lv_snprintf(text, sizeof(text), "%u KB", (unsigned)program->memory_kib);
    bh_ui_set_text(line->name, program->name);
    bh_ui_set_text(line->memory, text);
  }
}

static void show_values(void) {
  static bool reported;
  const bh_system_info_view_t *view = bh_system_info_view();
  char text[48];

  if (!view->known) {
    bh_ui_meter_set(g_load, -1, "Not available");
    bh_ui_meter_set(g_memory, -1, "Not available");
    bh_ui_set_text(g_heading, "Programs");
    return;
  }
  lv_snprintf(text, sizeof(text), "%u%% of %u CPU%s", (unsigned)view->load_percent,
              (unsigned)view->cpus, view->cpus == 1U ? "" : "s");
  bh_ui_meter_set(g_load, view->load_known ? (int32_t)view->load_percent : -1,
                  view->load_known ? text : "Measuring");
  lv_snprintf(text, sizeof(text), "%u of %u MB", (unsigned)(view->memory_used_kib / 1024U),
              (unsigned)(view->memory_total_kib / 1024U));
  bh_ui_meter_set(g_memory,
                  view->memory_total_kib != 0U
                      ? (int32_t)((uint64_t)view->memory_used_kib * 100U / view->memory_total_kib)
                      : -1,
                  text);
  lv_snprintf(text, sizeof(text), "Programs: %u", (unsigned)view->program_count);
  bh_ui_set_text(g_heading, text);
  for (uint32_t i = 0; i < view->program_count || i < g_shown; ++i) {
    show_line(i, i < view->program_count ? &view->programs[i] : NULL);
  }
  g_shown = view->program_count;
  if (view->load_known && !reported) {
    reported = true;
    bharat_lvgl_log("MONITOR: VALUES cpus=%u load=%u used=%u total=%u programs=%u\n",
                    (unsigned)view->cpus, (unsigned)view->load_percent,
                    (unsigned)view->memory_used_kib, (unsigned)view->memory_total_kib,
                    (unsigned)view->program_count);
  }
}

static void build(void) {
  lv_obj_t *screen = lv_screen_active();
  lv_obj_t *card;

  lv_obj_clean(screen);
  lv_memzero(g_lines, sizeof(g_lines));
  g_shown = 0;
  bh_ui_style_init(BH_UI_SIZE_NORMAL);
  bh_ui_screen(screen);
  lv_obj_set_flex_flow(screen, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_all(screen, bh_ui_gap(), 0);
  lv_obj_set_style_pad_row(screen, bh_ui_gap(), 0);

  card = bh_ui_card(screen);
  g_load = bh_ui_meter(card, "Processor");
  g_memory = bh_ui_meter(card, "Memory");
  g_heading = bh_ui_label(screen, BH_UI_TEXT_HEADING, "");
  g_list = bh_ui_card(screen);
  lv_obj_set_flex_grow(g_list, 1);
  lv_obj_add_flag(g_list, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(g_list, LV_DIR_VER);
  show_values();
}

int main(void) {
  (void)bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_BOUND, 0);
  if (bharat_lvgl_window_open("Monitor", WIDTH, HEIGHT) == NULL) {
    (void)bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_FAILED, -1);
    return 1;
  }
  build();
  bharat_lvgl_system_info_start(show_values);
  bharat_lvgl_window_set_events(&(bharat_lvgl_window_events_t){.theme = build});
  (void)lv_timer_handler();
  bharat_lvgl_log("MONITOR: WINDOW_VISIBLE\n");
  (void)bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_READY, 0);

  bharat_lvgl_window_run();
  bharat_lvgl_log("MONITOR: CLOSED\n");
  return 0;
}
