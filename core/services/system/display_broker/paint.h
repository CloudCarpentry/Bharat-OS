#ifndef BHARAT_DISPLAY_PAINT_H
#define BHARAT_DISPLAY_PAINT_H

#include <stdint.h>

/* Draws parts of one row of the screen. line: the pixels of the row, XRGB8888. Only what is
 * inside of clip changes. */

typedef struct {
    int32_t left, top, right, bottom; /* without right and bottom */
} bh_rect_t;

static inline int32_t bh_min(int32_t a, int32_t b) { return a < b ? a : b; }
static inline int32_t bh_max(int32_t a, int32_t b) { return a > b ? a : b; }

/* The colours of the frames and of the keyboard on the screen */
typedef struct {
    uint32_t background, surface, primary, on_primary, text, text_dim;
} bh_colors_t;

/* BH_WINDOW_THEME_DARK until bh_colors_set_theme() */
const bh_colors_t *bh_colors(void);
void bh_colors_set_theme(uint32_t theme);

/* part: how much of front, 0 to 15 */
uint32_t bh_paint_mix(uint32_t back, uint32_t front, uint32_t part);
void bh_paint_put(uint32_t *line, const bh_rect_t *clip, int32_t x, uint32_t color, uint32_t part);
void bh_paint_fill(uint32_t *line, const bh_rect_t *clip, int32_t from, int32_t to, uint32_t color);

/* The font has the ASCII characters, and other ones must not be in the text */
int32_t bh_paint_text_height(void);
int32_t bh_paint_text_width(const char *text);
/* x: where the text begins. No letter goes over end. row: from the top of the line of text. */
void bh_paint_text(uint32_t *line, const bh_rect_t *clip, int32_t x, int32_t end, int32_t row,
                   const char *text, uint32_t color);

#endif
