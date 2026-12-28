#include "windows.h"

#include <bharat/input/us_keyboard.h>
#include "keyboard.h"

#define MAX_SCREEN_WIDTH 16384U
#define NOBODY (-1)
#define QUEUE_LENGTH 64U
#define THINGS_DOWN 20U
#define TITLE_LENGTH 32U
#define CLOSE_WIDTH 32  /* of the close button, at the right end of the title */
#define MINIMIZE_WIDTH 28 /* of the button left of it, while there is a panel */
#define REACHABLE 48    /* so much of a title always stays on the screen */
#define ARROW_WIDTH 12
#define ARROW_HEIGHT 18

typedef bharat_display_broker_v2_WindowEvent_t event_t;

typedef struct {
    uint16_t type, code;
} held_t;

typedef struct {
    bool used, visible, desktop;
    bool minimized; /* visible, but not in g.order */
    bool wants_text; /* the program said that keys would write something */
    int32_t x, y; /* of the content on the screen */
    int32_t width, height;
    uint32_t *content;
    char title[TITLE_LENGTH];
    event_t events[QUEUE_LENGTH];
    uint32_t first, count;
    held_t down[THINGS_DOWN]; /* the keys, buttons and fingers whose release it must see */
    uint32_t down_count;
    bool close_asked, close_told;
    uint64_t close_deadline_ns;
    bool theme_new, list_new, menu_asked; /* events that the program has not got yet */
} window_t;

/* The part of a window where a press began */
typedef enum { DRAG_NOTHING, DRAG_CONTENT, DRAG_TITLE, DRAG_CLOSE, DRAG_MINIMIZE } drag_t;

/* A press comes from a finger, whose number this is, or from the mouse */
#define MOUSE BH_INPUT_TOUCH_FINGERS
#define SOURCES (MOUSE + 1U)

typedef struct {
    int32_t x, y; /* on the screen */
    bool down;
    int32_t slot; /* of the window whose content it touched first, or NOBODY */
} finger_t;

static struct {
    uint32_t *screen;
    int32_t width, height;
    uint32_t step;
    window_t windows[BH_WINDOWS_MAX];
    uint32_t order[BH_WINDOWS_MAX]; /* slots of the visible windows, the lowest first */
    uint32_t order_count;
    int32_t focus;   /* slot of the window that gets the keys, or NOBODY */
    int32_t pressed; /* slot of the window where the mouse button went down, or where a finger
                        touched the frame. Or NOBODY. */
    uint32_t pressed_by;
    drag_t drag;
    int32_t drag_x, drag_y; /* from the content to the pointer */
    int32_t pointer_x, pointer_y;
    bool pointer_visible;
    uint32_t opened; /* so that the next window does not hide the last one */
    finger_t fingers[BH_INPUT_TOUCH_FINGERS];
    bool alt, shift, super; /* of the real keyboard */
    uint32_t switched;      /* how many windows Alt+Tab went back since Alt went down */

    /* The keyboard on the screen. It comes when a finger touches a window that wants text, or
     * when the user asks for it. */
    bool keyboard_visible, keyboard_asked, last_press_was_touch, keyboard_shift;
    int32_t keyboard_keys[SOURCES]; /* the key that is held, or BH_KEYBOARD_NO_KEY */
    int32_t lifted;                 /* slot of the window that made room for it, or NOBODY */
    int32_t lifted_to, lifted_from; /* its y */

    /* The parts of the desktop that are above all windows */
    int32_t panel_height;
    bh_rect_t changed; /* since bh_windows_take_changed() */
    bh_rect_t menu;
    bool super_alone; /* no other key since Super went down */
    uint32_t theme;
} g;

/* The desktop, or NOBODY */
static int32_t desktop_slot(void) {
    return g.order_count != 0U && g.windows[g.order[0]].desktop ? (int32_t)g.order[0] : NOBODY;
}

/* The windows are above this row */
static int32_t panel_top(void) { return g.height - g.panel_height; }

static bool is_on_front(int32_t x, int32_t y) {
    return desktop_slot() != NOBODY &&
           (y >= panel_top() || (x >= g.menu.left && x < g.menu.right && y >= g.menu.top && y < g.menu.bottom));
}

/* ---- drawing ---- */

static uint32_t edge_color(bool focused) {
    const bh_colors_t *c = bh_colors();
    /* Where a window has the colour of what is behind it, only the edge shows where it ends */
    return bh_paint_mix(c->surface, c->text_dim, c->surface == c->background ? 15U : focused ? 9U : 4U);
}

static bh_rect_t frame_of(const window_t *w) {
    bh_rect_t frame = {w->x, w->y, w->x + w->width, w->y + w->height};
    if (!w->desktop) {
        frame.left -= BH_WINDOW_BORDER;
        frame.top -= BH_WINDOW_TITLE_HEIGHT;
        frame.right += BH_WINDOW_BORDER;
        frame.bottom += BH_WINDOW_BORDER;
    }
    return frame;
}

