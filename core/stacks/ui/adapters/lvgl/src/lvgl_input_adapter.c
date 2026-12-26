/* SPDX-License-Identifier: MIT */
#include "bharat_lvgl.h"

/* Codes of Linux input events */
enum {
    KEY_ESCAPE = 1, KEY_BACKSPACE = 14, KEY_TAB = 15, KEY_RETURN = 28, KEY_LEFT_SHIFT = 42,
    KEY_RIGHT_SHIFT = 54, KEY_SPACE = 57, KEY_KEYPAD_ENTER = 96, KEY_UP = 103, KEY_LEFT = 105,
    KEY_RIGHT = 106, KEY_DOWN = 108, KEY_HOME = 102, KEY_END = 107, KEY_DELETE = 111,
    BUTTON_LEFT = 0x110, BUTTON_TOUCH = 0x14A
};

#define QUEUE_LENGTH 32U /* a power of two */

/* LVGL reads one state at a time. A press and its release can come together, and both
 * must be seen, so the states wait here. */
typedef struct {
    int32_t x, y; /* pointer */
    uint32_t key; /* keyboard */
    bool pressed;
} state_t;

typedef struct {
    state_t states[QUEUE_LENGTH];
    uint32_t first, count;
    state_t last; /* what LVGL saw last */
} state_queue_t;

static state_queue_t g_pointer, g_keyboard;
static state_t g_position; /* the pointer after every event so far */
static bool g_shift[2];
static lv_indev_t *g_keyboard_device;

static void push(state_queue_t *queue, state_t state, bool replaces_last) {
    if (queue->count != 0U && (replaces_last || queue->count == QUEUE_LENGTH)) {
        queue->states[(queue->first + queue->count - 1U) % QUEUE_LENGTH] = state;
        return;
    }
    queue->states[(queue->first + queue->count) % QUEUE_LENGTH] = state;
    ++queue->count;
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

/* The keys of a US keyboard by their codes, without and with shift. A space: no character. */
static const char g_letters[2][KEY_SPACE + 1] = {
    "  1234567890-=  qwertyuiop[]  asdfghjkl;'` \\zxcvbnm,./   ",
    "  !@#$%^&*()_+  QWERTYUIOP{}  ASDFGHJKL:\"~ |ZXCVBNM<>?   "};

/* True if the keys go to something that takes text */
static bool is_typing(void) {
    lv_group_t *group = lv_indev_get_group(g_keyboard_device);
    lv_obj_t *focused = group != NULL ? lv_group_get_focused(group) : NULL;
    return focused != NULL && lv_obj_is_editable(focused);
}

static uint32_t translate_text(uint16_t code) {
    switch (code) {
    case KEY_SPACE: return ' ';
    case KEY_BACKSPACE: return LV_KEY_BACKSPACE;
    case KEY_DELETE: return LV_KEY_DEL;
    case KEY_HOME: return LV_KEY_HOME;
    case KEY_END: return LV_KEY_END;
    default: break;
    }
    const char letter = code < KEY_SPACE ? g_letters[g_shift[0] || g_shift[1]][code] : ' ';
    return letter == ' ' ? 0U : (uint32_t)letter;
}

static uint32_t translate_key(uint16_t code) {
    switch (code) {
    case KEY_TAB: return g_shift[0] || g_shift[1] ? LV_KEY_PREV : LV_KEY_NEXT;
    case KEY_RETURN:
    case KEY_KEYPAD_ENTER:
    case KEY_SPACE: return LV_KEY_ENTER;
    case KEY_ESCAPE:
    case KEY_BACKSPACE: return LV_KEY_ESC;
    case KEY_UP: return LV_KEY_UP;
    case KEY_DOWN: return LV_KEY_DOWN;
    case KEY_LEFT: return LV_KEY_LEFT;
    case KEY_RIGHT: return LV_KEY_RIGHT;
    default: return 0U;
    }
}

static bool take_key(uint16_t code, int32_t value) {
    if (code == BUTTON_LEFT || code == BUTTON_TOUCH) {
        g_position.pressed = value != 0;
        push(&g_pointer, g_position, false);
        return true;
    }
    if (code == KEY_LEFT_SHIFT || code == KEY_RIGHT_SHIFT) {
        g_shift[code == KEY_RIGHT_SHIFT] = value != 0;
        return true;
    }
    uint32_t key = is_typing() ? translate_text(code) : 0U;
    if (key == 0U) key = translate_key(code);
    if (key == 0U) return false;
    /* LVGL repeats a key that stays down by itself */
    if (value != 2) push(&g_keyboard, (state_t){.key = key, .pressed = value != 0}, false);
    return true;
}

static bool take_event(const bh_input_service_event_t *event, int32_t width, int32_t height) {
    if (event->type == BH_INPUT_EVENT_KEY) return take_key(event->code, event->value);
    if (event->code > BH_INPUT_AXIS_Y) return false;
    const bool vertical = event->code == BH_INPUT_AXIS_Y;
    const int32_t size = vertical ? height : width;
    int64_t value = event->value;
    if (event->type == BH_INPUT_EVENT_RELATIVE) {
        value += vertical ? g_position.y : g_position.x;
    } else if (event->type == BH_INPUT_EVENT_ABSOLUTE) {
        value = value * (size - 1) / BH_INPUT_ABSOLUTE_MAX;
    } else {
        return false;
    }
    move_to(vertical ? g_position.x : clamp_axis(value, size),
            vertical ? clamp_axis(value, size) : g_position.y);
    return true;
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
    (void)pointer;
    if (g_pointer.count == 0U) read_events();
    (void)pop(&g_pointer);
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
    return create(LV_INDEV_TYPE_POINTER, read_pointer);
}

lv_indev_t *bharat_lvgl_keyboard_create(void) {
    g_keyboard_device = create(LV_INDEV_TYPE_KEYPAD, read_keyboard);
    return g_keyboard_device;
}
