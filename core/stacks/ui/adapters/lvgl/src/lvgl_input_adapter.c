/* SPDX-License-Identifier: MIT */
#include "bharat_lvgl.h"

#include <bharat/input/us_keyboard.h>
#include "lvgl_gestures.h"

#define QUEUE_LENGTH 32U /* a power of two */

/* LVGL reads one state at a time. A press and its release can come together, and both
 * must be seen, so the states wait here. */
typedef struct {
    int32_t x, y; /* pointer */
    uint32_t key; /* keyboard */
    bool pressed;
    bool cancelled; /* the press ends without a click */
} state_t;

typedef struct {
    state_t states[QUEUE_LENGTH];
    uint32_t first, count;
    state_t last; /* what LVGL saw last */
} state_queue_t;

static state_queue_t g_pointer, g_keyboard;
static state_t g_position; /* the pointer after every event so far */
static bool g_shift[2];
static uint32_t g_other_modifiers; /* one bit for each Ctrl, Alt and Super that is down */
static lv_indev_t *g_keyboard_device;

/* One finger is the pointer. With a second one it is a gesture until all are lifted. */
static struct {
    struct {
        int32_t x, y;
        bool down;
    } fingers[BH_INPUT_TOUCH_FINGERS];
    uint32_t down;         /* how many */
    uint32_t first;        /* the finger that is the pointer, or the first one of the gesture */
    uint32_t second;
    bool several, gesture; /* there was a second finger; both are still down */
} g_touch;

static void push(state_queue_t *queue, state_t state, bool replaces_last) {
    if (queue->count != 0U && (replaces_last || queue->count == QUEUE_LENGTH)) {
        queue->states[(queue->first + queue->count - 1U) % QUEUE_LENGTH] = state;
        return;
    }
    queue->states[(queue->first + queue->count) % QUEUE_LENGTH] = state;
    ++queue->count;
}

static void push_press(bool pressed, bool cancelled) {
    g_position.pressed = pressed;
    state_t state = g_position;
    state.cancelled = cancelled;
    push(&g_pointer, state, false);
}

static bool pop(state_queue_t *queue) {
    if (queue->count == 0U) return false;
    queue->last = queue->states[queue->first];
    queue->first = (queue->first + 1U) % QUEUE_LENGTH;
    --queue->count;
    return true;
}

static int32_t clamp_axis(int64_t value, int32_t size) {
    return value < 0 ? 0 : value >= size ? size - 1 : (int32_t)value;
}

static int32_t to_pixel(int32_t value, int32_t size) {
    return clamp_axis((int64_t)value * (size - 1) / BH_INPUT_ABSOLUTE_MAX, size);
}

/* Movement between two changes of the button needs only its last position */
static void move_to(int32_t x, int32_t y) {
    const bool since_button = g_pointer.count != 0U &&
        g_pointer.states[(g_pointer.first + g_pointer.count - 1U) % QUEUE_LENGTH].pressed ==
            g_position.pressed &&
        (g_pointer.count > 1U
             ? g_pointer.states[(g_pointer.first + g_pointer.count - 2U) % QUEUE_LENGTH].pressed
             : g_pointer.last.pressed) == g_position.pressed;
    g_position.x = x;
    g_position.y = y;
    push(&g_pointer, g_position, since_button);
}

/* True if the keys go to something that takes text */
bool bh_lvgl_wants_text(void) {
    lv_group_t *group = g_keyboard_device != NULL ? lv_indev_get_group(g_keyboard_device) : NULL;
    lv_obj_t *focused = group != NULL ? lv_group_get_focused(group) : NULL;
    return focused != NULL && lv_obj_is_editable(focused);
}

/* True if LVGL has to look at the devices again without a new event: something is pressed, which
 * can become a long press, or a state is left that it has not seen */
bool bh_lvgl_input_is_busy(void) {
    return g_pointer.count != 0U || g_keyboard.count != 0U || g_pointer.last.pressed ||
           g_keyboard.last.pressed || g_touch.down != 0U;
}

static uint32_t translate_text(uint16_t code) {
    switch (code) {
    case BH_KEY_BACKSPACE: return LV_KEY_BACKSPACE;
    case BH_KEY_DELETE: return LV_KEY_DEL;
    case BH_KEY_HOME: return LV_KEY_HOME;
    case BH_KEY_END: return LV_KEY_END;
    default: break;
    }
    /* With Ctrl, Alt or Super a letter is a shortcut, and not text */
    if (g_other_modifiers != 0U) return 0U;
    return (uint8_t)bh_us_keyboard_character(code, g_shift[0] || g_shift[1]);
}