static void draw_title(uint32_t *line, const bh_rect_t *clip, const window_t *w, int32_t row,
                       bool focused) {
    /* How far the upper corners are cut in the first rows */
    static const uint8_t cut[] = {5U, 3U, 2U, 1U, 1U};
    const bh_rect_t frame = frame_of(w);
    const int32_t inset = row < (int32_t)sizeof(cut) ? cut[row] : 0;
    const uint32_t text = focused ? bh_colors()->text : bh_colors()->text_dim;
    const uint32_t edge = edge_color(focused);
    const uint32_t bar = row >= BH_WINDOW_TITLE_HEIGHT - 2
                             ? (focused ? bh_colors()->primary : bh_colors()->surface)
                             : bh_paint_mix(bh_colors()->surface, bh_colors()->text_dim, focused ? 3U : 0U);
    bh_paint_fill(line, clip, frame.left + inset, frame.right - inset, row == 0 ? edge : bar);
    bh_paint_fill(line, clip, frame.left + inset, frame.left + inset + BH_WINDOW_BORDER, edge);
    bh_paint_fill(line, clip, frame.right - inset - BH_WINDOW_BORDER, frame.right - inset, edge);

    const int32_t close = frame.right - CLOSE_WIDTH;
    const int32_t minimize = close - (g.panel_height != 0 ? MINIMIZE_WIDTH : 0);
    bh_paint_text(line, clip, frame.left + 11, minimize, row - (BH_WINDOW_TITLE_HEIGHT - bh_paint_text_height()) / 2,
              w->title, text);
    if (minimize != close && (row == BH_WINDOW_TITLE_HEIGHT / 2 || row == BH_WINDOW_TITLE_HEIGHT / 2 + 1))
        bh_paint_fill(line, clip, minimize + (MINIMIZE_WIDTH - 10) / 2, minimize + (MINIMIZE_WIDTH + 10) / 2, text);
    /* The cross: two strokes of 10 x 10 pixels */
    const int32_t step = row - (BH_WINDOW_TITLE_HEIGHT - 10) / 2;
    if (step >= 0 && step < 10) {
        const int32_t left = close + (CLOSE_WIDTH - 10) / 2;
        for (int32_t side = -1; side <= 1; ++side) {
            const uint32_t part = side == 0 ? 15U : 5U;
            bh_paint_put(line, clip, left + step + side, text, part);
            bh_paint_put(line, clip, left + 9 - step + side, text, part);
        }
    }
}

static void draw_window(uint32_t *line, const bh_rect_t *clip, const window_t *w, int32_t y,
                        bool focused) {
    const bh_rect_t frame = frame_of(w);
    if (y < frame.top || y >= frame.bottom) return;
    if (y < w->y) {
        draw_title(line, clip, w, y - frame.top, focused);
        return;
    }
    if (!w->desktop)
        bh_paint_fill(line, clip, frame.left, frame.right, edge_color(focused));
    if (y >= w->y + w->height) return;
    const uint32_t *from = w->content + (uint64_t)(uint32_t)(y - w->y) * (uint32_t)w->width;
    const int32_t end = bh_min(w->x + w->width, clip->right);
    for (int32_t x = bh_max(w->x, clip->left); x < end; ++x) line[x] = from[x - w->x];
}

/* The panel and the menu once more, above the windows */
static void draw_front(uint32_t *line, const bh_rect_t *clip, int32_t y) {
    const int32_t slot = desktop_slot();
    if (slot == NOBODY) return;
    const bool panel = y >= panel_top();
    if (!panel && (y < g.menu.top || y >= g.menu.bottom)) return;
    const bh_rect_t part = {panel ? clip->left : bh_max(clip->left, g.menu.left), clip->top,
                            panel ? clip->right : bh_min(clip->right, g.menu.right), clip->bottom};
    draw_window(line, &part, &g.windows[slot], y, false);
}

/* An arrow, as in every desktop: X is the outline and o the inside */
static const char *const g_arrow[ARROW_HEIGHT] = {
    "X           ", "XX          ", "XoX         ", "XooX        ", "XoooX       ",
    "XooooX      ", "XoooooX     ", "XooooooX    ", "XoooooooX   ", "XooooooooX  ",
    "XoooooooooX ", "XooooooXXXXX", "XoooXooX    ", "XooX XooX   ", "XoX  XooX   ",
    "XX    XooX  ", "X     XooX  ", "       XX   "};

static void draw_pointer(uint32_t *line, const bh_rect_t *clip, int32_t y) {
    const int32_t row = y - g.pointer_y;
    if (!g.pointer_visible || row < 0 || row >= ARROW_HEIGHT) return;
    for (int32_t i = 0; i < ARROW_WIDTH; ++i) {
        const char part = g_arrow[row][i];
        if (part != ' ') bh_paint_put(line, clip, g.pointer_x + i, part == 'X' ? 0U : 0xFFFFFFU, 15U);
    }
}

/* The highest window that covers the whole row: nothing below it can be seen */
static uint32_t lowest_visible(const bh_rect_t *clip, int32_t y) {
    for (uint32_t i = g.order_count; i-- > 0U;) {
        const window_t *w = &g.windows[g.order[i]];
        if (y >= w->y && y < w->y + w->height && clip->left >= w->x &&
            clip->right <= w->x + w->width) return i;
    }
    return 0U;
}

static bh_rect_t keyboard_place(void) {
    return (bh_rect_t){0, g.height - bh_keyboard_height(), g.width, g.height};
}

static bool is_on_keyboard(int32_t y) { return g.keyboard_visible && y >= keyboard_place().top; }

static void draw_keyboard(uint32_t *line, const bh_rect_t *clip, int32_t y) {
    if (!is_on_keyboard(y)) return;
    bh_keyboard_look_t look = {.width = g.width, .shift = g.keyboard_shift};
    for (uint32_t i = 0; i < SOURCES; ++i)
        if (g.keyboard_keys[i] != BH_KEYBOARD_NO_KEY) look.pressed |= UINT64_C(1) << g.keyboard_keys[i];
    bh_keyboard_draw(line, clip, &look, y - keyboard_place().top);
}

