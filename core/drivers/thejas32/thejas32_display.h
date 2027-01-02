#ifndef BHARAT_THEJAS32_DISPLAY_H
#define BHARAT_THEJAS32_DISPLAY_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ARIES_DISP_WIDTH  160U
#define ARIES_DISP_HEIGHT 128U

typedef struct {
    uint16_t x;
    uint16_t y;
    uint16_t w;
    uint16_t h;
} thejas32_dirty_rect_t;

void thejas32_display_init(void);
void thejas32_display_fill_rect(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t rgb565);
void thejas32_display_draw_text(uint16_t x, uint16_t y, const char *text, uint16_t fg, uint16_t bg);
void thejas32_display_flush_dirty(const thejas32_dirty_rect_t *rect);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_THEJAS32_DISPLAY_H */
