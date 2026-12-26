/* What the user sees and which program gets which event, without any program or device. */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include <bharat/input/us_keyboard.h>
#include "keyboard.h"
#include "windows.h"

#define WIDTH 400
#define HEIGHT 300
#define STEP 410 /* pixels from row to row: wider than the screen */
#define OUTSIDE 0xDEADBEEFU
#define DESKTOP_COLOR 0x111111U
#define A_COLOR 0xAA0000U
#define B_COLOR 0x00BB00U
#define KEY_A 30U
#define KEY_B 48U
#define LEFT 0x110U
#define SECOND 1000000000ULL

typedef bharat_display_broker_v2_WindowEvent_t event_t;

static uint32_t g_screen[STEP * HEIGHT];
static uint32_t g_content[BH_WINDOWS_MAX][WIDTH * HEIGHT];
static uint64_t g_now;

static uint32_t at(int32_t x, int32_t y) { return g_screen[y * STEP + x]; }

static void start(void) {
    for (uint32_t i = 0; i < STEP * HEIGHT; ++i) g_screen[i] = OUTSIDE;
    bh_windows_init(g_screen, WIDTH, HEIGHT, STEP);
}

static uint32_t add(uint32_t width, uint32_t height, uint32_t color, const char *title) {
    const int32_t slot = bh_windows_free_slot();
    assert(slot >= 0);
    for (uint32_t i = 0; i < width * height; ++i) g_content[slot][i] = color;
    const bh_window_shape_t shape = {.width = width, .height = height, .desktop = title == NULL,
                                     .title = title != NULL ? title : ""};
    bh_windows_add((uint32_t)slot, &shape, g_content[slot]);
    return (uint32_t)slot;
}
static void show(uint32_t slot) { bh_windows_update(slot, &(bh_rect_t){0, 0, 1, 1}); }
static uint32_t open(uint32_t width, uint32_t height, uint32_t color, const char *title) {
    const uint32_t slot = add(width, height, color, title);
    show(slot);
    return slot;
}

static void input(uint16_t type, uint16_t code, int32_t value) {
    bh_windows_input(&(bh_input_service_event_t){.type = type, .code = code, .value = value}, g_now);
}
static void key(uint16_t code, int32_t value) { input(BH_INPUT_EVENT_KEY, code, value); }
static void move(int32_t x, int32_t y) {
    input(BH_INPUT_EVENT_ABSOLUTE, BH_INPUT_AXIS_X,
          (x * BH_INPUT_ABSOLUTE_MAX + WIDTH - 2) / (WIDTH - 1));
    input(BH_INPUT_EVENT_ABSOLUTE, BH_INPUT_AXIS_Y,
          (y * BH_INPUT_ABSOLUTE_MAX + HEIGHT - 2) / (HEIGHT - 1));
}
static void click(int32_t x, int32_t y) {
    move(x, y);
    key(LEFT, 1);
    key(LEFT, 0);
}
static void drag(int32_t from_x, int32_t from_y, int32_t to_x, int32_t to_y) {
    move(from_x, from_y);
    key(LEFT, 1);
    move(to_x, to_y);
    key(LEFT, 0);
}

static event_t g_events[256];
static bool g_list_changed; /* the desktop was told, see check_desktop_front() */
static uint32_t take(uint32_t slot) {
    uint32_t count = 0;
    while (bh_windows_take(slot, g_events + count, 1U) != 0U) {
        if (g_events[count].type == BH_WINDOW_EVENT && g_events[count].code == BH_WINDOW_EVENT_LIST_CHANGED)
            g_list_changed = true;
        else
            ++count;
    }
    return count;
}
static bool is(uint32_t index, uint16_t type, uint16_t code, int32_t value) {
    return g_events[index].type == type && g_events[index].code == code &&
           g_events[index].value == value;
}
static int32_t position(int32_t value, int32_t size) {
    return (int32_t)((int64_t)value * (size - 1) / BH_INPUT_ABSOLUTE_MAX);
}