/* Each row is put together in memory and then copied, so that nothing flickers */
static void redraw(bh_rect_t part) {
    static uint32_t line[MAX_SCREEN_WIDTH];
    const bh_rect_t clip = {bh_max(part.left, 0), bh_max(part.top, 0),
                            bh_min(part.right, g.width), bh_min(part.bottom, g.height)};
    for (int32_t y = clip.top; clip.left < clip.right && y < clip.bottom; ++y) {
        bh_paint_fill(line, &clip, clip.left, clip.right, bh_colors()->background);
        for (uint32_t i = lowest_visible(&clip, y); i < g.order_count; ++i)
            draw_window(line, &clip, &g.windows[g.order[i]], y, (int32_t)g.order[i] == g.focus);
        draw_front(line, &clip, y);
        draw_keyboard(line, &clip, y);
        draw_pointer(line, &clip, y);
        volatile uint32_t *to = g.screen + (uint64_t)(uint32_t)y * g.step;
        for (int32_t x = clip.left; x < clip.right; ++x) to[x] = line[x];
    }
    if (clip.left >= clip.right || clip.top >= clip.bottom) return;
    if (g.changed.left >= g.changed.right) {
        g.changed = clip;
        return;
    }
    g.changed = (bh_rect_t){bh_min(g.changed.left, clip.left), bh_min(g.changed.top, clip.top),
                            bh_max(g.changed.right, clip.right),
                            bh_max(g.changed.bottom, clip.bottom)};
}

bool bh_windows_take_changed(bh_rect_t *out) {
    *out = g.changed;
    g.changed = (bh_rect_t){0};
    return out->left < out->right;
}

static void redraw_window(int32_t slot) {
    if (slot != NOBODY && g.windows[slot].visible) redraw(frame_of(&g.windows[slot]));
}

static bh_rect_t pointer_rect(void) {
    return (bh_rect_t){g.pointer_x, g.pointer_y, g.pointer_x + ARROW_WIDTH,
                       g.pointer_y + ARROW_HEIGHT};
}

/* ---- events for the programs ---- */

static void tell_list_changed(void) {
    const int32_t slot = desktop_slot();
    if (slot != NOBODY) g.windows[slot].list_new = true;
}

/* Every key that is down keeps a place for its release, so a program that does not read its
 * events never finds a key stuck */
static bool has_room(const window_t *w, uint32_t events) {
    return w->count + w->down_count + events <= QUEUE_LENGTH;
}

static void append(window_t *w, uint16_t type, uint16_t code, int32_t value) {
    w->events[(w->first + w->count) % QUEUE_LENGTH] =
        (event_t){.type = type, .code = code, .value = value};
    ++w->count;
}

static void release_held(window_t *w, uint32_t index) {
    append(w, w->down[index].type, w->down[index].code, 0);
    w->down[index] = w->down[--w->down_count];
}

/* A key, a button or the DOWN of a finger. value: 0 released, 1 pressed, 2 repeated. */
static void send_press(int32_t slot, uint16_t type, uint16_t code, int32_t value) {
    if (slot == NOBODY) return;
    window_t *w = &g.windows[slot];
    uint32_t index = 0;
    while (index < w->down_count && (w->down[index].type != type || w->down[index].code != code)) ++index;
    const bool is_down = index < w->down_count;
    if (value == 0) {
        if (is_down) release_held(w, index);
    } else if (is_down) {
        if (value == 2 && has_room(w, 1U)) append(w, type, code, 2);
    } else if (value == 1 && w->down_count < THINGS_DOWN && has_room(w, 2U)) {
        append(w, type, code, 1);
        w->down[w->down_count++] = (held_t){.type = type, .code = code};
    }
}

static bool is_movement(const event_t *event) {
    return event->type == BH_INPUT_EVENT_RELATIVE || event->type == BH_INPUT_EVENT_ABSOLUTE ||
           (event->type == BH_INPUT_EVENT_TOUCH &&
            BH_INPUT_TOUCH_PART(event->code) != BH_INPUT_TOUCH_DOWN);
}

/* Only the last of several positions matters, and the turns of a wheel add up */
static void send_movement(window_t *w, uint16_t type, uint16_t code, int32_t value) {
    for (uint32_t i = w->count; i-- > 0U;) {
        event_t *queued = &w->events[(w->first + i) % QUEUE_LENGTH];
        if (!is_movement(queued)) break;
        if (queued->type != type || queued->code != code) continue;
        const int64_t sum = type == BH_INPUT_EVENT_RELATIVE ? (int64_t)queued->value + value : value;
        queued->value = sum > INT32_MAX ? INT32_MAX : sum < INT32_MIN ? INT32_MIN : (int32_t)sum;
        return;
    }
    if (has_room(w, 1U)) append(w, type, code, value);
}

/* So that the reader, who calculates value * (size - 1) / BH_INPUT_ABSOLUTE_MAX, gets the
 * same pixel */
static int32_t scale(int32_t position, int32_t size) {
    const int32_t last = size - 1;
    const uint64_t inside = (uint64_t)(position < 0 ? 0 : position > last ? last : position);
    /* Unsigned, because the 32-bit builds have no signed 64-bit division */
    return (int32_t)((inside * BH_INPUT_ABSOLUTE_MAX + (uint64_t)last - 1U) / (uint64_t)last);
}

static void send_position(int32_t slot) {
    window_t *w = &g.windows[slot];
    send_movement(w, BH_INPUT_EVENT_ABSOLUTE, BH_INPUT_AXIS_X, scale(g.pointer_x - w->x, w->width));
    send_movement(w, BH_INPUT_EVENT_ABSOLUTE, BH_INPUT_AXIS_Y, scale(g.pointer_y - w->y, w->height));
}

