/* What the events of the input service become in LVGL, with the adapter of the real system. */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "bharat_lvgl.h"
#include <bharat/input/us_keyboard.h>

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

static void finger(uint32_t number, int32_t x, int32_t y) { /* on a screen of 800 x 400 */
    event(BH_INPUT_EVENT_TOUCH, BH_INPUT_TOUCH_CODE(number, BH_INPUT_TOUCH_X), (x * BH_INPUT_ABSOLUTE_MAX + 798) / 799);
    event(BH_INPUT_EVENT_TOUCH, BH_INPUT_TOUCH_CODE(number, BH_INPUT_TOUCH_Y), (y * BH_INPUT_ABSOLUTE_MAX + 398) / 399);
}
static void down(uint32_t number, int32_t x, int32_t y) {
    finger(number, x, y);
    event(BH_INPUT_EVENT_TOUCH, BH_INPUT_TOUCH_CODE(number, BH_INPUT_TOUCH_DOWN), 1);
}
static void up(uint32_t number) { event(BH_INPUT_EVENT_TOUCH, BH_INPUT_TOUCH_CODE(number, BH_INPUT_TOUCH_DOWN), 0); }

static bharat_lvgl_input_t g_last;
static int g_begins, g_ends, g_wheels, g_buttons;
static bool g_deletes;
static void on_input(lv_event_t *e) {
    bharat_lvgl_input_t *input = lv_event_get_param(e);
    const uint32_t code = lv_event_get_code(e);
    input->used = true;
    g_last = *input;
    if (code == bharat_lvgl_events.wheel) ++g_wheels;
    if (code == bharat_lvgl_events.button) ++g_buttons;
    if (code == bharat_lvgl_events.gesture) {
        g_begins += input->phase == BHARAT_LVGL_GESTURE_BEGIN;
        g_ends += input->phase == BHARAT_LVGL_GESTURE_END;
    }
    if (g_deletes) lv_obj_delete(lv_event_get_target_obj(e));
}