static void check_order_and_drawing(void) {
    start();
    const uint32_t a = open(120U, 100U, A_COLOR, "A");
    const bh_rect_t first = bh_windows_place(a);
    assert(at(first.left, first.top) == A_COLOR && at(first.right - 1, first.bottom - 1) == A_COLOR);
    /* The desktop goes below, also when it comes later */
    const uint32_t desktop = open(WIDTH, HEIGHT, DESKTOP_COLOR, NULL);
    assert(at(0, 0) == DESKTOP_COLOR && at(WIDTH - 1, HEIGHT - 1) == DESKTOP_COLOR);
    assert(at(first.left, first.top) == A_COLOR);
    /* Not visible before the program has drawn */
    const uint32_t b = add(120U, 100U, B_COLOR, "B");
    const bh_rect_t second = bh_windows_place(b);
    assert(!bh_windows_is_visible(b) && at(second.left + 5, second.top + 5) != B_COLOR);
    show(b);
    assert(bh_windows_is_visible(b) && at(second.left + 5, second.top + 5) == B_COLOR);
    assert(second.left < first.right && second.top < first.bottom); /* they overlap */

    /* A hidden part that changes stays hidden, and comes up with the window */
    for (uint32_t i = 0; i < 120U * 100U; ++i) g_content[a][i] = 0xCC0000U;
    bh_windows_update(a, &(bh_rect_t){0, 0, 120, 100});
    assert(at(second.left + 5, second.top + 5) == B_COLOR);
    assert(at(first.left, first.top) == 0xCC0000U);
    click(first.left + 2, first.top + 2);
    assert(at(second.left + 5, second.top + 5) == 0xCC0000U);

    /* Only the part that was named is drawn again */
    for (uint32_t i = 0; i < 120U * 100U; ++i) g_content[a][i] = 0xCD0000U;
    bh_windows_update(a, &(bh_rect_t){50, 50, 60, 60});
    assert(at(first.left + 50, first.top + 50) == 0xCD0000U &&
           at(first.left + 49, first.top + 50) == 0xCC0000U &&
           at(first.left + 60, first.top + 59) == 0xCC0000U);

    bh_windows_remove(a);
    bh_windows_remove(b);
    move(WIDTH - 1, 0);
    assert(at(first.left, first.top) == DESKTOP_COLOR && at(second.left, second.top - 5) == DESKTOP_COLOR);
    bh_windows_remove(desktop);
    for (int32_t y = 0; y < HEIGHT; ++y)
        for (int32_t x = WIDTH; x < STEP; ++x) assert(at(x, y) == OUTSIDE);
}

static void check_focus(void) {
    start();
    const uint32_t desktop = open(WIDTH, HEIGHT, DESKTOP_COLOR, NULL);
    key(KEY_A, 1);
    key(KEY_A, 0);
    assert(take(desktop) == 2U);
    const uint32_t a = open(120U, 100U, A_COLOR, "A");
    const bh_rect_t place = bh_windows_place(a);
    key(KEY_A, 1);
    assert(take(desktop) == 0U && take(a) == 1U && is(0U, BH_INPUT_EVENT_KEY, KEY_A, 1));

    /* A new window does not catch what is being typed into another one */
    const uint32_t b = open(100U, 80U, B_COLOR, "B");
    key(KEY_A, 2);
    key(KEY_A, 0);
    assert(take(a) == 2U && take(b) == 0U);

    /* A key that is down when the focus goes away is released for the old window, and its real
     * release is nobody's */
    key(KEY_A, 1);
    click(1, 1);
    assert(take(a) == 2U && is(1U, BH_INPUT_EVENT_KEY, KEY_A, 0));
    key(KEY_A, 2);
    key(KEY_A, 0);
    assert(take(a) == 0U);
    const uint32_t count = take(desktop);
    assert(count >= 2U && is(count - 2U, BH_INPUT_EVENT_KEY, LEFT, 1) &&
           is(count - 1U, BH_INPUT_EVENT_KEY, LEFT, 0));

    /* A click brings its window up and arrives at the same pixel */
    click(place.left + 7, place.top + 3);
    assert(take(a) == 4U && position(g_events[0].value, 120) == 7 &&
           position(g_events[1].value, 100) == 3 && is(2U, BH_INPUT_EVENT_KEY, LEFT, 1));

    /* The program that has the button keeps it, also outside of its window */
    move(place.left + 1, place.top + 1);
    (void)take(desktop);
    key(LEFT, 1);
    move(0, 0);
    key(LEFT, 0);
    assert(take(a) == 6U && g_events[3].value == 0 && take(desktop) == 0U);

    /* The next window below gets the keys when one goes away */
    bh_windows_remove(a);
    key(KEY_B, 1);
    assert(take(b) == 1U && is(0U, BH_INPUT_EVENT_KEY, KEY_B, 1));
}

static void check_moving(void) {
    start();
    (void)open(WIDTH, HEIGHT, DESKTOP_COLOR, NULL);
    const uint32_t a = open(120U, 100U, A_COLOR, "A");
    const bh_rect_t old = bh_windows_place(a);
    drag(old.left + 10, old.top - 5, old.left - 40, old.top + 45);
    bh_rect_t now = bh_windows_place(a);
    assert(now.left == old.left - 50 && now.top == old.top + 50);
    assert(at(now.left, now.top) == A_COLOR && at(old.right - 1, old.top) == DESKTOP_COLOR);
    assert(take(a) == 0U); /* the frame is not the program's */

    /* The title can always be reached again */
    static const int32_t corners[][2] = {{0, 0}, {WIDTH - 1, HEIGHT - 1}, {0, HEIGHT - 1}, {WIDTH - 1, 0}};
    for (uint32_t i = 0; i < 4U; ++i) {
        const int32_t x = now.left > 0 ? now.left + 5 : now.right - 40;
        drag(x, now.top - 5, corners[i][0], corners[i][1]);
        now = bh_windows_place(a);
        assert(now.top >= BH_WINDOW_TITLE_HEIGHT && now.top <= HEIGHT);
        assert(now.right > 40 && now.left < WIDTH - 40);
    }
    /* A window that ends while it is dragged */
    move(now.left > 0 ? now.left + 5 : now.right - 40, now.top - 5);
    key(LEFT, 1);
    bh_windows_remove(a);
    move(50, 50);
    key(LEFT, 0);

    /* No position makes the pointer leave the screen */
    input(BH_INPUT_EVENT_RELATIVE, BH_INPUT_AXIS_X, INT32_MIN);
    input(BH_INPUT_EVENT_RELATIVE, BH_INPUT_AXIS_Y, INT32_MAX);
    input(BH_INPUT_EVENT_RELATIVE, BH_INPUT_AXIS_X, INT32_MAX);
    input(BH_INPUT_EVENT_ABSOLUTE, BH_INPUT_AXIS_Y, INT32_MIN);
    input(BH_INPUT_EVENT_ABSOLUTE, 47U, 1);
    assert(at(WIDTH - 1, 0) == 0U); /* the tip of the arrow */
}