static void send_finger(uint32_t finger) {
    const finger_t *f = &g.fingers[finger];
    window_t *w = &g.windows[f->slot];
    send_movement(w, BH_INPUT_EVENT_TOUCH, BH_INPUT_TOUCH_CODE(finger, BH_INPUT_TOUCH_X),
                  scale(f->x - w->x, w->width));
    send_movement(w, BH_INPUT_EVENT_TOUCH, BH_INPUT_TOUCH_CODE(finger, BH_INPUT_TOUCH_Y),
                  scale(f->y - w->y, w->height));
}

bool bh_windows_has_events(uint32_t slot) {
    const window_t *w = &g.windows[slot];
    return w->count != 0U || (w->close_asked && !w->close_told) || w->theme_new || w->list_new ||
           w->menu_asked;
}

uint32_t bh_windows_take(uint32_t slot, event_t *out, uint32_t max) {
    window_t *w = &g.windows[slot];
    uint32_t taken = 0;
    if (w->close_asked && !w->close_told && max != 0U) {
        out[taken++] = (event_t){.type = BH_WINDOW_EVENT, .code = BH_WINDOW_EVENT_CLOSE};
        w->close_told = true;
    }
    if (w->theme_new && taken < max) {
        out[taken++] = (event_t){.type = BH_WINDOW_EVENT, .code = BH_WINDOW_EVENT_THEME,
                                 .value = (int32_t)g.theme};
        w->theme_new = false;
    }
    if (w->list_new && taken < max) {
        out[taken++] = (event_t){.type = BH_WINDOW_EVENT, .code = BH_WINDOW_EVENT_LIST_CHANGED};
        w->list_new = false;
    }
    if (w->menu_asked && taken < max) {
        out[taken++] = (event_t){.type = BH_WINDOW_EVENT, .code = BH_WINDOW_EVENT_MENU};
        w->menu_asked = false;
    }
    while (taken < max && w->count != 0U) {
        out[taken++] = w->events[w->first];
        w->first = (w->first + 1U) % QUEUE_LENGTH;
        --w->count;
    }
    return taken;
}

/* ---- order and focus ---- */

static void set_focus(int32_t slot) {
    if (g.focus == slot) return;
    const int32_t old = g.focus;
    g.focus = slot;
    tell_list_changed();
    if (old != NOBODY) {
        window_t *w = &g.windows[old];
        while (w->down_count != 0U) release_held(w, w->down_count - 1U);
        for (uint32_t i = 0; i < BH_INPUT_TOUCH_FINGERS; ++i)
            if (g.fingers[i].slot == old) g.fingers[i].slot = NOBODY;
        if (!w->desktop) redraw_window(old);
    }
    if (slot != NOBODY && !g.windows[slot].desktop) redraw_window(slot);
    if (g.keyboard_shift) {
        g.keyboard_shift = false;
        if (g.keyboard_visible) redraw(keyboard_place());
    }
}

static void take_out_of_order(uint32_t slot) {
    uint32_t kept = 0;
    for (uint32_t i = 0; i < g.order_count; ++i)
        if (g.order[i] != slot) g.order[kept++] = g.order[i];
    g.order_count = kept;
}

static void raise(uint32_t slot) {
    if (g.windows[slot].desktop || g.order[g.order_count - 1U] == slot) return;
    take_out_of_order(slot);
    g.order[g.order_count++] = slot;
    redraw_window((int32_t)slot);
}

static void show(uint32_t slot) {
    window_t *w = &g.windows[slot];
    w->visible = true;
    if (w->desktop) { /* below the others */
        for (uint32_t i = g.order_count; i > 0U; --i) g.order[i] = g.order[i - 1U];
        g.order[0] = slot;
        ++g.order_count;
        if (g.focus == NOBODY) set_focus((int32_t)slot);
    } else {
        g.order[g.order_count++] = slot;
        /* A new window must not catch what the user is typing or dragging somewhere else */
        const bool busy = g.pressed != NOBODY ||
                          (g.focus != NOBODY && g.windows[g.focus].down_count != 0U);
        if (!busy) set_focus((int32_t)slot);
        tell_list_changed();
    }
    redraw_window((int32_t)slot);
}

int32_t bh_windows_free_slot(void) {
    for (uint32_t i = 0; i < BH_WINDOWS_MAX; ++i)
        if (!g.windows[i].used) return (int32_t)i;
    return NOBODY;
}

void bh_windows_init(uint32_t *screen, uint32_t width, uint32_t height, uint32_t step) {
    __builtin_memset(&g, 0, sizeof(g));
    g.screen = screen;
    g.width = (int32_t)width;
    g.height = (int32_t)height;
    g.step = step;
    g.focus = g.pressed = g.lifted = NOBODY;
    for (uint32_t i = 0; i < BH_INPUT_TOUCH_FINGERS; ++i) g.fingers[i].slot = NOBODY;
    for (uint32_t i = 0; i < SOURCES; ++i) g.keyboard_keys[i] = BH_KEYBOARD_NO_KEY;
    g.pointer_x = g.width / 2;
    g.pointer_y = g.height / 2;
    bh_colors_set_theme(BH_WINDOW_THEME_DARK);
}

void bh_windows_add(uint32_t slot, const bh_window_shape_t *shape, uint32_t *content) {
    window_t *w = &g.windows[slot];
    __builtin_memset(w, 0, sizeof(*w));
    w->used = true;
    w->desktop = shape->desktop;
    w->width = (int32_t)shape->width;
    w->height = (int32_t)shape->height;
    w->content = content;
    w->theme_new = g.theme != BH_WINDOW_THEME_DARK;
    for (uint32_t i = 0; i < TITLE_LENGTH - 1U && shape->title[i] != '\0'; ++i) {
        const uint8_t letter = (uint8_t)shape->title[i];
        w->title[i] = letter >= ' ' && letter <= '~' ? (char)letter : '?';
    }
    if (w->desktop) return;
    /* Steps down to the right, starting right of the middle, and inside the screen */
    const int32_t step = (int32_t)(g.opened++ % 4U);
    w->x = bh_max(BH_WINDOW_BORDER, bh_min(g.width * 7 / 20 + step * g.width / 8,
                                           g.width - w->width - BH_WINDOW_BORDER));
    w->y = bh_max(BH_WINDOW_TITLE_HEIGHT, bh_min(g.height / 6 + step * g.height / 6,
                                                panel_top() - w->height - BH_WINDOW_BORDER));
}

