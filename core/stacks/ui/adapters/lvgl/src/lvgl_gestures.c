/* SPDX-License-Identifier: MIT */
/* LVGL knows one pointer. The wheel, the other buttons and a second finger become events of
 * their own here, and scroll when no object wants them. */
#include "lvgl_gestures.h"

#define WHEEL_STEP 60 /* pixels for each notch */
#define NOTCHES_MAX 100
#define NEAR 8 /* closer fingers say nothing about size and angle */

bharat_lvgl_event_ids_t bharat_lvgl_events;

static struct {
    lv_obj_t *object; /* the one that uses the gesture, or NULL: it scrolls */
    lv_obj_t *scrolled;
    lv_point_t start, last; /* the middle between the fingers */
    int32_t distance, angle; /* at the start */
    int32_t scale, turn;
    bool active;
} g_gesture;

void bh_gestures_init(void) {
    if (bharat_lvgl_events.wheel != 0U) return;
    bharat_lvgl_events.wheel = lv_event_register_id();
    bharat_lvgl_events.button = lv_event_register_id();
    bharat_lvgl_events.gesture = lv_event_register_id();
}

static lv_obj_t *object_at(lv_point_t at) {
    lv_obj_t *found = lv_indev_search_obj(lv_layer_top(), &at);
    return found != NULL ? found : lv_indev_search_obj(lv_screen_active(), &at);
}

/* The first object that uses the event, from this one up to the screen. An object may be
 * deleted by its own event, and then the search ends. */
static lv_obj_t *offer(lv_obj_t *object, uint32_t event, bharat_lvgl_input_t *input) {
    while (object != NULL) {
        lv_obj_t *parent = lv_obj_get_parent(object);
        const lv_result_t result = lv_obj_send_event(object, (lv_event_code_t)event, input);
        if (input->used) return result == LV_RESULT_OK ? object : NULL;
        if (result != LV_RESULT_OK) return NULL;
        object = parent;
    }
    return NULL;
}

static bool can_scroll(lv_obj_t *object, int32_t dx, int32_t dy) {
    if (!lv_obj_has_flag(object, LV_OBJ_FLAG_SCROLLABLE)) return false;
    return (dy > 0 && lv_obj_get_scroll_top(object) > 0) ||
           (dy < 0 && lv_obj_get_scroll_bottom(object) > 0) ||
           (dx > 0 && lv_obj_get_scroll_left(object) > 0) ||
           (dx < 0 && lv_obj_get_scroll_right(object) > 0);
}

/* Returns the object that moved, or NULL if there is nothing more in this direction */
static lv_obj_t *scroll(lv_obj_t *object, int32_t dx, int32_t dy) {
    while (object != NULL && !can_scroll(object, dx, dy)) object = lv_obj_get_parent(object);
    if (object != NULL) lv_obj_scroll_by_bounded(object, dx, dy, LV_ANIM_OFF);
    return object;
}

void bh_gestures_wheel(lv_point_t at, bool sideways, int32_t notches) {
    notches = LV_CLAMP(-NOTCHES_MAX, notches, NOTCHES_MAX);
    bharat_lvgl_input_t input = {.at = at, .notches = notches, .sideways = sideways};
    lv_obj_t *object = object_at(at);
    (void)offer(object, bharat_lvgl_events.wheel, &input);
    if (input.used || !lv_obj_is_valid(object)) return;
    (void)scroll(object, sideways ? -notches * WHEEL_STEP : 0, sideways ? 0 : notches * WHEEL_STEP);
}

void bh_gestures_button(lv_point_t at, uint16_t button) {
    bharat_lvgl_input_t input = {.at = at, .button = button};
    (void)offer(object_at(at), bharat_lvgl_events.button, &input);
}

static lv_point_t middle(lv_point_t a, lv_point_t b) {
    return (lv_point_t){(a.x + b.x) / 2, (a.y + b.y) / 2};
}

static int32_t distance(lv_point_t a, lv_point_t b) {
    const int32_t x = b.x - a.x, y = b.y - a.y;
    return lv_sqrt32((uint32_t)(x * x + y * y));
}

/* In tenths of a degree, clockwise as LVGL turns pictures. lv_atan2() counts whole degrees
 * from the y axis to the x axis. */
static int32_t angle(lv_point_t a, lv_point_t b) { return -10 * (int32_t)lv_atan2(b.x - a.x, b.y - a.y); }

static bool tell(bharat_lvgl_gesture_phase_t phase) {
    bharat_lvgl_input_t input = {
        .phase = phase, .at = g_gesture.last, .scale = g_gesture.scale, .turn = g_gesture.turn,
        .moved = {g_gesture.last.x - g_gesture.start.x, g_gesture.last.y - g_gesture.start.y}};
    if (phase == BHARAT_LVGL_GESTURE_BEGIN) {
        g_gesture.object = offer(object_at(g_gesture.start), bharat_lvgl_events.gesture, &input);
    } else if (g_gesture.object != NULL && lv_obj_is_valid(g_gesture.object)) {
        (void)lv_obj_send_event(g_gesture.object, (lv_event_code_t)bharat_lvgl_events.gesture, &input);
    }
    return input.used;
}

void bh_gestures_begin(lv_point_t a, lv_point_t b) {
    g_gesture.active = true;
    g_gesture.start = g_gesture.last = middle(a, b);
    g_gesture.distance = distance(a, b);
    g_gesture.angle = angle(a, b);
    g_gesture.scale = LV_SCALE_NONE;
    g_gesture.turn = 0;
    g_gesture.scrolled = tell(BHARAT_LVGL_GESTURE_BEGIN) ? NULL : object_at(g_gesture.start);
}

void bh_gestures_move(lv_point_t a, lv_point_t b) {
    if (!g_gesture.active) return;
    const lv_point_t before = g_gesture.last;
    const int32_t now = distance(a, b);
    g_gesture.last = middle(a, b);
    if (g_gesture.scrolled != NULL) {
        if (lv_obj_is_valid(g_gesture.scrolled))
            (void)scroll(g_gesture.scrolled, g_gesture.last.x - before.x, g_gesture.last.y - before.y);
        return;
    }
    if (now >= NEAR && g_gesture.distance >= NEAR) {
        g_gesture.scale = now * LV_SCALE_NONE / g_gesture.distance;
        /* The shorter way around: -1800 to 1799 */
        g_gesture.turn = (angle(a, b) - g_gesture.angle + 3 * 3600 + 1800) % 3600 - 1800;
    }
    (void)tell(BHARAT_LVGL_GESTURE_MOVE);
}

void bh_gestures_end(void) {
    if (!g_gesture.active) return;
    if (g_gesture.scrolled == NULL) (void)tell(BHARAT_LVGL_GESTURE_END);
    g_gesture.active = false;
    g_gesture.object = g_gesture.scrolled = NULL;
}