static void check_closing(void) {
    start();
    const uint32_t desktop = open(WIDTH, HEIGHT, DESKTOP_COLOR, NULL);
    const uint32_t a = open(120U, 100U, A_COLOR, "A");
    const bh_rect_t place = bh_windows_place(a);
    const int32_t x = place.right - 10, y = place.top - 14;
    g_now = 5U * SECOND;
    drag(x, y, x, y + 60); /* changed their mind */
    assert(take(a) == 0U && !bh_windows_close_overdue(a, 100U * SECOND));

    key(KEY_A, 1);
    click(x, y);
    assert(take(a) == 2U && is(0U, BH_WINDOW_EVENT, BH_WINDOW_EVENT_CLOSE, 0));
    assert(!bh_windows_close_overdue(a, g_now + BH_WINDOW_CLOSE_NS - 1U));
    assert(bh_windows_close_overdue(a, g_now + BH_WINDOW_CLOSE_NS));
    g_now += SECOND;
    click(x, y); /* neither asks again nor gives more time */
    assert(take(a) == 0U && bh_windows_close_overdue(a, g_now + SECOND));
    assert(at(place.left, place.top) == A_COLOR); /* it stays until somebody removes it */
    bh_windows_remove(a);
    assert(!bh_windows_close_overdue(a, 100U * SECOND));
    click(WIDTH - 10, 14);
    (void)take(desktop);
    assert(!bh_windows_close_overdue(desktop, 100U * SECOND)); /* it has no button */
}

/* A program that hangs loses new events, but never finds a key stuck when it goes on */
static void check_full_queue(void) {
    start();
    const uint32_t a = open(120U, 100U, A_COLOR, "A");
    key(KEY_A, 1);
    for (uint32_t i = 0; i < 1000U; ++i) {
        key(KEY_B, 1);
        key(KEY_B, 0);
        key(KEY_A, 2);
    }
    for (uint16_t code = 130U; code < 250U; ++code) key(code, 1);
    key(KEY_A, 0);
    for (uint16_t code = 130U; code < 250U; ++code) key(code, 0);
    bool down[256] = {false};
    const uint32_t count = take(a);
    assert(count <= 64U);
    for (uint32_t i = 0; i < count; ++i) {
        assert(g_events[i].type == BH_INPUT_EVENT_KEY && g_events[i].code < 256U);
        assert(down[g_events[i].code] == (g_events[i].value != 1));
        down[g_events[i].code] = g_events[i].value != 0;
    }
    for (uint32_t i = 0; i < 256U; ++i) assert(!down[i]);
    key(KEY_A, 1);
    assert(take(a) == 1U);
}

static void check_limits(void) {
    start();
    static const char all[] = "\x01\x7F\xFF ~ a title that is too long for it";
    char title[32];
    memcpy(title, all, sizeof(title)); /* without an end */
    for (uint32_t i = 0; i < BH_WINDOWS_MAX; ++i) {
        const uint32_t slot = open(64U + 40U * i, 64U + 20U * i, A_COLOR, title);
        const bh_rect_t place = bh_windows_place(slot);
        assert(place.left > 0 && place.top >= BH_WINDOW_TITLE_HEIGHT);
        assert(place.right < WIDTH && place.bottom < HEIGHT);
        assert(strlen(bh_windows_title(slot)) == 31U && bh_windows_title(slot)[0] == '?');
    }
    assert(bh_windows_free_slot() == -1);
    bh_windows_remove(3U);
    assert(bh_windows_free_slot() == 3);
    /* As large as the screen: the title must still be there */
    const uint32_t large = open(WIDTH, HEIGHT, B_COLOR, "");
    assert(bh_windows_place(large).top == BH_WINDOW_TITLE_HEIGHT);

    /* Every pixel of a window arrives as the same pixel */
    start();
    const uint32_t a = open(120U, 100U, A_COLOR, "A");
    const bh_rect_t place = bh_windows_place(a);
    for (int32_t x = 0; x < 120; ++x) {
        move(place.left + x, place.top + x % 100);
        assert(take(a) == 2U && position(g_events[0].value, 120) == x);
        assert(position(g_events[1].value, 100) == x % 100);
    }
}