static void move_window(uint32_t slot, int32_t x, int32_t y) {
    window_t *w = &g.windows[slot];
    const bh_rect_t old = frame_of(w);
    w->x = bh_max(REACHABLE - w->width, bh_min(x, g.width - REACHABLE));
    w->y = bh_max(BH_WINDOW_TITLE_HEIGHT, bh_min(y, panel_top()));
    const bh_rect_t new = frame_of(w);
    if (old.left == new.left && old.top == new.top) return;
    /* It moves in small steps, so both places are nearly the same */
    redraw((bh_rect_t){bh_min(old.left, new.left), bh_min(old.top, new.top),
                       bh_max(old.right, new.right), bh_max(old.bottom, new.bottom)});
}

/* ---- the keyboard on the screen ---- */

/* The window that gets the keys must not be below the keyboard */
static void make_room(void) {
    if (g.lifted != NOBODY && (!g.keyboard_visible || g.lifted != g.focus)) {
        const int32_t slot = g.lifted;
        g.lifted = NOBODY;
        /* The user may have moved it since */
        if (g.windows[slot].y == g.lifted_to) move_window((uint32_t)slot, g.windows[slot].x, g.lifted_from);
    }
    if (!g.keyboard_visible || g.focus == NOBODY || g.lifted == g.focus) return;
    const window_t *w = &g.windows[g.focus];
    const int32_t too_low = frame_of(w).bottom - keyboard_place().top;
    if (w->desktop || too_low <= 0) return;
    g.lifted = g.focus;
    g.lifted_from = w->y;
    move_window((uint32_t)g.focus, w->x, w->y - too_low);
    g.lifted_to = w->y;
}

static bool is_anything_pressed(void) {
    for (uint32_t i = 0; i < BH_INPUT_TOUCH_FINGERS; ++i)
        if (g.fingers[i].down) return true;
    return g.pressed != NOBODY || g.keyboard_keys[MOUSE] != BH_KEYBOARD_NO_KEY;
}

/* Shows or hides it. Not while something is pressed, because then nothing may move away from
 * under the finger. */
static void update_keyboard(void) {
    if (is_anything_pressed()) return;
    const bool wanted = g.focus != NOBODY &&
        (g.keyboard_asked || (g.last_press_was_touch && g.windows[g.focus].wants_text));
    if (wanted != g.keyboard_visible) {
        g.keyboard_visible = wanted;
        redraw(keyboard_place());
    }
    make_room();
}

static void redraw_key(int32_t key) {
    const bh_rect_t all = keyboard_place(), place = bh_keyboard_key_place(g.width, key);
    redraw((bh_rect_t){place.left, all.top + place.top, place.right, all.top + place.bottom});
}

static void set_keyboard_shift(bool shift) {
    if (g.keyboard_shift == shift) return;
    g.keyboard_shift = shift;
    send_press(g.focus, BH_INPUT_EVENT_KEY, BH_KEY_LEFT_SHIFT, shift ? 1 : 0);
    redraw(keyboard_place());
}

static void hide_keyboard(void) {
    set_keyboard_shift(false);
    g.keyboard_asked = g.last_press_was_touch = false;
    update_keyboard();
}

static void press_key(uint32_t source, int32_t x, int32_t y) {
    const int32_t key = bh_keyboard_key_at(g.width, x, y - keyboard_place().top);
    if (key == BH_KEYBOARD_NO_KEY || g.keyboard_keys[source] != BH_KEYBOARD_NO_KEY) return;
    const uint16_t code = bh_keyboard_code(key);
    g.keyboard_keys[source] = key;
    redraw_key(key);
    if (code == BH_KEY_LEFT_SHIFT) {
        set_keyboard_shift(!g.keyboard_shift); /* for the next key */
    } else if (code != BH_KEYBOARD_HIDE) {
        send_press(g.focus, BH_INPUT_EVENT_KEY, code, 1);
    }
}

static void lift_key(uint32_t source) {
    const int32_t key = g.keyboard_keys[source];
    if (key == BH_KEYBOARD_NO_KEY) return;
    const uint16_t code = bh_keyboard_code(key);
    g.keyboard_keys[source] = BH_KEYBOARD_NO_KEY;
    redraw_key(key);
    if (code == BH_KEYBOARD_HIDE) {
        hide_keyboard();
    } else if (code != BH_KEY_LEFT_SHIFT) {
        send_press(g.focus, BH_INPUT_EVENT_KEY, code, 0);
        set_keyboard_shift(false);
    }
}

void bh_windows_set_wants_text(uint32_t slot, bool wants_text) {
    g.windows[slot].wants_text = wants_text;
    update_keyboard();
}

int32_t bh_windows_keyboard_top(void) { return g.keyboard_visible ? keyboard_place().top : g.height; }

