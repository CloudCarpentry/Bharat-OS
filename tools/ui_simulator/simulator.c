/* SPDX-License-Identifier: MIT */
#include "simulated_windows.h"
#include "simulator.h"

#include "bharat/ui/images.h"
#include "bharat/ui/theme.h"
#include "bharat/ui/tiny_ui.h"
#include "bharat/uapi/boot/boot_events.h"
#include "bharat_shell.h"
#include "lvgl.h"
#include "png.h"

#include <stdlib.h>
#include <string.h>

#define STEP_MS 10U
#define STRIP_PARTS 10U /* LVGL draws the screen in strips, as with a small shared buffer */

const char *const bh_sim_screen_names[] = {"splash", "home", "system", "devices", "diagnostics",
                                           "settings", "recovery", NULL};

static const bh_sim_profile_t *profile;
static uint32_t width, height;
static uint32_t *screen;
static uint8_t *strip;
static bh_sim_counters_t counters;
static lv_display_t *display;
static bharat_tiny_ui_state_t tiny;
static uint8_t *tiny_pixels;
static struct {
    lv_point_t point;
    bool pressed;
    uint32_t key;
    bool key_pressed;
    int16_t wheel;
} input;

static void flush(lv_display_t *disp, const lv_area_t *area, uint8_t *pixels) {
    const uint32_t columns = (uint32_t)lv_area_get_width(area);
    const lv_color_format_t format = lv_display_get_color_format(disp);
    const uint32_t stride = lv_draw_buf_width_to_stride(columns, format);
    for (int32_t y = area->y1; y <= area->y2; ++y, pixels += stride) {
        uint32_t *to = screen + (size_t)y * width + (size_t)area->x1;
        if (format != LV_COLOR_FORMAT_RGB565) {
            memcpy(to, pixels, columns * sizeof(*to));
            continue;
        }
        for (uint32_t x = 0; x < columns; ++x) {
            const uint32_t v = pixels[x * 2U] | (uint32_t)pixels[x * 2U + 1U] << 8;
            const uint32_t r = v >> 11, g = v >> 5 & 0x3FU, b = v & 0x1FU;
            to[x] = (r << 3 | r >> 2) << 16 | (g << 2 | g >> 4) << 8 | (b << 3 | b >> 2);
        }
    }
    counters.draws++;
    counters.pixels += lv_area_get_size(area);
    lv_display_flush_ready(disp);
}