static void finger(uint32_t number, uint32_t part, int32_t value) {
    input(BH_INPUT_EVENT_TOUCH, BH_INPUT_TOUCH_CODE(number, part), value);
}
static void slide(uint32_t number, int32_t x, int32_t y) {
    finger(number, BH_INPUT_TOUCH_X, (x * BH_INPUT_ABSOLUTE_MAX + WIDTH - 2) / (WIDTH - 1));
    finger(number, BH_INPUT_TOUCH_Y, (y * BH_INPUT_ABSOLUTE_MAX + HEIGHT - 2) / (HEIGHT - 1));
}
static void touch(uint32_t number, int32_t x, int32_t y) {
    slide(number, x, y);
    finger(number, BH_INPUT_TOUCH_DOWN, 1);
}
static void lift(uint32_t number) { finger(number, BH_INPUT_TOUCH_DOWN, 0); }
static bool is_touch(uint32_t index, uint32_t number, uint32_t part, int32_t value) {
    return is(index, BH_INPUT_EVENT_TOUCH, BH_INPUT_TOUCH_CODE(number, part), value);
}

static void check_wheel_and_buttons(void) {
    start();
    const uint32_t desktop = open(WIDTH, HEIGHT, DESKTOP_COLOR, NULL);
    const uint32_t a = open(120U, 100U, A_COLOR, "A");
    const bh_rect_t place = bh_windows_place(a);

    /* The wheel is for the window below the pointer, and the focus stays where it is */
    click(1, 1);
    move(place.left + 5, place.top + 5);
    (void)take(desktop);
    (void)take(a);
    for (uint32_t i = 0; i < 3U; ++i) input(BH_INPUT_EVENT_RELATIVE, BH_INPUT_AXIS_WHEEL, -1);
    input(BH_INPUT_EVENT_RELATIVE, BH_INPUT_AXIS_WHEEL_SIDEWAYS, 2);
    assert(take(a) == 2U && is(0U, BH_INPUT_EVENT_RELATIVE, BH_INPUT_AXIS_WHEEL, -3) &&
           is(1U, BH_INPUT_EVENT_RELATIVE, BH_INPUT_AXIS_WHEEL_SIDEWAYS, 2));
    key(KEY_A, 1);
    key(KEY_A, 0);
    assert(take(desktop) == 2U && take(a) == 0U);
    move(place.left + 5, place.top - 5); /* not on the title */
    input(BH_INPUT_EVENT_RELATIVE, BH_INPUT_AXIS_WHEEL, 1);
    assert(take(a) == 0U);

    /* The right button brings a window up, and its release comes also from outside */
    move(place.left + 5, place.top + 5);
    key(BH_BUTTON_RIGHT, 1);
    assert(take(a) == 3U && is(2U, BH_INPUT_EVENT_KEY, BH_BUTTON_RIGHT, 1));
    move(1, 1);
    key(BH_BUTTON_RIGHT, 0);
    assert(take(a) == 1U && is(0U, BH_INPUT_EVENT_KEY, BH_BUTTON_RIGHT, 0));
    key(KEY_A, 1);
    key(KEY_A, 0);
    assert(take(a) == 2U);
    /* It neither moves nor closes one */
    move(place.right - 10, place.top - 14);
    key(BH_BUTTON_MIDDLE, 1);
    move(1, 1);
    key(BH_BUTTON_MIDDLE, 0);
    assert(take(a) == 0U && bh_windows_place(a).left == place.left);
}