void bh_windows_remove(uint32_t slot) {
    window_t *w = &g.windows[slot];
    const bh_rect_t frame = frame_of(w);
    const bool visible = w->visible;
    take_out_of_order(slot);
    if (g.pressed == (int32_t)slot) {
        g.pressed = NOBODY;
        g.drag = DRAG_NOTHING;
    }
    for (uint32_t i = 0; i < BH_INPUT_TOUCH_FINGERS; ++i)
        if (g.fingers[i].slot == (int32_t)slot) g.fingers[i].slot = NOBODY;
    if (g.lifted == (int32_t)slot) g.lifted = NOBODY;
    if (w->desktop) {
        g.panel_height = 0;
        g.menu = (bh_rect_t){0};
    }
    w->used = w->visible = false;
    w->content = NULL;
    if (g.focus == (int32_t)slot) {
        g.focus = NOBODY;
        if (g.order_count != 0U) set_focus((int32_t)g.order[g.order_count - 1U]);
    }
    if (visible) redraw(frame);
    tell_list_changed();
    update_keyboard();
}

void bh_windows_update(uint32_t slot, const bh_rect_t *part) {
    const window_t *w = &g.windows[slot];
    if (!w->visible) {
        show(slot);
        return;
    }
    redraw((bh_rect_t){w->x + part->left, w->y + part->top, w->x + part->right,
                       w->y + part->bottom});
}

bool bh_windows_is_visible(uint32_t slot) { return g.windows[slot].visible; }

bh_rect_t bh_windows_place(uint32_t slot) {
    const window_t *w = &g.windows[slot];
    return (bh_rect_t){w->x, w->y, w->x + w->width, w->y + w->height};
}

const char *bh_windows_title(uint32_t slot) { return g.windows[slot].title; }

/* ---- what the desktop asks for ---- */

uint32_t bh_windows_state(uint32_t slot) {
    const window_t *w = &g.windows[slot];
    return (g.focus == (int32_t)slot ? BH_WINDOW_STATE_FOCUSED : 0U) |
           (w->minimized ? BH_WINDOW_STATE_MINIMIZED : 0U) |
           (w->close_asked ? BH_WINDOW_STATE_CLOSING : 0U);
}

void bh_windows_minimize(uint32_t slot) {
    window_t *w = &g.windows[slot];
    if (!w->visible || w->desktop || w->minimized) return;
    if (g.pressed == (int32_t)slot) {
        g.pressed = NOBODY;
        g.drag = DRAG_NOTHING;
    }
    w->minimized = true;
    take_out_of_order(slot);
    if (g.focus == (int32_t)slot)
        set_focus(g.order_count != 0U ? (int32_t)g.order[g.order_count - 1U] : NOBODY);
    redraw(frame_of(w));
    tell_list_changed();
    update_keyboard();
}

static void focus_and_raise(int32_t slot) {
    set_focus(slot);
    raise((uint32_t)slot);
}

void bh_windows_activate(uint32_t slot) {
    window_t *w = &g.windows[slot];
    if (!w->visible) return;
    if (w->minimized) {
        w->minimized = false;
        g.order[g.order_count++] = slot;
        redraw_window((int32_t)slot);
    }
    focus_and_raise((int32_t)slot);
    update_keyboard();
}

void bh_windows_set_front(int32_t panel_height, const bh_rect_t *menu) {
    const bool same_panel = g.panel_height == panel_height;
    const bh_rect_t old_menu = g.menu;
    g.panel_height = panel_height;
    g.menu = *menu;
    if (same_panel) {
        redraw(old_menu);
        redraw(g.menu);
        return;
    }
    for (uint32_t i = 0; i < BH_WINDOWS_MAX; ++i)
        if (g.windows[i].visible && !g.windows[i].desktop)
            move_window(i, g.windows[i].x, g.windows[i].y);
    redraw((bh_rect_t){0, 0, g.width, g.height}); /* the titles have another button now */
}

void bh_windows_set_theme(uint32_t theme) {
    g.theme = theme;
    bh_colors_set_theme(theme);
    for (uint32_t i = 0; i < BH_WINDOWS_MAX; ++i) g.windows[i].theme_new = true;
    redraw((bh_rect_t){0, 0, g.width, g.height});
}

/* ---- the user ---- */

static int32_t window_at(int32_t x, int32_t y) {
    if (is_on_front(x, y)) return desktop_slot();
    for (uint32_t i = g.order_count; i-- > 0U;) {
        const bh_rect_t frame = frame_of(&g.windows[g.order[i]]);
        if (x >= frame.left && x < frame.right && y >= frame.top && y < frame.bottom)
            return (int32_t)g.order[i];
    }
    return NOBODY;
}

static drag_t part_at(const window_t *w, int32_t x, int32_t y) {
    if (x >= w->x && x < w->x + w->width && y >= w->y && y < w->y + w->height) return DRAG_CONTENT;
    if (y >= w->y) return DRAG_NOTHING; /* the border */
    const int32_t close = w->x + w->width + BH_WINDOW_BORDER - CLOSE_WIDTH;
    if (x >= close) return DRAG_CLOSE;
    return g.panel_height != 0 && x >= close - MINIMIZE_WIDTH ? DRAG_MINIMIZE : DRAG_TITLE;
}

/* Something was pressed at x, y in a window. True if it was in the content, which is then for
 * the program. The frame is for the broker. */
static bool press_window(int32_t slot, uint32_t source, int32_t x, int32_t y) {
    const window_t *w = &g.windows[slot];
    const drag_t part = part_at(w, x, y);
    if (!is_on_front(x, y)) focus_and_raise(slot);
    if (g.pressed == NOBODY && (source == MOUSE || part != DRAG_CONTENT)) {
        g.pressed = slot;
        g.pressed_by = source;
        g.drag = part;
        g.drag_x = x - w->x;
        g.drag_y = y - w->y;
    }
    return part == DRAG_CONTENT;
}

static void drag_window(uint32_t source, int32_t x, int32_t y) {
    if (g.pressed != NOBODY && g.pressed_by == source && g.drag == DRAG_TITLE)
        move_window((uint32_t)g.pressed, x - g.drag_x, y - g.drag_y);
}