static void read_pointer(lv_indev_t *indev, lv_indev_data_t *data) {
    (void)indev;
    data->point = input.point;
    data->state = input.pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

static void read_key(lv_indev_t *indev, lv_indev_data_t *data) {
    (void)indev;
    data->key = input.key;
    data->state = input.key_pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

static void read_wheel(lv_indev_t *indev, lv_indev_data_t *data) {
    (void)indev;
    data->enc_diff = input.wheel;
    input.wheel = 0;
}

static void open_lvgl(void) {
    if (display == NULL) {
        display = lv_display_create((int32_t)width, (int32_t)height);
        lv_display_set_flush_cb(display, flush);
        lv_indev_t *indev = lv_indev_create();
        lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
        lv_indev_set_read_cb(indev, read_pointer);
    } else {
        lv_display_set_resolution(display, (int32_t)width, (int32_t)height);
    }
    const lv_color_format_t format =
        profile->format == BH_SIM_RGB565 ? LV_COLOR_FORMAT_RGB565 : LV_COLOR_FORMAT_XRGB8888;
    const uint32_t size =
        lv_draw_buf_width_to_stride(width, format) * ((height + STRIP_PARTS - 1U) / STRIP_PARTS);
    strip = realloc(strip, size);
    lv_display_set_color_format(display, format);
    lv_display_set_buffers(display, strip, NULL, size, LV_DISPLAY_RENDER_MODE_PARTIAL);
    bh_shell_set_round(profile->round);

    bh_sim_windows_start(profile->windows);

    static bool keys_connected;
    bh_shell_start();
    if (!keys_connected) {
        lv_indev_t *keyboard = lv_indev_create();
        lv_indev_set_type(keyboard, LV_INDEV_TYPE_KEYPAD);
        lv_indev_set_read_cb(keyboard, read_key);
        lv_indev_set_group(keyboard, bh_shell_navigation_group());
        lv_indev_t *wheel = lv_indev_create();
        lv_indev_set_type(wheel, LV_INDEV_TYPE_ENCODER);
        lv_indev_set_read_cb(wheel, read_wheel);
        lv_indev_set_group(wheel, bh_shell_navigation_group());
        keys_connected = true;
    }
}

static void draw_tiny(void) {
    static bh_boot_event_snapshot_t events;
    const bharat_tiny_fb_t frame = {.width_px = width, .height_px = height, .stride_bytes = width,
                                    .pixel_format = BHARAT_UI_PIXEL_FMT_MONO8, .pixels = tiny_pixels};
    bh_boot_events_get_snapshot(&events);
    if (events.count > 0U) {
        const bh_boot_event_record_t *last = &events.events[events.count - 1U];
        tiny.status = last->message;
        if (last->stage == BH_BOOT_STAGE_FAILURE) {
            tiny.page = BHARAT_UI_PAGE_RECOVERY;
        } else {
            tiny.progress_percent = (uint8_t)((uint32_t)last->stage * 100U / BH_BOOT_STAGE_READY);
        }
    }
    bharat_tiny_ui_render(&frame, &tiny);
    for (size_t i = 0; i < (size_t)width * height; ++i) screen[i] = tiny_pixels[i] != 0U ? 0xFFFFFFU : 0U;
}

bool bh_sim_open(const bh_sim_profile_t *new_profile, uint32_t new_width, uint32_t new_height,
                 bh_sim_scenario_t scenario) {
    if (!lv_is_initialized()) lv_init();
    profile = new_profile;
    width = new_width != 0U ? new_width : profile->width;
    height = new_height != 0U ? new_height : profile->height;
    free(screen);
    screen = calloc((size_t)width * height, sizeof(*screen));
    if (screen == NULL) return false;
    bh_sim_data_start(scenario, profile->battery);
    if (profile->format == BH_SIM_MONO1) {
        free(tiny_pixels);
        tiny_pixels = calloc(width, height);
        bharat_tiny_ui_init(&tiny, false);
        tiny.logo = &bh_image_logo_monochrome_32x32_mono1;
        if (tiny_pixels == NULL) return false;
        draw_tiny();
        return true;
    }
    open_lvgl();
    return strip != NULL;
}

void bh_sim_run(uint32_t milliseconds) {
    for (uint32_t past = 0; past < milliseconds; past += STEP_MS) {
        lv_tick_inc(STEP_MS);
        if (profile->format != BH_SIM_MONO1) (void)lv_timer_handler();
    }
    if (profile->format == BH_SIM_MONO1) draw_tiny();
}

const uint32_t *bh_sim_screen(uint32_t *out_width, uint32_t *out_height) {
    if (profile->round) {
        for (uint32_t y = 0; y < height; ++y) {
            for (uint32_t x = 0; x < width; ++x) {
                /* Twice the distance from the middle, compared with the ellipse */
                const int64_t dx = 2 * (int64_t)x + 1 - width, dy = 2 * (int64_t)y + 1 - height;
                const int64_t w = width, h = height;
                if (dx * dx * h * h + dy * dy * w * w > w * w * h * h) screen[(size_t)y * width + x] = 0U;
            }
        }
    }
    *out_width = width;
    *out_height = height;
    return screen;
}

bool bh_sim_capture(const char *path) {
    uint32_t w, h;
    const uint32_t *pixels = bh_sim_screen(&w, &h);
    return bh_png_write(path, pixels, w, h);
}

bh_sim_counters_t bh_sim_counters(void) {
    return counters;
}

void bh_sim_pointer(int32_t x, int32_t y, bool pressed) {
    input.point.x = x;
    input.point.y = y;
    input.pressed = pressed;
}

void bh_sim_key(uint32_t lvgl_key, bool pressed) {
    if (profile->format == BH_SIM_MONO1) {
        bharat_ui_input_action_t action = BHARAT_UI_INPUT_NONE;
        if (lvgl_key == LV_KEY_NEXT || lvgl_key == LV_KEY_RIGHT || lvgl_key == LV_KEY_DOWN) action = BHARAT_UI_INPUT_NEXT;
        if (lvgl_key == LV_KEY_PREV || lvgl_key == LV_KEY_LEFT || lvgl_key == LV_KEY_UP) action = BHARAT_UI_INPUT_PREV;
        if (lvgl_key == LV_KEY_ESC) action = BHARAT_UI_INPUT_BACK;
        if (pressed) bharat_tiny_ui_apply_input(&tiny, action);
        return;
    }
    input.key = lvgl_key;
    input.key_pressed = pressed;
}

void bh_sim_wheel(int32_t steps) {
    input.wheel = (int16_t)(input.wheel + steps);
}

void bh_sim_tap(int32_t x, int32_t y) {
    bh_sim_pointer(x, y, true);
    bh_sim_run(100);
    bh_sim_pointer(x, y, false);
    bh_sim_run(100);
}

void bh_sim_type(uint32_t lvgl_key) {
    bh_sim_key(lvgl_key, true);
    bh_sim_run(100);
    bh_sim_key(lvgl_key, false);
    bh_sim_run(100);
}

bool bh_sim_show(const char *name) {
    int found = -1;
    for (int i = 0; bh_sim_screen_names[i] != NULL; ++i) {
        if (strcmp(bh_sim_screen_names[i], name) == 0) found = i;
    }
    if (found < 0) return false;
    if (profile->format == BH_SIM_MONO1) {
        bh_sim_run(found == BH_SHELL_SCREEN_SPLASH ? 500 : 2000);
        if (found == BH_SHELL_SCREEN_RECOVERY) tiny.page = BHARAT_UI_PAGE_RECOVERY;
        if (found == BH_SHELL_SCREEN_DIAGNOSTICS) tiny.page = BHARAT_UI_PAGE_DIAGNOSTICS;
        draw_tiny();
        return found == BH_SHELL_SCREEN_SPLASH || found == BH_SHELL_SCREEN_LAUNCHER ||
               found == BH_SHELL_SCREEN_RECOVERY || found == BH_SHELL_SCREEN_DIAGNOSTICS;
    }
    if (found == BH_SHELL_SCREEN_SPLASH) {
        bh_sim_run(600);
        return true;
    }
    for (int i = 0; i < 500 && bh_shell_current_screen() == BH_SHELL_SCREEN_SPLASH; ++i) bh_sim_run(STEP_MS);
    (void)bh_shell_navigate((bh_shell_screen_id_t)found);
    bh_sim_run(200);
    return bh_shell_current_screen() == (bh_shell_screen_id_t)found;
}