static void check_touch(void) {
    start();
    const uint32_t desktop = open(WIDTH, HEIGHT, DESKTOP_COLOR, NULL);
    const uint32_t a = open(120U, 100U, A_COLOR, "A");
    const bh_rect_t place = bh_windows_place(a);

    /* A finger takes the arrow away, and arrives at the same pixel */
    move(20, 20);
    assert(at(20, 20) == 0U);
    (void)take(desktop);
    touch(0U, place.left + 7, place.top + 3);
    assert(at(20, 20) == DESKTOP_COLOR);
    assert(take(a) == 3U && is_touch(2U, 0U, BH_INPUT_TOUCH_DOWN, 1));
    assert(position(g_events[0].value, 120) == 7 && position(g_events[1].value, 100) == 3);

    /* Two fingers, and of many movements the last one of each */
    touch(1U, place.left + 50, place.top + 50);
    assert(take(a) == 3U && is_touch(2U, 1U, BH_INPUT_TOUCH_DOWN, 1));
    for (int32_t i = 0; i < 100; ++i) {
        slide(0U, place.left + i, place.top + i / 2);
        slide(1U, place.left + 100 - i, place.top + 60);
    }
    assert(take(a) == 4U && position(g_events[0].value, 120) == 99);
    /* A finger belongs to its window until it is lifted, also outside of it */
    slide(0U, 0, 0);
    assert(take(desktop) == 0U && take(a) == 2U && g_events[0].value == 0);
    lift(0U);
    lift(0U);
    assert(take(a) == 1U && is_touch(0U, 0U, BH_INPUT_TOUCH_DOWN, 0));
    /* Another window: what is still down in the old one is released */
    touch(0U, 1, 1);
    assert(take(a) == 1U && is_touch(0U, 1U, BH_INPUT_TOUCH_DOWN, 0));
    slide(1U, place.left, place.top);
    lift(1U);
    assert(take(a) == 0U && take(desktop) == 3U);
    lift(0U);
    (void)take(desktop);

    /* One finger moves the window while another one is somewhere else */
    touch(3U, place.left + 10, place.top - 5);
    touch(4U, place.left + 60, place.top - 5); /* a second one on the frame does nothing */
    slide(4U, 0, 0);
    slide(3U, place.left + 40, place.top + 15);
    lift(4U);
    lift(3U);
    assert(bh_windows_place(a).left == place.left + 30 && bh_windows_place(a).top == place.top + 20);
    assert(take(a) == 0U);
    const bh_rect_t now = bh_windows_place(a);
    touch(0U, now.right - 10, now.top - 14);
    lift(0U);
    assert(take(a) == 1U && is(0U, BH_WINDOW_EVENT, BH_WINDOW_EVENT_CLOSE, 0));

    /* A window that ends below the fingers, and fingers that cannot exist */
    touch(0U, now.left + 5, now.top + 5);
    touch(1U, now.left + 9, now.top + 5);
    bh_windows_remove(a);
    slide(0U, 5, 5);
    lift(0U);
    lift(1U);
    finger(BH_INPUT_TOUCH_FINGERS, BH_INPUT_TOUCH_DOWN, 1);
    finger(0U, 3U, 1);
    assert(take(desktop) == 0U);

    /* A program that hangs never finds a finger stuck */
    const uint32_t b = open(120U, 100U, B_COLOR, "B");
    const bh_rect_t there = bh_windows_place(b);
    bool down[BH_INPUT_TOUCH_FINGERS] = {false};
    for (uint32_t i = 0; i < 500U; ++i) {
        touch(i % 10U, there.left + (int32_t)(i % 100U), there.top + 5);
        if (i % 3U != 0U) lift((i * 7U) % 10U);
    }
    for (uint32_t i = 0; i < 10U; ++i) lift(i);
    const uint32_t count = take(b);
    assert(count <= 64U);
    for (uint32_t i = 0; i < count; ++i)
        if (g_events[i].type == BH_INPUT_EVENT_TOUCH &&
            BH_INPUT_TOUCH_PART(g_events[i].code) == BH_INPUT_TOUCH_DOWN)
            down[BH_INPUT_TOUCH_FINGER(g_events[i].code)] = g_events[i].value != 0;
    for (uint32_t i = 0; i < 10U; ++i) assert(!down[i]);
}

static void press_and_lift(uint16_t code) {
    key(code, 1);
    key(code, 0);
}
/* The window that gets the keys now */
static bool has_focus(uint32_t slot) {
    (void)take(slot);
    press_and_lift(KEY_B);
    return take(slot) == 2U;
}

static void check_shortcuts(void) {
    start();
    key(BH_KEY_LEFT_ALT, 1);
    press_and_lift(BH_KEY_TAB); /* nothing to switch to */
    key(BH_KEY_LEFT_ALT, 0);
    const uint32_t desktop = open(WIDTH, HEIGHT, DESKTOP_COLOR, NULL);
    uint32_t w[3];
    for (uint32_t i = 0; i < 3U; ++i) w[i] = open(120U, 100U, A_COLOR, "W");
    assert(has_focus(w[2]));

    /* Again and again to and fro */
    for (uint32_t i = 0; i < 4U; ++i) {
        key(BH_KEY_LEFT_ALT, 1);
        key(BH_KEY_TAB, 1);
        key(BH_KEY_TAB, 2);
        key(BH_KEY_TAB, 0);
        key(BH_KEY_LEFT_ALT, 0);
        for (uint32_t j = 0; j < 3U; ++j) {
            const uint32_t count = take(w[j]);
            for (uint32_t k = 0; k < count; ++k) assert(g_events[k].code != BH_KEY_TAB);
        }
        assert(has_focus(w[i % 2U == 0U ? 1U : 2U]));
    }
    /* Alt stays down: every window once, and then from the start */
    key(BH_KEY_RIGHT_ALT, 1);
    press_and_lift(BH_KEY_TAB);
    assert(has_focus(w[1]));
    press_and_lift(BH_KEY_TAB);
    assert(has_focus(w[0]));
    press_and_lift(BH_KEY_TAB);
    assert(has_focus(w[2]));
    /* Shift: the highest one goes down */
    key(BH_KEY_LEFT_SHIFT, 1);
    press_and_lift(BH_KEY_TAB);
    key(BH_KEY_LEFT_SHIFT, 0);
    assert(!has_focus(w[2]) && has_focus(w[0]));
    key(BH_KEY_RIGHT_ALT, 0);
    /* From the desktop to the highest window */
    click(1, 1);
    assert(has_focus(desktop));
    key(BH_KEY_LEFT_ALT, 1);
    press_and_lift(BH_KEY_TAB);
    assert(has_focus(w[0]));
    press_and_lift(BH_KEY_F4);
    key(BH_KEY_LEFT_ALT, 0);
    assert(take(w[0]) != 0U && is(0U, BH_WINDOW_EVENT, BH_WINDOW_EVENT_CLOSE, 0));
    /* Without Alt these are keys like others, and the desktop cannot be closed */
    press_and_lift(BH_KEY_TAB);
    press_and_lift(BH_KEY_F4);
    assert(take(w[0]) == 4U);
    click(1, 1);
    key(BH_KEY_LEFT_ALT, 1);
    press_and_lift(BH_KEY_F4);
    key(BH_KEY_LEFT_ALT, 0);
    (void)take(desktop);
    assert(!bh_windows_close_overdue(desktop, 100U * SECOND));
}