static void ask_to_close(int32_t slot, uint64_t now_ns) {
    window_t *w = &g.windows[slot];
    if (w->desktop || w->close_asked) return;
    w->close_asked = true;
    w->close_deadline_ns = now_ns + BH_WINDOW_CLOSE_NS;
    tell_list_changed();
}

void bh_windows_close(uint32_t slot, uint64_t now_ns) { ask_to_close((int32_t)slot, now_ns); }

static void end_press(uint32_t source, int32_t x, int32_t y, uint64_t now_ns) {
    const int32_t slot = g.pressed;
    if (slot == NOBODY || g.pressed_by != source) return;
    const drag_t drag = g.drag;
    const bool inside = window_at(x, y) == slot && part_at(&g.windows[slot], x, y) == drag;
    g.pressed = NOBODY;
    g.drag = DRAG_NOTHING;
    if (inside && drag == DRAG_CLOSE) ask_to_close(slot, now_ns);
    if (inside && drag == DRAG_MINIMIZE) bh_windows_minimize((uint32_t)slot);
}

/* The window whose content is at x, y, or NOBODY */
static int32_t content_at(int32_t x, int32_t y) {
    const int32_t slot = is_on_keyboard(y) ? NOBODY : window_at(x, y);
    return slot != NOBODY && part_at(&g.windows[slot], x, y) == DRAG_CONTENT ? slot : NOBODY;
}

static void move_pointer(int32_t x, int32_t y) {
    const bh_rect_t old = pointer_rect();
    const bool was_visible = g.pointer_visible;
    x = bh_max(0, bh_min(x, g.width - 1));
    y = bh_max(0, bh_min(y, g.height - 1));
    if (was_visible && x == g.pointer_x && y == g.pointer_y) return;
    g.pointer_x = x;
    g.pointer_y = y;
    g.pointer_visible = true;
    if (was_visible) redraw(old);
    redraw(pointer_rect());

    drag_window(MOUSE, x, y);
    const bool pressed = g.pressed != NOBODY && g.pressed_by == MOUSE;
    /* While the button is down the window gets the positions outside of it too */
    const int32_t slot = !pressed ? content_at(x, y) : g.drag == DRAG_CONTENT ? g.pressed : NOBODY;
    if (slot != NOBODY) send_position(slot);
}

static void press_button(uint16_t code) {
    if (g.pressed != NOBODY && g.pressed_by == MOUSE) return;
    if (is_on_keyboard(g.pointer_y)) {
        press_key(MOUSE, g.pointer_x, g.pointer_y);
        return;
    }
    g.last_press_was_touch = false;
    const int32_t slot = window_at(g.pointer_x, g.pointer_y);
    if (slot == NOBODY || !press_window(slot, MOUSE, g.pointer_x, g.pointer_y)) return;
    send_position(slot);
    send_press(slot, BH_INPUT_EVENT_KEY, code, 1);
}

static void release_button(uint16_t code, uint64_t now_ns) {
    lift_key(MOUSE);
    if (g.pressed_by == MOUSE) send_press(g.pressed, BH_INPUT_EVENT_KEY, code, 0);
    end_press(MOUSE, g.pointer_x, g.pointer_y, now_ns);
    update_keyboard();
}

/* The right, middle and side buttons are for the program alone */
static void take_other_button(uint16_t code, int32_t value) {
    if (value == 0) {
        for (uint32_t i = 0; i < g.order_count; ++i)
            send_press((int32_t)g.order[i], BH_INPUT_EVENT_KEY, code, 0);
        return;
    }
    const int32_t slot = content_at(g.pointer_x, g.pointer_y);
    if (slot == NOBODY || value != 1) return;
    if (!is_on_front(g.pointer_x, g.pointer_y)) focus_and_raise(slot);
    send_position(slot);
    send_press(slot, BH_INPUT_EVENT_KEY, code, 1);
}

static void turn_wheel(uint16_t axis, int32_t notches) {
    const int32_t slot = content_at(g.pointer_x, g.pointer_y);
    if (slot != NOBODY) send_movement(&g.windows[slot], BH_INPUT_EVENT_RELATIVE, axis, notches);
}

/* ---- touch ---- */

static void put_finger_down(uint32_t finger) {
    finger_t *f = &g.fingers[finger];
    f->down = true;
    if (g.pointer_visible) { /* a finger needs no arrow */
        g.pointer_visible = false;
        redraw(pointer_rect());
    }
    if (is_on_keyboard(f->y)) {
        press_key(finger, f->x, f->y);
        return;
    }
    if (!is_on_front(f->x, f->y)) g.last_press_was_touch = true;
    const int32_t slot = window_at(f->x, f->y);
    if (slot == NOBODY || !press_window(slot, finger, f->x, f->y)) return;
    f->slot = slot;
    send_finger(finger);
    send_press(slot, BH_INPUT_EVENT_TOUCH, BH_INPUT_TOUCH_CODE(finger, BH_INPUT_TOUCH_DOWN), 1);
}

static void lift_finger(uint32_t finger, uint64_t now_ns) {
    finger_t *f = &g.fingers[finger];
    f->down = false;
    lift_key(finger);
    send_press(f->slot, BH_INPUT_EVENT_TOUCH, BH_INPUT_TOUCH_CODE(finger, BH_INPUT_TOUCH_DOWN), 0);
    f->slot = NOBODY;
    end_press(finger, f->x, f->y, now_ns);
    update_keyboard();
}

/* ---- shortcuts ---- */

/* Alt+Tab goes to the window that was used before, and again and again to earlier ones while
 * Alt stays down. With Shift the highest window goes below all others. */