static uint32_t translate_key(uint16_t code) {
    switch (code) {
    case BH_KEY_TAB: return g_shift[0] || g_shift[1] ? LV_KEY_PREV : LV_KEY_NEXT;
    case BH_KEY_RETURN:
    case BH_KEY_KEYPAD_ENTER:
    case BH_KEY_SPACE: return LV_KEY_ENTER;
    case BH_KEY_ESCAPE:
    case BH_KEY_BACKSPACE: return LV_KEY_ESC;
    case BH_KEY_UP: return LV_KEY_UP;
    case BH_KEY_DOWN: return LV_KEY_DOWN;
    case BH_KEY_LEFT: return LV_KEY_LEFT;
    case BH_KEY_RIGHT: return LV_KEY_RIGHT;
    default: return 0U;
    }
}

/* The bit of a key in g_other_modifiers, or 0 */
static uint32_t other_modifier(uint16_t code) {
    static const uint8_t codes[] = {BH_KEY_LEFT_CTRL, BH_KEY_RIGHT_CTRL, BH_KEY_LEFT_ALT,
                                    BH_KEY_RIGHT_ALT, BH_KEY_LEFT_SUPER, BH_KEY_RIGHT_SUPER};
    for (uint32_t i = 0; i < sizeof(codes); ++i)
        if (code == codes[i]) return 1U << i;
    return 0U;
}

static bool take_key(uint16_t code, int32_t value) {
    if (code == BH_BUTTON_LEFT || code == BH_BUTTON_TOUCH) {
        push_press(value != 0, false);
        return true;
    }
    if (code > BH_BUTTON_LEFT && code <= BH_BUTTON_LAST) {
        if (value == 1) bh_gestures_button((lv_point_t){g_position.x, g_position.y}, code);
        return true;
    }
    const uint32_t modifier = other_modifier(code);
    if (modifier != 0U) {
        g_other_modifiers = value != 0 ? g_other_modifiers | modifier : g_other_modifiers & ~modifier;
        return true;
    }
    if (code == BH_KEY_LEFT_SHIFT || code == BH_KEY_RIGHT_SHIFT) {
        g_shift[code == BH_KEY_RIGHT_SHIFT] = value != 0;
        return true;
    }
    uint32_t key = bh_lvgl_wants_text() ? translate_text(code) : 0U;
    if (key == 0U) key = translate_key(code);
    if (key == 0U) return false;
    /* LVGL repeats a key that stays down by itself */
    if (value != 2) push(&g_keyboard, (state_t){.key = key, .pressed = value != 0}, false);
    return true;
}

static lv_point_t finger_at(uint32_t finger) {
    return (lv_point_t){g_touch.fingers[finger].x, g_touch.fingers[finger].y};
}

static void begin_gesture(uint32_t finger) {
    if (!g_touch.several) push_press(false, true); /* it was not a tap */
    g_touch.several = g_touch.gesture = true;
    g_touch.second = finger;
    bh_gestures_begin(finger_at(g_touch.first), finger_at(finger));
}

static void put_finger_down(uint32_t finger) {
    g_touch.fingers[finger].down = true;
    ++g_touch.down;
    if (g_touch.down == 1U) {
        g_touch.first = finger;
        move_to(g_touch.fingers[finger].x, g_touch.fingers[finger].y);
        push_press(true, false);
    } else if (g_touch.down == 2U && g_touch.fingers[g_touch.first].down) {
        begin_gesture(finger);
    }
}

static void lift_finger(uint32_t finger) {
    g_touch.fingers[finger].down = false;
    --g_touch.down;
    if (g_touch.gesture && (finger == g_touch.first || finger == g_touch.second)) {
        g_touch.gesture = false;
        bh_gestures_end();
        /* The finger that stays can begin the next gesture, with another one */
        if (finger == g_touch.first) g_touch.first = g_touch.second;
    }
    if (g_touch.down == 0U) {
        if (!g_touch.several) push_press(false, false);
        g_touch.several = false;
    }
}