/* The middle of a key of the keyboard on the screen */
static void find_key(uint16_t code, int32_t *x, int32_t *y) {
    for (int32_t i = 0;; ++i) {
        if (bh_keyboard_code(i) != code) continue;
        const bh_rect_t place = bh_keyboard_key_place(WIDTH, i);
        *x = (place.left + place.right) / 2;
        *y = HEIGHT - bh_keyboard_height() + (place.top + place.bottom) / 2;
        return;
    }
}
static void tap_key(uint16_t code) {
    int32_t x, y;
    find_key(code, &x, &y);
    touch(0U, x, y);
    lift(0U);
}

static void check_keyboard(void) {
    start();
    const uint32_t desktop = open(WIDTH, HEIGHT, DESKTOP_COLOR, NULL);
    const uint32_t a = open(120U, 60U, A_COLOR, "A");
    const bh_rect_t place = bh_windows_place(a);
    const int32_t top = HEIGHT - bh_keyboard_height();
    bh_windows_set_wants_text(a, true);
    click(place.left + 5, place.top + 5);
    assert(bh_windows_keyboard_top() == HEIGHT); /* the mouse comes with a keyboard */

    /* It waits until the finger is lifted, so that nothing moves away below it */
    touch(0U, place.left + 5, place.top + 5);
    assert(bh_windows_keyboard_top() == HEIGHT);
    lift(0U);
    assert(bh_windows_keyboard_top() == top && bh_windows_place(a).top < place.top);
    assert(at(0, top + 1) != DESKTOP_COLOR);
    (void)take(a);

    tap_key(KEY_A);
    assert(take(a) == 2U && is(0U, BH_INPUT_EVENT_KEY, KEY_A, 1) && is(1U, BH_INPUT_EVENT_KEY, KEY_A, 0));
    /* Shift is for one key, or none */
    tap_key(BH_KEY_LEFT_SHIFT);
    tap_key(KEY_A);
    assert(take(a) == 4U && is(0U, BH_INPUT_EVENT_KEY, BH_KEY_LEFT_SHIFT, 1) &&
           is(1U, BH_INPUT_EVENT_KEY, KEY_A, 1) && is(3U, BH_INPUT_EVENT_KEY, BH_KEY_LEFT_SHIFT, 0));
    tap_key(BH_KEY_LEFT_SHIFT);
    tap_key(BH_KEY_LEFT_SHIFT);
    assert(take(a) == 2U && is(1U, BH_INPUT_EVENT_KEY, BH_KEY_LEFT_SHIFT, 0));
    /* Two fingers type at the same time, and the mouse can press keys too */
    int32_t x, y, other_x, other_y;
    find_key(KEY_A, &x, &y);
    find_key(KEY_B, &other_x, &other_y);
    touch(0U, x, y);
    touch(1U, other_x, other_y);
    slide(0U, 1, 1); /* a key stays pressed until the finger is lifted */
    lift(0U);
    lift(1U);
    assert(take(a) == 4U && is(1U, BH_INPUT_EVENT_KEY, KEY_B, 1) && is(2U, BH_INPUT_EVENT_KEY, KEY_A, 0));
    move(x, y);
    (void)take(a);
    (void)take(desktop);
    click(x, y);
    assert(take(a) == 2U && bh_windows_keyboard_top() == top && take(desktop) == 0U);

    /* The key that hides it, and the window goes back */
    tap_key(BH_KEYBOARD_HIDE);
    assert(bh_windows_keyboard_top() == HEIGHT && take(a) == 0U);
    assert(bh_windows_place(a).top == place.top && at(0, HEIGHT - 1) == DESKTOP_COLOR);
    /* A window without text does not get it by touch, and with the shortcut any does */
    touch(0U, 1, 1);
    lift(0U);
    assert(bh_windows_keyboard_top() == HEIGHT);
    key(BH_KEY_LEFT_SUPER, 1);
    press_and_lift(BH_KEY_K);
    assert(bh_windows_keyboard_top() == top);
    press_and_lift(BH_KEY_K);
    assert(bh_windows_keyboard_top() == HEIGHT);
    key(BH_KEY_LEFT_SUPER, 0);

    /* It goes with the window that wanted it */
    touch(0U, place.left + 5, place.top + 5);
    lift(0U);
    assert(bh_windows_keyboard_top() == top);
    tap_key(BH_KEY_LEFT_SHIFT);
    find_key(KEY_A, &x, &y);
    touch(0U, x, y);
    bh_windows_remove(a);
    lift(0U);
    assert(bh_windows_keyboard_top() == HEIGHT);
    for (int32_t row = 0; row < HEIGHT; ++row)
        for (int32_t column = 0; column < WIDTH; ++column) assert(at(column, row) == DESKTOP_COLOR);
}