static void switch_window(void) {
    const uint32_t first = g.order_count != 0U && g.windows[g.order[0]].desktop ? 1U : 0U;
    const uint32_t count = g.order_count - first;
    if (count == 0U) return;
    uint32_t *windows = &g.order[first];
    const uint32_t top = windows[count - 1U];
    if ((int32_t)top != g.focus) {
        focus_and_raise((int32_t)top);
    } else if (g.shift) {
        for (uint32_t i = count - 1U; i > 0U; --i) windows[i] = windows[i - 1U];
        windows[0] = top;
        set_focus((int32_t)windows[count - 1U]);
        redraw_window((int32_t)top);
    } else {
        if (g.switched + 1U < count) ++g.switched;
        focus_and_raise((int32_t)windows[count - 1U - g.switched]);
    }
    update_keyboard();
}

static bool take_shortcut(uint16_t code, uint64_t now_ns) {
    if (g.alt && code == BH_KEY_TAB) {
        switch_window();
    } else if (g.alt && code == BH_KEY_F4) {
        if (g.focus != NOBODY) ask_to_close(g.focus, now_ns);
    } else if (g.super && code == BH_KEY_K) {
        if (g.keyboard_visible) {
            hide_keyboard();
        } else {
            g.keyboard_asked = true;
            update_keyboard();
        }
    } else {
        return false;
    }
    return true;
}

static void take_key(uint16_t code, int32_t value, uint64_t now_ns) {
    const bool down = value != 0;
    if (code == BH_KEY_LEFT_ALT || code == BH_KEY_RIGHT_ALT) {
        g.alt = down;
        if (!down) g.switched = 0U;
    }
    if (code == BH_KEY_LEFT_SHIFT || code == BH_KEY_RIGHT_SHIFT) g.shift = down;
    const bool is_super = code == BH_KEY_LEFT_SUPER || code == BH_KEY_RIGHT_SUPER;
    if (is_super) g.super = down;
    if (value == 1) g.super_alone = is_super;
    if (is_super && value == 0 && g.super_alone && desktop_slot() != NOBODY)
        g.windows[desktop_slot()].menu_asked = true;
    /* The program sees neither the press nor, because of that, the release */
    if (value == 1 && take_shortcut(code, now_ns)) return;
    send_press(g.focus, BH_INPUT_EVENT_KEY, code, value);
}

/* ---- all events ---- */

static int32_t pixel(int32_t value, int32_t size) {
    const uint64_t part = value < 0 ? 0U : (uint32_t)value;
    const uint64_t at = part * (uint32_t)(size - 1) / BH_INPUT_ABSOLUTE_MAX;
    return at >= (uint32_t)size ? size - 1 : (int32_t)at;
}

static void take_touch(uint16_t code, int32_t value, uint64_t now_ns) {
    const uint32_t finger = BH_INPUT_TOUCH_FINGER(code);
    if (finger >= BH_INPUT_TOUCH_FINGERS) return;
    finger_t *f = &g.fingers[finger];
    switch (BH_INPUT_TOUCH_PART(code)) {
    case BH_INPUT_TOUCH_X: f->x = pixel(value, g.width); break;
    case BH_INPUT_TOUCH_Y: f->y = pixel(value, g.height); break;
    case BH_INPUT_TOUCH_DOWN:
        if (value != 0 && !f->down) put_finger_down(finger);
        if (value == 0 && f->down) lift_finger(finger, now_ns);
        return;
    default: return;
    }
    if (f->slot != NOBODY) send_finger(finger);
    drag_window(finger, f->x, f->y);
}

static void take_relative(uint16_t axis, int32_t value) {
    if (axis == BH_INPUT_AXIS_WHEEL || axis == BH_INPUT_AXIS_WHEEL_SIDEWAYS) turn_wheel(axis, value);
    if (axis > BH_INPUT_AXIS_Y) return;
    const bool vertical = axis == BH_INPUT_AXIS_Y;
    const int64_t to = (int64_t)value + (vertical ? g.pointer_y : g.pointer_x);
    const int32_t at = to < 0 ? 0 : to > (int64_t)MAX_SCREEN_WIDTH ? (int32_t)MAX_SCREEN_WIDTH : (int32_t)to;
    move_pointer(vertical ? g.pointer_x : at, vertical ? at : g.pointer_y);
}

void bh_windows_input(const bh_input_service_event_t *event, uint64_t now_ns) {
    const uint16_t code = event->code;
    const int32_t value = event->value;
    switch (event->type) {
    case BH_INPUT_EVENT_KEY:
        if (code == BH_BUTTON_LEFT || code == BH_BUTTON_TOUCH) {
            if (value == 1) press_button(code);
            if (value == 0) release_button(code, now_ns);
        } else if (code > BH_BUTTON_LEFT && code <= BH_BUTTON_LAST) {
            take_other_button(code, value);
        } else if (code < BH_BUTTON_FIRST) {
            take_key(code, value, now_ns);
        }
        break;
    case BH_INPUT_EVENT_RELATIVE: take_relative(code, value); break;
    case BH_INPUT_EVENT_ABSOLUTE:
        if (code == BH_INPUT_AXIS_X) move_pointer(pixel(value, g.width), g.pointer_y);
        if (code == BH_INPUT_AXIS_Y) move_pointer(g.pointer_x, pixel(value, g.height));
        break;
    case BH_INPUT_EVENT_TOUCH: take_touch(code, value, now_ns); break;
    default: break;
    }
}

bool bh_windows_close_overdue(uint32_t slot, uint64_t now_ns) {
    const window_t *w = &g.windows[slot];
    return w->used && w->close_asked && now_ns >= w->close_deadline_ns;
}