static bool take_touch(uint16_t code, int32_t value, int32_t width, int32_t height) {
    const uint32_t finger = BH_INPUT_TOUCH_FINGER(code), part = BH_INPUT_TOUCH_PART(code);
    if (finger >= BH_INPUT_TOUCH_FINGERS || part > BH_INPUT_TOUCH_DOWN) return false;
    if (part == BH_INPUT_TOUCH_DOWN) {
        if (g_touch.fingers[finger].down == (value != 0)) return false;
        if (value != 0) put_finger_down(finger);
        else lift_finger(finger);
        return true;
    }
    if (part == BH_INPUT_TOUCH_X) g_touch.fingers[finger].x = to_pixel(value, width);
    else g_touch.fingers[finger].y = to_pixel(value, height);
    if (!g_touch.several && g_touch.down != 0U && finger == g_touch.first)
        move_to(g_touch.fingers[finger].x, g_touch.fingers[finger].y);
    if (g_touch.gesture && (finger == g_touch.first || finger == g_touch.second))
        bh_gestures_move(finger_at(g_touch.first), finger_at(g_touch.second));
    return true;
}

static bool take_relative(uint16_t axis, int32_t value, int32_t width, int32_t height) {
    const lv_point_t at = {g_position.x, g_position.y};
    switch (axis) {
    case BH_INPUT_AXIS_X: move_to(clamp_axis((int64_t)at.x + value, width), at.y); return true;
    case BH_INPUT_AXIS_Y: move_to(at.x, clamp_axis((int64_t)at.y + value, height)); return true;
    case BH_INPUT_AXIS_WHEEL:
    case BH_INPUT_AXIS_WHEEL_SIDEWAYS:
        bh_gestures_wheel(at, axis == BH_INPUT_AXIS_WHEEL_SIDEWAYS, value);
        return true;
    default: return false;
    }
}

static bool take_event(const bh_input_service_event_t *event, int32_t width, int32_t height) {
    switch (event->type) {
    case BH_INPUT_EVENT_KEY: return take_key(event->code, event->value);
    case BH_INPUT_EVENT_TOUCH: return take_touch(event->code, event->value, width, height);
    case BH_INPUT_EVENT_RELATIVE: return take_relative(event->code, event->value, width, height);
    case BH_INPUT_EVENT_ABSOLUTE:
        if (event->code == BH_INPUT_AXIS_X) move_to(to_pixel(event->value, width), g_position.y);
        if (event->code == BH_INPUT_AXIS_Y) move_to(g_position.x, to_pixel(event->value, height));
        return event->code <= BH_INPUT_AXIS_Y;
    default: return false;
    }
}

static void read_events(void) {
    bh_input_service_event_t events[BH_INPUT_SERVICE_MAX_EVENTS];
    lv_display_t *display = lv_display_get_default();
    if (display == NULL) return;
    const int32_t width = lv_display_get_horizontal_resolution(display);
    const int32_t height = lv_display_get_vertical_resolution(display);
    bool observed = false;
    const int count = bh_input_client_drain(events, (int)BH_INPUT_SERVICE_MAX_EVENTS);
    for (int i = 0; i < count; ++i) observed |= take_event(&events[i], width, height);
    if (observed) bh_lvgl_input_observed();
}

static void read_pointer(lv_indev_t *pointer, lv_indev_data_t *data) {
    if (g_pointer.count == 0U) read_events();
    if (pop(&g_pointer) && g_pointer.last.cancelled) lv_indev_reset(pointer, NULL);
    data->point.x = g_pointer.last.x;
    data->point.y = g_pointer.last.y;
    data->state = g_pointer.last.pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
    data->continue_reading = g_pointer.count != 0U;
}

static void read_keyboard(lv_indev_t *keyboard, lv_indev_data_t *data) {
    (void)keyboard;
    if (g_keyboard.count == 0U) read_events();
    (void)pop(&g_keyboard);
    data->key = g_keyboard.last.key;
    data->state = g_keyboard.last.pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
    data->continue_reading = g_keyboard.count != 0U;
}

static lv_indev_t *create(lv_indev_type_t type, lv_indev_read_cb_t read) {
    lv_indev_t *device = lv_indev_create();
    if (device == NULL) return NULL;
    lv_indev_set_type(device, type);
    lv_indev_set_read_cb(device, read);
    return device;
}

lv_indev_t *bharat_lvgl_pointer_create(void) {
    lv_display_t *display = lv_display_get_default();
    if (display != NULL) {
        g_position.x = lv_display_get_horizontal_resolution(display) / 2;
        g_position.y = lv_display_get_vertical_resolution(display) / 2;
        g_pointer.last = g_position;
    }
    bh_gestures_init();
    return create(LV_INDEV_TYPE_POINTER, read_pointer);
}

lv_indev_t *bharat_lvgl_keyboard_create(void) {
    g_keyboard_device = create(LV_INDEV_TYPE_KEYPAD, read_keyboard);
    return g_keyboard_device;
}