/* Every place of the keyboard belongs to one key at most, and every key fits */
static void check_keys(void) {
    static const int32_t widths[] = {320, 1024, 1920};
    for (uint32_t i = 0; i < 3U; ++i) {
        uint64_t seen = 0U;
        for (int32_t y = 4; y < bh_keyboard_height() - 4; ++y) {
            for (int32_t x = 0; x < widths[i]; x += 3) {
                const int32_t found = bh_keyboard_key_at(widths[i], x, y);
                assert(found != BH_KEYBOARD_NO_KEY);
                seen |= UINT64_C(1) << found;
            }
        }
        assert(bh_keyboard_key_at(widths[i], 5, 0) == BH_KEYBOARD_NO_KEY);
        assert(bh_keyboard_key_at(widths[i], widths[i], 60) == BH_KEYBOARD_NO_KEY);
        assert(seen != 0U && (seen & (seen + 1U)) == 0U); /* all of them */
    }
}

/* The panel at the bottom and the menu are above all windows */
static void check_desktop_front(void) {
    enum { PANEL = 40 };
    start();
    const uint32_t desktop = open(WIDTH, HEIGHT, DESKTOP_COLOR, NULL);
    const uint32_t a = open(120U, 100U, A_COLOR, "A");
    drag(bh_windows_place(a).left + 5, bh_windows_place(a).top - 10, 100, HEIGHT - 5);
    bh_rect_t place = bh_windows_place(a);
    assert(at(place.left + 5, HEIGHT - 20) != DESKTOP_COLOR && has_focus(a));

    /* The window goes up, so that its title stays in reach */
    bh_windows_set_front(PANEL, &(bh_rect_t){0});
    place = bh_windows_place(a);
    assert(place.top == HEIGHT - PANEL && at(place.left + 5, HEIGHT - PANEL) == DESKTOP_COLOR);
    assert(at(place.left + 5, HEIGHT - PANEL - 5) != DESKTOP_COLOR);
    drag(place.left + 5, place.top - 10, 105, 100);
    place = bh_windows_place(a);
    assert(at(place.left, place.top) == A_COLOR);
    bh_windows_update(a, &(bh_rect_t){0, 0, 120, 100});
    assert(at(place.left, place.top) == A_COLOR);

    /* A click there is for the desktop, and the window keeps the keys */
    (void)take(a);
    (void)take(desktop);
    click(20, HEIGHT - 10);
    assert(take(desktop) == 4U && has_focus(a) && take(a) == 0U);
    touch(0U, 20, HEIGHT - 10);
    lift(0U);
    assert(take(desktop) == 4U && has_focus(a));
    const bh_rect_t menu = {place.left - 10, place.top + 10, place.left + 50, HEIGHT - PANEL};
    bh_windows_set_front(PANEL, &menu);
    assert(at(menu.left, menu.top) == DESKTOP_COLOR && at(menu.right - 1, menu.top) == DESKTOP_COLOR &&
           at(menu.right, menu.top) == A_COLOR && at(menu.right - 1, menu.top - 1) == A_COLOR);
    click(menu.right - 1, menu.top);
    assert(take(desktop) == 4U && has_focus(a));
    click(menu.right, menu.top);
    assert(take(desktop) == 0U && take(a) == 4U);
    bh_windows_set_front(PANEL, &(bh_rect_t){0});
    assert(at(menu.right - 1, menu.top) == A_COLOR);

    /* The Super key alone asks for the menu, and a shortcut does not */
    key(BH_KEY_LEFT_SUPER, 1);
    press_and_lift(BH_KEY_K);
    key(BH_KEY_LEFT_SUPER, 0);
    key(BH_KEY_LEFT_SUPER, 1);
    press_and_lift(BH_KEY_K);
    key(BH_KEY_LEFT_SUPER, 0);
    assert(take(desktop) == 0U && bh_windows_keyboard_top() == HEIGHT);
    press_and_lift(BH_KEY_LEFT_SUPER);
    press_and_lift(BH_KEY_LEFT_SUPER);
    assert(take(desktop) == 1U && is(0U, BH_WINDOW_EVENT, BH_WINDOW_EVENT_MENU, 0));
    bh_windows_remove(desktop);
    assert(at(0, HEIGHT - 1) != DESKTOP_COLOR);
}

