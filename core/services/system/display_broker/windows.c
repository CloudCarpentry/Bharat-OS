#include "windows.h"

#include "bharat/ui/theme_tokens.h" /* generated from delivery/assets/themes */
#include "bharat/ui/title_font.h"   /* generated from a font of LVGL */

#define MAX_SCREEN_WIDTH 16384U
#define NOBODY (-1)
#define KEY_BUTTON_LEFT 0x110U /* codes of Linux input events */
#define KEY_BUTTON_TOUCH 0x14AU
#define FIRST_BUTTON 0x100U
#define QUEUE_LENGTH 64U
#define KEYS_DOWN 8U
#define TITLE_LENGTH 32U
#define CLOSE_WIDTH 32  /* of the close button, at the right end of the title */
#define REACHABLE 48    /* so much of a title always stays on the screen */
#define ARROW_WIDTH 12
#define ARROW_HEIGHT 18

typedef bharat_display_broker_v2_WindowEvent_t event_t;

typedef struct {
    bool used, visible, desktop;
    int32_t x, y; /* of the content on the screen */
    int32_t width, height;
    uint32_t *content;
    char title[TITLE_LENGTH];
    event_t events[QUEUE_LENGTH];
    uint32_t first, count;
    uint16_t down[KEYS_DOWN]; /* the keys and buttons whose release the program must see */
    uint32_t down_count;
    bool close_asked, close_told;
    uint64_t close_deadline_ns;
} window_t;

typedef enum { DRAG_NOTHING, DRAG_CONTENT, DRAG_TITLE, DRAG_CLOSE } drag_t;

static struct {
    uint32_t *screen;
    int32_t width, height;
    uint32_t step;
    window_t windows[BH_WINDOWS_MAX];
    uint32_t order[BH_WINDOWS_MAX]; /* slots of the visible windows, the lowest first */
    uint32_t order_count;
    int32_t focus;   /* slot of the window that gets the keys, or NOBODY */
    int32_t pressed; /* slot of the window where the button went down, or NOBODY */
    drag_t drag;
    int32_t drag_x, drag_y; /* from the content to the pointer */
    int32_t pointer_x, pointer_y;
    bool pointer_visible;
    uint32_t opened; /* so that the next window does not hide the last one */
} g;

/* ---- drawing ---- */

static int32_t min_of(int32_t a, int32_t b) { return a < b ? a : b; }
static int32_t max_of(int32_t a, int32_t b) { return a > b ? a : b; }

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

/* part: 0 to 15 */
static uint32_t mix(uint32_t back, uint32_t front, uint32_t part) {
    uint32_t mixed = 0U;
    for (uint32_t shift = 0U; shift < 24U; shift += 8U) {
        const uint32_t from = (back >> shift) & 0xFFU, to = (front >> shift) & 0xFFU;
        mixed |= ((from * (15U - part) + to * part) / 15U) << shift;
    }
    return mixed;
}

static void put(uint32_t *line, const bh_rect_t *clip, int32_t x, uint32_t color, uint32_t part) {
    if (x >= clip->left && x < clip->right) line[x] = mix(line[x], color, part);
}

static void fill(uint32_t *line, const bh_rect_t *clip, int32_t from, int32_t to, uint32_t color) {
    for (int32_t x = max_of(from, clip->left); x < min_of(to, clip->right); ++x) line[x] = color;
}

/* One row of the text. row: from the top of the line. */
static void draw_text(uint32_t *line, const bh_rect_t *clip, int32_t x, int32_t end, int32_t row,
                      const char *text, uint32_t color) {
    int32_t pen = x * 16;
    for (; *text != '\0'; ++text) {
        const bh_title_glyph_t *glyph = &bh_title_glyphs[(uint8_t)*text - BH_TITLE_FONT_FIRST];
        const int32_t left = (pen + 8) / 16 + glyph->left;
        const int32_t top = BH_TITLE_FONT_HEIGHT - BH_TITLE_FONT_BASE_LINE - glyph->bottom -
                            glyph->height;
        if (left + glyph->width > end) return;
        if (row >= top && row < top + glyph->height) {
            const uint32_t at = (uint32_t)(row - top) * glyph->width;
            for (uint32_t i = 0; i < glyph->width; ++i) {
                const uint8_t two = bh_title_bitmap[glyph->bitmap + (at + i) / 2U];
                put(line, clip, left + (int32_t)i, color, (at + i) % 2U == 0U ? two >> 4 : two & 15U);
            }
        }
        pen += glyph->advance;
    }
}

