#include "keyboard.h"

#include <stddef.h>

#include <bharat/input/us_keyboard.h>
#include "bharat/ui/theme_tokens.h" /* generated from delivery/assets/themes */

#define ROW_HEIGHT 50
#define EDGE 4       /* above and below all rows */
#define GAP 3        /* around each key */
#define ROW_UNITS 60 /* the widths of the keys of a row together */

typedef struct {
    uint8_t code; /* HIDE for the key that has no code */
    uint8_t units;
    const char *label; /* NULL: the character of the key */
} key_t;

#define HIDE 255U
#define LETTER(code) {code, 4U, NULL}

static const key_t g_keys[] = {
    LETTER(41), LETTER(2), LETTER(3), LETTER(4), LETTER(5), LETTER(6), LETTER(7), LETTER(8),
    LETTER(9), LETTER(10), LETTER(11), LETTER(12), LETTER(13), {BH_KEY_BACKSPACE, 8U, "Back"},

    {BH_KEY_TAB, 6U, "Tab"}, LETTER(16), LETTER(17), LETTER(18), LETTER(19), LETTER(20),
    LETTER(21), LETTER(22), LETTER(23), LETTER(24), LETTER(25), LETTER(26), LETTER(27),
    {43U, 6U, NULL},

    {BH_KEY_ESCAPE, 7U, "Esc"}, LETTER(30), LETTER(31), LETTER(32), LETTER(33), LETTER(34),
    LETTER(35), LETTER(36), LETTER(37), LETTER(38), LETTER(39), LETTER(40),
    {BH_KEY_RETURN, 9U, "Enter"},

    {BH_KEY_LEFT_SHIFT, 9U, "Shift"}, LETTER(44), LETTER(45), LETTER(46), LETTER(47), LETTER(48),
    LETTER(49), LETTER(50), LETTER(51), LETTER(52), LETTER(53), {BH_KEY_LEFT_SHIFT, 11U, "Shift"},

    {HIDE, 8U, "Hide"}, {BH_KEY_SPACE, 28U, "Space"}, {BH_KEY_LEFT, 6U, "Left"},
    {BH_KEY_UP, 6U, "Up"}, {BH_KEY_DOWN, 6U, "Down"}, {BH_KEY_RIGHT, 6U, "Right"}};

#define KEYS ((int32_t)(sizeof(g_keys) / sizeof(g_keys[0])))
_Static_assert(sizeof(g_keys) / sizeof(g_keys[0]) <= 64U, "one bit for each key");

/* The keys one after the other fill rows of ROW_UNITS */
static int32_t units_before(int32_t key) {
    int32_t units = 0;
    for (int32_t i = 0; i < key; ++i) units += g_keys[i].units;
    return units;
}

int32_t bh_keyboard_height(void) {
    return units_before(KEYS) / ROW_UNITS * ROW_HEIGHT + 2 * EDGE;
}

bh_rect_t bh_keyboard_key_place(int32_t width, int32_t key) {
    const int32_t before = units_before(key);
    const int32_t top = EDGE + before / ROW_UNITS * ROW_HEIGHT;
    const int32_t from = before % ROW_UNITS;
    return (bh_rect_t){from * width / ROW_UNITS, top,
                       (from + g_keys[key].units) * width / ROW_UNITS, top + ROW_HEIGHT};
}

int32_t bh_keyboard_key_at(int32_t width, int32_t x, int32_t y) {
    for (int32_t key = 0; key < KEYS; ++key) {
        const bh_rect_t place = bh_keyboard_key_place(width, key);
        if (x >= place.left && x < place.right && y >= place.top && y < place.bottom) return key;
    }
    return BH_KEYBOARD_NO_KEY;
}

uint16_t bh_keyboard_code(int32_t key) {
    return g_keys[key].code == HIDE ? BH_KEYBOARD_HIDE : g_keys[key].code;
}

static void draw_key(uint32_t *line, const bh_rect_t *clip, const bh_keyboard_look_t *look,
                     int32_t key, int32_t row) {
    /* How far the corners are cut in the first and the last rows */
    static const uint8_t cut[] = {4U, 2U, 1U, 1U};
    const bh_rect_t place = bh_keyboard_key_place(look->width, key);
    const int32_t from_top = row - place.top - GAP, from_bottom = place.bottom - GAP - 1 - row;
    const int32_t near = bh_min(from_top, from_bottom);
    if (near < 0) return;
    const int32_t inset = GAP + (near < (int32_t)sizeof(cut) ? cut[near] : 0);
    const bool held = ((look->pressed >> key) & 1U) != 0U ||
                      (look->shift && g_keys[key].code == BH_KEY_LEFT_SHIFT);
    const uint32_t color = held ? BH_THEME_COLOR_PRIMARY
                                : bh_paint_mix(BH_THEME_COLOR_SURFACE, BH_THEME_COLOR_TEXT_DIM,
                                               g_keys[key].label == NULL ? 4U : 2U);
    bh_paint_fill(line, clip, place.left + inset, place.right - inset, color);

    const char letter[2] = {bh_us_keyboard_character(g_keys[key].code, look->shift), '\0'};
    const char *label = g_keys[key].label != NULL ? g_keys[key].label : letter;
    const int32_t x = (place.left + place.right - bh_paint_text_width(label)) / 2;
    bh_paint_text(line, clip, x, place.right, row - (place.top + place.bottom - bh_paint_text_height()) / 2,
                  label, held ? BH_THEME_COLOR_BACKGROUND : BH_THEME_COLOR_TEXT);
}

void bh_keyboard_draw(uint32_t *line, const bh_rect_t *clip, const bh_keyboard_look_t *look,
                      int32_t row) {
    bh_paint_fill(line, clip, 0, look->width,
                  row == 0 ? bh_paint_mix(BH_THEME_COLOR_SURFACE, BH_THEME_COLOR_TEXT_DIM, 6U)
                           : BH_THEME_COLOR_SURFACE);
    for (int32_t key = 0; key < KEYS; ++key) draw_key(line, clip, look, key, row);
}