static bool list_changed(uint32_t desktop) {
    g_list_changed = false;
    (void)take(desktop);
    return g_list_changed;
}

static void check_minimizing(void) {
    start();
    const uint32_t desktop = open(WIDTH, HEIGHT, DESKTOP_COLOR, NULL);
    const uint32_t a = open(120U, 100U, A_COLOR, "A");
    assert(list_changed(desktop) && !list_changed(desktop));
    const uint32_t b = open(120U, 100U, B_COLOR, "B");
    assert(list_changed(desktop) && bh_windows_state(b) == BH_WINDOW_STATE_FOCUSED);
    const bh_rect_t place = bh_windows_place(b);
    /* Without a panel it would be lost, so there is no button */
    click(place.right - 40, place.top - 10);
    assert(bh_windows_state(b) == BH_WINDOW_STATE_FOCUSED);
    bh_windows_set_front(20, &(bh_rect_t){0});
    (void)take(b);

    key(KEY_A, 1);
    click(place.right - 40, place.top - 10);
    assert(bh_windows_state(b) == BH_WINDOW_STATE_MINIMIZED && has_focus(a) && list_changed(desktop));
    assert(at(place.right - 1, place.bottom - 1) == DESKTOP_COLOR && bh_windows_is_visible(b));
    assert(take(b) == 2U && is(1U, BH_INPUT_EVENT_KEY, KEY_A, 0));
    /* It can go on drawing, and nobody sees it */
    bh_windows_update(b, &(bh_rect_t){0, 0, 120, 100});
    assert(at(place.right - 1, place.bottom - 1) == DESKTOP_COLOR);
    /* Only a click that ends on the button counts */
    const bh_rect_t first = bh_windows_place(a);
    move(first.right - 40, first.top - 10);
    key(LEFT, 1);
    move(first.right - 80, first.top - 10);
    key(LEFT, 0);
    assert(bh_windows_state(a) == BH_WINDOW_STATE_FOCUSED);

    bh_windows_minimize(a);
    bh_windows_minimize(a);
    assert(has_focus(desktop));
    bh_windows_activate(b);
    assert(has_focus(b) && at(place.right - 1, place.bottom - 1) == B_COLOR && list_changed(desktop));
    bh_windows_activate(a);
    assert(has_focus(a) && at(first.right - 1, first.bottom - 1) == A_COLOR);
    bh_windows_activate(b);
    assert(at(first.right - 1, first.bottom - 1) == B_COLOR);
    bh_windows_activate(desktop);
    assert(has_focus(desktop) && at(first.right - 1, first.bottom - 1) == B_COLOR);
    bh_windows_minimize(desktop);
    assert(at(0, 0) == DESKTOP_COLOR);

    bh_windows_close(b, 0U);
    assert(bh_windows_state(b) == BH_WINDOW_STATE_CLOSING && list_changed(desktop));
    bh_windows_minimize(b);
    bh_windows_remove(b);
    assert(list_changed(desktop) && at(first.right - 1, first.bottom - 1) == A_COLOR);
}

static void check_themes(void) {
    start();
    const uint32_t desktop = open(WIDTH, HEIGHT, DESKTOP_COLOR, NULL);
    const uint32_t a = open(120U, 100U, A_COLOR, "A");
    const bh_rect_t place = bh_windows_place(a);
    const uint32_t dark = at(place.left + 60, place.top - 20);
    assert(take(a) == 0U);
    bh_windows_set_theme(BH_WINDOW_THEME_LIGHT);
    assert(at(place.left + 60, place.top - 20) != dark);
    assert(take(a) == 1U && is(0U, BH_WINDOW_EVENT, BH_WINDOW_EVENT_THEME, BH_WINDOW_THEME_LIGHT));
    assert(take(desktop) == 1U);
    const uint32_t b = open(80U, 80U, B_COLOR, "B"); /* it learns it too */
    assert(take(b) == 1U && is(0U, BH_WINDOW_EVENT, BH_WINDOW_EVENT_THEME, BH_WINDOW_THEME_LIGHT));
    start();
    const uint32_t c = open(80U, 80U, B_COLOR, "C");
    assert(take(c) == 0U && bh_colors()->text == 0xFFFFFFU);
}

int main(void) {
    check_order_and_drawing();
    check_focus();
    check_moving();
    check_closing();
    check_full_queue();
    check_limits();
    check_wheel_and_buttons();
    check_touch();
    check_shortcuts();
    check_keyboard();
    check_keys();
    check_desktop_front();
    check_minimizing();
    check_themes();
    puts("Window tests passed");
    return 0;
}