static void check_touch(lv_indev_t *pointer, lv_obj_t *button) {
    /* A tap is a click, and one that ends somewhere else is not */
    g_clicks = 0;
    down(0U, 720, 320);
    up(0U);
    read_all(pointer);
    assert(g_clicks == 1);
    down(0U, 720, 320);
    finger(0U, 100, 100);
    up(0U);
    read_all(pointer);
    assert(g_clicks == 1);
    /* Neither is one that becomes a gesture, and the button does not stay pressed */
    down(0U, 720, 320);
    read_all(pointer);
    assert(lv_obj_has_state(button, LV_STATE_PRESSED));
    down(1U, 100, 100);
    read_all(pointer);
    assert(!lv_obj_has_state(button, LV_STATE_PRESSED));
    up(1U);
    finger(0U, 722, 320);
    up(0U);
    read_all(pointer);
    assert(g_clicks == 1);
    down(4U, 720, 320); /* any finger can be the first one */
    up(4U);
    read_all(pointer);
    assert(g_clicks == 2);

    /* Pinch and turn */
    lv_obj_t *picture = lv_obj_create(lv_screen_active());
    lv_obj_set_pos(picture, 0, 0);
    lv_obj_set_size(picture, 400, 250);
    lv_obj_add_event_cb(picture, on_input, (lv_event_code_t)bharat_lvgl_events.wheel, NULL);
    lv_obj_add_event_cb(picture, on_input, (lv_event_code_t)bharat_lvgl_events.button, NULL);
    lv_obj_add_event_cb(picture, on_input, (lv_event_code_t)bharat_lvgl_events.gesture, NULL);
    lv_obj_t *inside = lv_obj_create(picture); /* it does not want them, so they go to its parent */
    lv_obj_set_size(inside, 300, 200);
    lv_obj_update_layout(lv_screen_active());
    down(0U, 100, 100);
    down(1U, 200, 100);
    down(2U, 300, 10); /* a third finger does nothing */
    read_all(pointer);
    assert(g_begins == 1 && g_last.at.x == 150 && g_last.at.y == 100 && g_last.scale == LV_SCALE_NONE);
    finger(1U, 300, 100);
    read_all(pointer);
    assert(g_last.phase == BHARAT_LVGL_GESTURE_MOVE && g_last.scale == 2 * LV_SCALE_NONE &&
           g_last.turn == 0 && g_last.moved.x == 50 && g_last.moved.y == 0);
    finger(1U, 100, 200);
    read_all(pointer);
    assert(g_last.scale == LV_SCALE_NONE && g_last.turn == 900); /* clockwise */
    finger(1U, 100, 101); /* so close that the angle says nothing */
    finger(1U, 100, 0);
    read_all(pointer);
    assert(g_last.turn == -900);
    up(0U);
    read_all(pointer);
    assert(g_ends == 1 && g_last.phase == BHARAT_LVGL_GESTURE_END && g_last.turn == -900);
    /* The finger that stayed can go on with a new one */
    up(2U);
    down(0U, 200, 0);
    read_all(pointer);
    assert(g_begins == 2);
    up(0U);
    up(1U);
    read_all(pointer);
    assert(g_ends == 2 && g_clicks == 2);

    /* Wheel and right button */
    event(3U, 0U, 0);
    event(3U, 1U, 0);
    event(2U, BH_INPUT_AXIS_WHEEL, 3);
    event(1U, BH_BUTTON_RIGHT, 1);
    event(1U, BH_BUTTON_RIGHT, 0);
    read_all(pointer);
    assert(g_wheels == 1 && g_buttons == 1 && g_last.button == BH_BUTTON_RIGHT && g_clicks == 2);

    /* What an object does not use scrolls the list that it is in, up to its end */
    lv_obj_t *list = lv_obj_create(lv_screen_active());
    lv_obj_set_pos(list, 0, 0);
    lv_obj_set_size(list, 300, 200);
    lv_obj_t *content = lv_obj_create(list);
    lv_obj_set_size(content, 100, 1000);
    lv_obj_update_layout(lv_screen_active());
    const int32_t all = lv_obj_get_scroll_bottom(list);
    event(3U, 0U, 6000);
    event(3U, 1U, 20000);
    event(2U, BH_INPUT_AXIS_WHEEL, -1);
    read_all(pointer);
    assert(lv_obj_get_scroll_y(list) > 0 && lv_obj_get_scroll_y(list) < all && g_wheels == 1);
    event(2U, BH_INPUT_AXIS_WHEEL, INT32_MIN);
    read_all(pointer);
    assert(lv_obj_get_scroll_y(list) == all);
    const int32_t before = lv_obj_get_scroll_y(list);
    down(0U, 50, 50);
    down(1U, 90, 50);
    finger(0U, 50, 80);
    finger(1U, 90, 80);
    up(0U);
    up(1U);
    read_all(pointer);
    assert(lv_obj_get_scroll_y(list) == before - 30 && g_begins == 2);
    lv_obj_delete(list);

    /* An object that its own event deletes */
    g_deletes = true;
    down(0U, 50, 50);
    down(1U, 90, 50);
    finger(1U, 95, 50);
    up(0U);
    up(1U);
    read_all(pointer);
    assert(g_begins == 3 && g_ends == 2);
    g_deletes = false;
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
    /* A letter with Ctrl is not text, and the broker learns if there is something to write to */
    assert(!bh_lvgl_wants_text());
    lv_group_focus_obj(text);
    assert(bh_lvgl_wants_text());
    event(1U, BH_KEY_LEFT_CTRL, 1);
    type(keyboard, 35U);
    event(1U, BH_KEY_LEFT_CTRL, 0);
    type(keyboard, 35U);
    assert(strcmp(lv_textarea_get_text(text), "1H?\"hi /\n\\`0h") == 0);
    lv_obj_delete(text);

    check_touch(pointer, button);
    puts("Mouse, tablet, keyboard and fingers reach LVGL");
    return 0;
}
