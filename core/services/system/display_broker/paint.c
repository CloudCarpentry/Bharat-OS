#include "paint.h"

#include <bharat/uapi/display/bharat_display_broker_v2_types.h>
#include "bharat/ui/theme_tokens.h" /* generated from delivery/assets/themes */
#include "bharat/ui/title_font.h" /* generated from a font of LVGL */

#define COLORS(prefix)                                                                   \
    {.background = prefix##_BACKGROUND, .surface = prefix##_SURFACE,                      \
     .primary = prefix##_PRIMARY, .on_primary = prefix##_ON_PRIMARY,                      \
     .text = prefix##_TEXT, .text_dim = prefix##_TEXT_DIM}

static const bh_colors_t g_themes[BH_WINDOW_THEME_COUNT] = {
    [BH_WINDOW_THEME_DARK] = COLORS(BH_THEME_COLOR),
    [BH_WINDOW_THEME_LIGHT] = COLORS(BH_THEME_LIGHT_COLOR),
    [BH_WINDOW_THEME_HIGH_CONTRAST] = COLORS(BH_THEME_HIGH_CONTRAST_COLOR),
    [BH_WINDOW_THEME_MONOCHROME] = COLORS(BH_THEME_MONOCHROME_COLOR)};
static uint32_t g_theme;

const bh_colors_t *bh_colors(void) { return &g_themes[g_theme]; }

void bh_colors_set_theme(uint32_t theme) {
    if (theme < BH_WINDOW_THEME_COUNT) g_theme = theme;
}

uint32_t bh_paint_mix(uint32_t back, uint32_t front, uint32_t part) {
    uint32_t mixed = 0U;
    for (uint32_t shift = 0U; shift < 24U; shift += 8U) {
        const uint32_t from = (back >> shift) & 0xFFU, to = (front >> shift) & 0xFFU;
        mixed |= ((from * (15U - part) + to * part) / 15U) << shift;
    }
    return mixed;
}

void bh_paint_put(uint32_t *line, const bh_rect_t *clip, int32_t x, uint32_t color, uint32_t part) {
    if (x >= clip->left && x < clip->right) line[x] = bh_paint_mix(line[x], color, part);
}

void bh_paint_fill(uint32_t *line, const bh_rect_t *clip, int32_t from, int32_t to, uint32_t color) {
    for (int32_t x = bh_max(from, clip->left); x < bh_min(to, clip->right); ++x) line[x] = color;
}

int32_t bh_paint_text_height(void) { return BH_TITLE_FONT_HEIGHT; }

int32_t bh_paint_text_width(const char *text) {
    int32_t width = 0;
    for (; *text != '\0'; ++text) width += bh_title_glyphs[(uint8_t)*text - BH_TITLE_FONT_FIRST].advance;
    return (width + 15) / 16;
}

void bh_paint_text(uint32_t *line, const bh_rect_t *clip, int32_t x, int32_t end, int32_t row,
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
                bh_paint_put(line, clip, left + (int32_t)i, color,
                             (at + i) % 2U == 0U ? two >> 4 : two & 15U);
            }
        }
        pen += glyph->advance;
    }
}