static void draw_title(uint32_t *line, const bh_rect_t *clip, const window_t *w, int32_t row,
                       bool focused) {
    /* How far the upper corners are cut in the first rows */
    static const uint8_t cut[] = {5U, 3U, 2U, 1U, 1U};
    const bh_rect_t frame = frame_of(w);
    const int32_t inset = row < (int32_t)sizeof(cut) ? cut[row] : 0;
    const uint32_t text = focused ? BH_THEME_COLOR_TEXT : BH_THEME_COLOR_TEXT_DIM;
    const uint32_t edge = mix(BH_THEME_COLOR_SURFACE, BH_THEME_COLOR_TEXT_DIM, focused ? 9U : 4U);
    const uint32_t bar = row >= BH_WINDOW_TITLE_HEIGHT - 2
                             ? (focused ? BH_THEME_COLOR_PRIMARY : BH_THEME_COLOR_SURFACE)
                             : mix(BH_THEME_COLOR_SURFACE, BH_THEME_COLOR_TEXT_DIM, focused ? 3U : 0U);
    fill(line, clip, frame.left + inset, frame.right - inset, row == 0 ? edge : bar);
    fill(line, clip, frame.left + inset, frame.left + inset + BH_WINDOW_BORDER, edge);
    fill(line, clip, frame.right - inset - BH_WINDOW_BORDER, frame.right - inset, edge);

    const int32_t close = frame.right - CLOSE_WIDTH;
    draw_text(line, clip, frame.left + 11, close, row - (BH_WINDOW_TITLE_HEIGHT - BH_TITLE_FONT_HEIGHT) / 2,
              w->title, text);
    /* The cross: two strokes of 10 x 10 pixels */
    const int32_t step = row - (BH_WINDOW_TITLE_HEIGHT - 10) / 2;
    if (step >= 0 && step < 10) {
        const int32_t left = close + (CLOSE_WIDTH - 10) / 2;
        for (int32_t side = -1; side <= 1; ++side) {
            const uint32_t part = side == 0 ? 15U : 5U;
            put(line, clip, left + step + side, text, part);
            put(line, clip, left + 9 - step + side, text, part);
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
        fill(line, clip, frame.left, frame.right,
             mix(BH_THEME_COLOR_SURFACE, BH_THEME_COLOR_TEXT_DIM, focused ? 9U : 4U));
    if (y >= w->y + w->height) return;
    const uint32_t *from = w->content + (uint64_t)(uint32_t)(y - w->y) * (uint32_t)w->width;
    const int32_t end = min_of(w->x + w->width, clip->right);
    for (int32_t x = max_of(w->x, clip->left); x < end; ++x) line[x] = from[x - w->x];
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
        if (part != ' ') put(line, clip, g.pointer_x + i, part == 'X' ? 0U : 0xFFFFFFU, 15U);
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

/* Each row is put together in memory and then copied, so that nothing flickers */
static void redraw(bh_rect_t part) {
    static uint32_t line[MAX_SCREEN_WIDTH];
    const bh_rect_t clip = {max_of(part.left, 0), max_of(part.top, 0),
                            min_of(part.right, g.width), min_of(part.bottom, g.height)};
    for (int32_t y = clip.top; clip.left < clip.right && y < clip.bottom; ++y) {
        fill(line, &clip, clip.left, clip.right, BH_THEME_COLOR_BACKGROUND);
        for (uint32_t i = lowest_visible(&clip, y); i < g.order_count; ++i)
            draw_window(line, &clip, &g.windows[g.order[i]], y, (int32_t)g.order[i] == g.focus);
        draw_pointer(line, &clip, y);
        volatile uint32_t *to = g.screen + (uint64_t)(uint32_t)y * g.step;
        for (int32_t x = clip.left; x < clip.right; ++x) to[x] = line[x];
    }
}

static void redraw_window(int32_t slot) {
    if (slot != NOBODY && g.windows[slot].visible) redraw(frame_of(&g.windows[slot]));
}

static bh_rect_t pointer_rect(void) {
    return (bh_rect_t){g.pointer_x, g.pointer_y, g.pointer_x + ARROW_WIDTH,
                       g.pointer_y + ARROW_HEIGHT};
}

/* ---- events for the programs ---- */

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

static void release_key(window_t *w, uint32_t index) {
    append(w, BH_INPUT_EVENT_KEY, w->down[index], 0);
    w->down[index] = w->down[--w->down_count];
}

static void send_key(int32_t slot, uint16_t code, int32_t value) {
    if (slot == NOBODY) return;
    window_t *w = &g.windows[slot];
    uint32_t index = 0;
    while (index < w->down_count && w->down[index] != code) ++index;
    const bool is_down = index < w->down_count;
    if (value == 0) {
        if (is_down) release_key(w, index);
    } else if (is_down) {
        if (value == 2 && has_room(w, 1U)) append(w, BH_INPUT_EVENT_KEY, code, 2);
    } else if (value == 1 && w->down_count < KEYS_DOWN && has_room(w, 2U)) {
        append(w, BH_INPUT_EVENT_KEY, code, 1);
        w->down[w->down_count++] = code;
    }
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
    const int32_t x = scale(g.pointer_x - w->x, w->width);
    const int32_t y = scale(g.pointer_y - w->y, w->height);
    if (w->count >= 2U) { /* only the last of several movements matters */
        event_t *last_y = &w->events[(w->first + w->count - 1U) % QUEUE_LENGTH];
        event_t *last_x = &w->events[(w->first + w->count - 2U) % QUEUE_LENGTH];
        if (last_x->type == BH_INPUT_EVENT_ABSOLUTE && last_y->type == BH_INPUT_EVENT_ABSOLUTE) {
            last_x->value = x;
            last_y->value = y;
            return;
        }
    }
    if (!has_room(w, 2U)) return;
    append(w, BH_INPUT_EVENT_ABSOLUTE, BH_INPUT_AXIS_X, x);
    append(w, BH_INPUT_EVENT_ABSOLUTE, BH_INPUT_AXIS_Y, y);
}

uint32_t bh_windows_take(uint32_t slot, event_t *out, uint32_t max) {
    window_t *w = &g.windows[slot];
    uint32_t taken = 0;
    if (w->close_asked && !w->close_told && max != 0U) {
        out[taken++] = (event_t){.type = BH_WINDOW_EVENT, .code = BH_WINDOW_EVENT_CLOSE};
        w->close_told = true;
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
    if (old != NOBODY) {
        window_t *w = &g.windows[old];
        while (w->down_count != 0U) release_key(w, w->down_count - 1U);
        if (!w->desktop) redraw_window(old);
    }
    if (slot != NOBODY && !g.windows[slot].desktop) redraw_window(slot);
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
    g.focus = g.pressed = NOBODY;
    g.pointer_x = g.width / 2;
    g.pointer_y = g.height / 2;
}

void bh_windows_add(uint32_t slot, const bh_window_shape_t *shape, uint32_t *content) {
    window_t *w = &g.windows[slot];
    __builtin_memset(w, 0, sizeof(*w));
    w->used = true;
    w->desktop = shape->desktop;
    w->width = (int32_t)shape->width;
    w->height = (int32_t)shape->height;
    w->content = content;
    for (uint32_t i = 0; i < TITLE_LENGTH - 1U && shape->title[i] != '\0'; ++i) {
        const uint8_t letter = (uint8_t)shape->title[i];
        w->title[i] = letter >= BH_TITLE_FONT_FIRST && letter <= BH_TITLE_FONT_LAST ? (char)letter : '?';
    }
    if (w->desktop) return;
    /* Steps down to the right, starting right of the middle, and inside the screen */
    const int32_t step = (int32_t)(g.opened++ % 4U);
    w->x = max_of(BH_WINDOW_BORDER, min_of(g.width * 7 / 20 + step * g.width / 8,
                                           g.width - w->width - BH_WINDOW_BORDER));
    w->y = max_of(BH_WINDOW_TITLE_HEIGHT, min_of(g.height / 6 + step * g.height / 6,
                                                g.height - w->height - BH_WINDOW_BORDER));
}

void bh_windows_remove(uint32_t slot) {
    window_t *w = &g.windows[slot];
    const bh_rect_t frame = frame_of(w);
    const bool visible = w->visible;
    take_out_of_order(slot);
    if (g.pressed == (int32_t)slot) {
        g.pressed = NOBODY;
        g.drag = DRAG_NOTHING;
    }
    w->used = w->visible = false;
    w->content = NULL;
    if (g.focus == (int32_t)slot) {
        g.focus = NOBODY;
        if (g.order_count != 0U) set_focus((int32_t)g.order[g.order_count - 1U]);
    }
    if (visible) redraw(frame);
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

/* ---- the user ---- */

static int32_t window_at(int32_t x, int32_t y) {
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
    return x >= w->x + w->width + BH_WINDOW_BORDER - CLOSE_WIDTH ? DRAG_CLOSE : DRAG_TITLE;
}

static void move_window(uint32_t slot, int32_t x, int32_t y) {
    window_t *w = &g.windows[slot];
    const bh_rect_t old = frame_of(w);
    w->x = max_of(REACHABLE - w->width, min_of(x, g.width - REACHABLE));
    w->y = max_of(BH_WINDOW_TITLE_HEIGHT, min_of(y, g.height));
    const bh_rect_t new = frame_of(w);
    if (old.left == new.left && old.top == new.top) return;
    /* It moves in small steps, so both places are nearly the same */
    redraw((bh_rect_t){min_of(old.left, new.left), min_of(old.top, new.top),
                       max_of(old.right, new.right), max_of(old.bottom, new.bottom)});
}

static void move_pointer(int32_t x, int32_t y) {
    const bh_rect_t old = pointer_rect();
    const bool was_visible = g.pointer_visible;
    x = max_of(0, min_of(x, g.width - 1));
    y = max_of(0, min_of(y, g.height - 1));
    if (was_visible && x == g.pointer_x && y == g.pointer_y) return;
    g.pointer_x = x;
    g.pointer_y = y;
    g.pointer_visible = true;
    if (was_visible) redraw(old);
    redraw(pointer_rect());

    if (g.drag == DRAG_TITLE) {
        move_window((uint32_t)g.pressed, x - g.drag_x, y - g.drag_y);
    } else if (g.drag == DRAG_CONTENT) {
        send_position(g.pressed); /* also outside of the window */
    } else if (g.pressed == NOBODY) {
        const int32_t slot = window_at(x, y);
        if (slot != NOBODY && part_at(&g.windows[slot], x, y) == DRAG_CONTENT) send_position(slot);
    }
}

static void press_button(uint16_t code) {
    if (g.pressed != NOBODY) return;
    const int32_t slot = window_at(g.pointer_x, g.pointer_y);
    if (slot == NOBODY) return;
    const window_t *w = &g.windows[slot];
    g.pressed = slot;
    g.drag = part_at(w, g.pointer_x, g.pointer_y);
    g.drag_x = g.pointer_x - w->x;
    g.drag_y = g.pointer_y - w->y;
    set_focus(slot);
    raise((uint32_t)slot);
    if (g.drag == DRAG_CONTENT) {
        send_position(slot);
        send_key(slot, code, 1);
    }
}

static void release_button(uint16_t code, uint64_t now_ns) {
    const int32_t slot = g.pressed;
    const drag_t drag = g.drag;
    if (slot == NOBODY) return;
    g.pressed = NOBODY;
    g.drag = DRAG_NOTHING;
    window_t *w = &g.windows[slot];
    if (drag == DRAG_CONTENT) {
        send_key(slot, code, 0);
    } else if (drag == DRAG_CLOSE && !w->close_asked &&
               window_at(g.pointer_x, g.pointer_y) == slot &&
               part_at(w, g.pointer_x, g.pointer_y) == DRAG_CLOSE) {
        w->close_asked = true;
        w->close_deadline_ns = now_ns + BH_WINDOW_CLOSE_NS;
    }
}

void bh_windows_input(const bh_input_service_event_t *event, uint64_t now_ns) {
    if (event->type == BH_INPUT_EVENT_KEY) {
        if (event->code == KEY_BUTTON_LEFT || event->code == KEY_BUTTON_TOUCH) {
            if (event->value == 1) press_button(event->code);
            if (event->value == 0) release_button(event->code, now_ns);
        } else if (event->code < FIRST_BUTTON) {
            send_key(g.focus, event->code, event->value);
        }
        return;
    }
    if (event->code > BH_INPUT_AXIS_Y) return;
    const bool vertical = event->code == BH_INPUT_AXIS_Y;
    int64_t to;
    if (event->type == BH_INPUT_EVENT_RELATIVE) {
        to = (int64_t)event->value + (vertical ? g.pointer_y : g.pointer_x);
    } else if (event->type == BH_INPUT_EVENT_ABSOLUTE) {
        const uint64_t part = event->value < 0 ? 0U : (uint32_t)event->value;
        to = (int64_t)(part * (uint32_t)((vertical ? g.height : g.width) - 1) / BH_INPUT_ABSOLUTE_MAX);
    } else {
        return;
    }
    const int32_t at = to < 0 ? 0 : to > (int64_t)MAX_SCREEN_WIDTH ? (int32_t)MAX_SCREEN_WIDTH : (int32_t)to;
    move_pointer(vertical ? g.pointer_x : at, vertical ? at : g.pointer_y);
}

bool bh_windows_close_overdue(uint32_t slot, uint64_t now_ns) {
    const window_t *w = &g.windows[slot];
    return w->used && w->close_asked && now_ns >= w->close_deadline_ns;
}
