/* SPDX-License-Identifier: MIT */
#include "bharat/uapi/display/display_v2.h"
#include "bharat/uapi/system/memory.h"
#include "bharat_display_client.h"
#include "bharat_lvgl.h"
#include "lvgl.h"

/* LVGL draws the changed parts of the screen strip by strip into one buffer. One is
 * enough: the display broker has copied the strip when it answers. */
typedef struct {
  bh_display_lease_handle_t lease;
  bh_gui_buffer_handle_t buffer;
  uint8_t *pixels;
  uint32_t started_ms;
  bool first_frame_shown;
  bool failed;
} bharat_lvgl_disp_ctx_t;

static bharat_lvgl_disp_ctx_t g_display;

static void bharat_lvgl_flush_cb(lv_display_t *disp, const lv_area_t *area,
                                 uint8_t *px_map) {
  bharat_lvgl_disp_ctx_t *ctx = lv_display_get_user_data(disp);
  const bh_client_region_t region = {
      .x = (uint32_t)area->x1,
      .y = (uint32_t)area->y1,
      .width = (uint32_t)lv_area_get_width(area),
      .height = (uint32_t)lv_area_get_height(area),
  };
  const uint32_t stride = lv_draw_buf_width_to_stride(
      region.width, lv_display_get_color_format(disp));
  bh_display_result_t result = BH_DISPLAY_RESULT_BAD_STATE;

  if (px_map == ctx->pixels) {
    result = bh_client_present_region(ctx->lease, ctx->buffer, &region, stride);
  }
  if (result != BH_DISPLAY_RESULT_OK && !ctx->failed) {
    bharat_lvgl_log("[gui] present-failed result=%u\n", (unsigned)result);
    ctx->failed = true;
  }
  if (!ctx->first_frame_shown && !ctx->failed &&
      lv_display_flush_is_last(disp)) {
    ctx->first_frame_shown = true;
    bharat_lvgl_log("[gui] first-frame-presented ms=%u\n",
           (unsigned)(bharat_lvgl_now_ms() - ctx->started_ms));
  }
  lv_display_flush_ready(disp);
}

lv_display_t *bharat_lvgl_display_create(bh_display_lease_handle_t lease,
                                         uint32_t width, uint32_t height) {
  void *pixels = NULL;
  lv_display_t *disp;

  /* At least one row must fit into the buffer */
  if (width == 0 || height == 0 || width > BH_MEMORY_MAX_LENGTH / 4U ||
      g_display.pixels != NULL) {
    return NULL;
  }
  if (bh_client_create_buffer(lease, 0, BH_MEMORY_MAX_LENGTH, &g_display.buffer,
                              &pixels) != BH_DISPLAY_RESULT_OK) {
    return NULL;
  }
  disp = lv_display_create((int32_t)width, (int32_t)height);
  if (disp == NULL) {
    return NULL;
  }
  g_display.lease = lease;
  g_display.pixels = pixels;
  g_display.started_ms = bharat_lvgl_now_ms();
  lv_display_set_user_data(disp, &g_display);
  lv_display_set_flush_cb(disp, bharat_lvgl_flush_cb);
  lv_display_set_buffers(disp, pixels, NULL, BH_MEMORY_MAX_LENGTH,
                         LV_DISPLAY_RENDER_MODE_PARTIAL);
  return disp;
}
