/* What the events of the input service become in LVGL, with the adapter of the real system. */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "bharat_lvgl.h"

static bh_input_service_event_t g_events[64];
static int g_first, g_count, g_observed, g_clicks;
static uint32_t g_keys[8], g_key_count;

int bh_input_client_drain(bh_input_service_event_t *out, int max) {
    int count = 0;
    while (count < max && g_first < g_count) out[count++] = g_events[g_first++];
    return count;
}
void bh_lvgl_input_observed(void) { ++g_observed; }

static void event(uint16_t type, uint16_t code, int32_t value) {
    if (g_first == g_count) g_first = g_count = 0;
    g_events[g_count++] = (bh_input_service_event_t){.type = type, .code = code, .value = value};
}
static void read_all(lv_indev_t *device) { for (int i = 0; i < 8; ++i) lv_indev_read(device); }
static void flush(lv_display_t *display, const lv_area_t *area, uint8_t *pixels) {
    (void)area;
    (void)pixels;
    lv_display_flush_ready(display);
}
static void clicked(lv_event_t *e) { (void)e; ++g_clicks; }
static void key(lv_event_t *e) { g_keys[g_key_count++ % 8U] = lv_event_get_key(e); }

static void type(lv_indev_t *keyboard, uint16_t code) {
    event(1U, code, 1);
    event(1U, code, 0);
    read_all(keyboard);
}

int main(void) {
    static uint8_t strip[800 * 4 * 10];
    lv_init();
    lv_display_t *display = lv_display_create(800, 400);
    lv_display_set_flush_cb(display, flush);
    lv_display_set_buffers(display, strip, NULL, sizeof(strip), LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_obj_t *button = lv_button_create(lv_screen_active());
    lv_obj_set_pos(button, 700, 300);
    lv_obj_set_size(button, 50, 50);
    lv_obj_remove_flag(button, LV_OBJ_FLAG_PRESS_LOCK); /* leaving it cancels the press */
    lv_obj_add_event_cb(button, clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(button, key, LV_EVENT_KEY, NULL);
    lv_obj_t *other = lv_button_create(lv_screen_active());
    lv_group_t *group = lv_group_create();
    lv_group_add_obj(group, button);
    lv_group_add_obj(group, other);
    lv_indev_t *pointer = bharat_lvgl_pointer_create();
    lv_indev_t *keyboard = bharat_lvgl_keyboard_create();
    lv_indev_set_group(keyboard, group);
    lv_obj_update_layout(lv_screen_active());

    lv_point_t at;
    read_all(pointer);

    /* A mouse: a press and its release in one answer are a click */
    event(2U, 0U, 320);
    event(2U, 1U, 120);
    event(1U, 0x110U, 1);
    event(1U, 0x110U, 0);
    read_all(pointer);
    lv_indev_get_point(pointer, &at);
    assert(at.x == 720 && at.y == 320 && g_clicks == 1 && g_observed > 0);
    assert(lv_obj_get_child_count(lv_layer_sys()) == 0U); /* the display broker draws the arrow */

    /* It stays on the screen */
    event(2U, 0U, INT32_MAX);
    event(2U, 1U, INT32_MIN);
    read_all(pointer);
    lv_indev_get_point(pointer, &at);
    assert(at.x == 799 && at.y == 0);

    /* A tablet, pressed at one place and released at another one: no click */
    event(3U, 0U, BH_INPUT_ABSOLUTE_MAX * 9 / 10);
    event(3U, 1U, BH_INPUT_ABSOLUTE_MAX * 8 / 10);
    event(1U, 0x110U, 1);
    event(3U, 0U, 0);
    event(1U, 0x110U, 0);
    read_all(pointer);
    lv_indev_get_point(pointer, &at);
    assert(at.x == 0 && at.y == 319 && g_clicks == 1);

    /* Tab goes on, with shift back, and Enter presses */
    assert(lv_group_get_focused(group) == button);
    event(1U, 15U, 1);
    event(1U, 15U, 0);
    read_all(keyboard);
    assert(lv_group_get_focused(group) == other);
    event(1U, 42U, 1);
    event(1U, 15U, 1);
    event(1U, 15U, 0);
    event(1U, 42U, 0);
    read_all(keyboard);
    assert(lv_group_get_focused(group) == button);
    event(1U, 28U, 1);
    event(1U, 28U, 0);
    read_all(keyboard);
    assert(g_clicks == 2);

    /* Two keys in one answer, a repeat of the device, and a key without a meaning */
    g_key_count = 0U;
    event(1U, 106U, 1);
    event(1U, 106U, 2);
    event(1U, 106U, 0);
    event(1U, 30U, 1);
    event(1U, 1U, 1);
    event(1U, 1U, 0);
    read_all(keyboard);
    assert(g_key_count == 2U && g_keys[0] == LV_KEY_RIGHT && g_keys[1] == LV_KEY_ESC);

    /* The same keys write into a text area, and Tab still leaves it */
    lv_obj_t *text = lv_textarea_create(lv_screen_active());
    lv_group_add_obj(group, text);
    lv_group_focus_obj(text);
    static const uint16_t keys[] = {35U, 23U, 57U, 53U, 3U, 14U, 28U, 43U, 41U, 96U, 105U, 111U};
    event(1U, 42U, 1);
    type(keyboard, 35U);
    type(keyboard, 53U);
    type(keyboard, 40U);
    event(1U, 42U, 0);
    for (unsigned i = 0; i < sizeof(keys) / sizeof(keys[0]); ++i) type(keyboard, keys[i]);
    assert(strcmp(lv_textarea_get_text(text), "H?\"hi /\n\\`") == 0);
    type(keyboard, 102U); /* Home */
    type(keyboard, 2U);
    type(keyboard, 107U); /* End */
    type(keyboard, 11U);
    assert(strcmp(lv_textarea_get_text(text), "1H?\"hi /\n\\`0") == 0);
    type(keyboard, 15U);
    assert(lv_group_get_focused(group) != text);
    puts("Mouse, tablet and keyboard reach LVGL");
    return 0;
}
